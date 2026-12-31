// SPDX-License-Identifier: GPL-3.0-or-later
#include "packs.hpp"
#include "loc.hpp"
#include "util.hpp"
#include <algorithm>
#include <fstream>
#include <glib/gstdio.h>
#include <map>
#include <regex>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace sds::packs {
namespace {

std::string S(const char *k, std::vector<Arg> a = {}) { return T("DriverPackFiles", k, a); }

// ---- XML, as a tree ----

struct Node {
    std::string name, text;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<std::unique_ptr<Node>> children;

    std::string attribute(const char *n) const {
        for (auto &[k, v] : attributes) if (k == n) return trim(v);
        return "";
    }
    std::vector<const Node *> all(const char *n) const {
        std::vector<const Node *> r;
        for (auto &c : children) if (c->name == n) r.push_back(c.get());
        return r;
    }
    const Node *child(const char *n) const {
        for (auto &c : children) if (c->name == n) return c.get();
        return nullptr;
    }
    std::string value(const char *n) const { auto *c = child(n); return c ? trim(c->text) : ""; }
    void find(const char *n, std::vector<const Node *> &into) const {
        for (auto &c : children) {
            if (c->name == n) into.push_back(c.get());
            c->find(n, into);
        }
    }
};

std::unique_ptr<Node> read_xml(const fs::path &file) {
    std::string text = read_file(file);
    // The catalog of Dell is UTF-16.
    if (text.size() > 2 && (text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF"))) {
        GError *e = nullptr;
        gsize n = 0;
        char *u = g_convert(text.data(), gssize(text.size()), "UTF-8", "UTF-16", nullptr, &n, &e);
        if (!u) throw std::runtime_error(take_error(e));
        text.assign(u, n);
        g_free(u);
    }
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    struct State { std::unique_ptr<Node> root; std::vector<Node *> path; } state;
    auto local = [](const char *n) { const char *c = strrchr(n, ':'); return std::string(c ? c + 1 : n); };
    static decltype(local) name = local;
    GMarkupParser parser = {
        [](GMarkupParseContext *, const char *n, const char **keys, const char **values, gpointer p, GError **) {
            auto &s = *static_cast<State *>(p);
            auto node = std::make_unique<Node>();
            node->name = name(n);
            for (; *keys; keys++, values++) node->attributes.emplace_back(name(*keys), *values);
            Node *raw = node.get();
            if (s.path.empty()) s.root = std::move(node);
            else s.path.back()->children.push_back(std::move(node));
            s.path.push_back(raw);
        },
        [](GMarkupParseContext *, const char *, gpointer p, GError **) { static_cast<State *>(p)->path.pop_back(); },
        [](GMarkupParseContext *, const char *t, gsize n, gpointer p, GError **) {
            auto &s = *static_cast<State *>(p);
            if (!s.path.empty()) s.path.back()->text.append(t, n);
        },
        nullptr, nullptr};
    GMarkupParseContext *c = g_markup_parse_context_new(&parser, G_MARKUP_TREAT_CDATA_AS_TEXT, &state, nullptr);
    GError *e = nullptr;
    bool ok = g_markup_parse_context_parse(c, text.data(), gssize(text.size()), &e) && g_markup_parse_context_end_parse(c, &e);
    g_markup_parse_context_free(c);
    if (!ok) throw std::runtime_error(take_error(e));
    return std::move(state.root);
}

// ---- Files ----

// The packs come from Windows, where the case of names does not matter.
fs::path find_path(fs::path base, const std::string &relative) {
    for (auto &part : split(replace_all(relative, "\\", "/"), "/")) {
        if (part.empty() || part == ".") continue;
        if (part == "..") return {}; // never outside the folder
        fs::path next;
        std::error_code ec;
        if (fs::exists(base / part, ec)) next = base / part;
        else for (auto &e : fs::directory_iterator(base, ec)) if (same(e.path().filename(), part)) { next = e.path(); break; }
        if (next.empty()) return {};
        base = next;
    }
    return base;
}
bool is_inf(const fs::path &p) { return same(p.extension(), ".inf") && !same(p.filename(), "autorun.inf"); }
std::vector<fs::path> infs_below(const fs::path &folder) {
    std::vector<fs::path> r;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && !it->is_symlink(ec) && is_inf(it->path())) r.push_back(it->path());
    std::ranges::sort(r);
    return r;
}
std::vector<fs::path> list(const fs::path &folder, bool folders) {
    std::vector<fs::path> r;
    std::error_code ec;
    for (auto &e : fs::directory_iterator(folder, ec))
        if (!e.is_symlink(ec) && (folders ? e.is_directory(ec) : e.is_regular_file(ec) && is_inf(e.path()))) r.push_back(e.path());
    std::ranges::sort(r, {}, [](auto &p) { return lower(p.filename()); });
    return r;
}
void check_not_empty(const Content &c) {
    if (std::ranges::all_of(c.items, [](auto &i) { return i.infs.empty(); })) throw std::runtime_error(S("NoDrivers.Message"));
}

std::string program(std::initializer_list<const char *> names) {
    for (auto *n : names)
        if (char *p = g_find_program_in_path(n)) {
            std::string s = p;
            g_free(p);
            return s;
        }
    return "";
}
std::string seven_zip() {
    std::string p = program({"7z", "7zz", "7za"});
    if (p.empty()) throw std::runtime_error(T("Gtk", "NoSevenZip"));
    return p;
}

// Runs a program and reads the percentages it writes. ok: the highest exit code that is not an error.
Task<> run_program(std::vector<std::string> args, fs::path folder, int ok, std::string subject, Progress progress, Cancel cancel) {
    std::vector<const char *> argv;
    for (auto &a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    auto launcher = Ref<GSubprocessLauncher>::take(g_subprocess_launcher_new(GSubprocessFlags(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE)));
    if (!folder.empty()) g_subprocess_launcher_set_cwd(launcher.get(), folder.c_str());
    GError *e = nullptr;
    auto p = Ref<GSubprocess>::take(g_subprocess_launcher_spawnv(launcher.get(), argv.data(), &e));
    if (!p) throw std::runtime_error(take_error(e));
    GInputStream *out = g_subprocess_get_stdout_pipe(p.get());
    std::string tail, output;
    char buffer[4096];
    while (true) {
        auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_input_stream_read_async(out, buffer, sizeof buffer, G_PRIORITY_DEFAULT, cancel.get(), cb, d); });
        gssize n = g_input_stream_read_finish(out, res.get(), &e);
        if (n < 0) {
            g_subprocess_force_exit(p.get());
            bool stopped = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
            std::string text = take_error(e);
            if (stopped) throw Cancelled();
            throw std::runtime_error(text);
        }
        if (n == 0) break;
        tail.append(buffer, size_t(n));
        output.append(buffer, size_t(n));
        if (output.size() > 4000) output.erase(0, output.size() - 4000);
        // The progress is one line that is written over: " 42% 17 - name".
        for (size_t at = tail.rfind('%'); at != std::string::npos && at > 0; at = tail.rfind('%', at - 1)) {
            size_t from = at;
            while (from > 0 && g_ascii_isdigit(tail[from - 1])) from--;
            if (from == at) continue;
            if (progress) progress(std::min(100, atoi(tail.substr(from, at - from).c_str())));
            break;
        }
        if (tail.size() > 8) tail.erase(0, tail.size() - 8);
    }
    co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_subprocess_wait_async(p.get(), nullptr, cb, d); });
    int code = g_subprocess_get_if_exited(p.get()) ? g_subprocess_get_exit_status(p.get()) : 255;
    if (code <= ok) co_return;
    // Only what it says about errors, without the progress.
    std::string text;
    for (size_t at; (at = output.find("\x1b[")) != std::string::npos;) { // what innoextract tells a terminal
        size_t end = at + 2;
        while (end < output.size() && !g_ascii_isalpha(output[end])) end++;
        output.replace(at, end + 1 - at, "\n");
    }
    for (auto &l : split(replace_all(replace_all(output, "\r", "\n"), "\b", "\n"), "\n")) // it goes back over the progress with these
        if (contains(l, "error") || contains(l, "cannot") || contains(l, "unsupported") || contains(l, "not a ")) text += (text.empty() ? "" : "\n") + trim(l);
    char *valid = g_utf8_make_valid(text.empty() ? (basename_of(args[0]) + ": " + std::to_string(code)).c_str() : text.c_str(), -1);
    text = valid;
    g_free(valid);
    throw std::runtime_error(S("UnpackFailed.Message", {subject, text}));
}

// For tests: a folder of a web server with the three catalogs, in place of the sites.
std::string catalog_base() { const char *b = g_getenv("SDSMAN_CATALOGS"); return b ? b : ""; }
std::string secure(const std::string &url) { return catalog_base().empty() && lower(url).starts_with("http://") ? "https://" + url.substr(7) : url; }
int64_t number(const std::string &s) { return g_ascii_strtoll(s.c_str(), nullptr, 10); }
void append_unique(std::vector<std::string> &v, const std::string &s) { if (!s.empty() && std::ranges::find(v, s) == v.end()) v.push_back(s); }

std::vector<CatalogPack> read_dell(const Node &root) {
    std::vector<CatalogPack> r;
    std::string site = root.attribute("baseLocation");
    if (site.empty()) site = "downloads.dell.com";
    if (site.find("://") == std::string::npos) site = "https://" + site;
    while (site.ends_with("/")) site.pop_back();
    for (auto *p : root.all("DriverPackage")) {
        if (!same(p->attribute("type"), "win")) continue;
        std::vector<const Node *> systems, models;
        p->find("OperatingSystem", systems);
        p->find("Model", models);
        std::vector<std::string> names;
        bool x86 = !systems.empty();
        for (auto *s : systems) {
            append_unique(names, s->value("Display"));
            x86 = x86 && same(s->attribute("osArch"), "x86");
        }
        std::string sha256;
        for (auto *c : p->all("Cryptography")) for (auto *h : c->all("Hash")) if (same(h->attribute("algorithm"), "SHA256") && sha256.empty()) sha256 = trim(h->text);
        std::string path = p->attribute("path");
        while (path.starts_with("/")) path.erase(0, 1);
        // One model can be there several times, with other system ids.
        std::vector<std::pair<std::string, std::vector<std::string>>> by_name;
        for (auto *m : models) {
            std::string n = m->attribute("name");
            auto it = std::ranges::find_if(by_name, [&](auto &b) { return same(b.first, n); });
            if (it == by_name.end()) it = by_name.insert(by_name.end(), {n, {}});
            append_unique(it->second, m->attribute("systemID"));
        }
        for (auto &[n, ids] : by_name)
            r.push_back({Maker::Dell, n, join(names), join(ids), path.empty() ? "" : secure(site + "/" + path), sha256, p->attribute("hashMD5"), number(p->attribute("size")), x86});
    }
    return r;
}
std::vector<CatalogPack> read_hp(const Node &root) {
    std::vector<CatalogPack> r;
    const Node *c = root.child("HPClientDriverPackCatalog");
    if (!c) return r;
    std::map<std::string, const Node *> softpaqs;
    for (auto *l : c->all("SoftPaqList")) for (auto *s : l->all("SoftPaq")) softpaqs[lower(s->value("Id"))] = s;
    for (auto *l : c->all("ProductOSDriverPackList"))
        for (auto *p : l->all("ProductOSDriverPack")) {
            auto it = softpaqs.find(lower(p->value("SoftPaqId")));
            if (it == softpaqs.end()) continue;
            const Node &s = *it->second;
            r.push_back({Maker::HP, p->value("SystemName"), p->value("OSName"), replace_all(p->value("SystemId"), ",", ", "), secure(s.value("Url")), s.value("SHA256"), s.value("MD5"), number(s.value("Size")),
                         p->value("Architecture").starts_with("32")});
        }
    return r;
}
std::vector<CatalogPack> read_lenovo(const Node &root) {
    std::vector<CatalogPack> r;
    for (auto *m : root.all("Model"))
        for (auto *p : m->all("SCCM")) {
            std::string system = p->attribute("os"), release = p->attribute("version");
            if (lower(system).starts_with("win")) system = "Windows " + system.substr(3);
            if (!release.empty() && release != "*") system += " " + release;
            std::vector<std::string> ids;
            for (auto *t : m->all("Types")) for (auto *i : t->all("Type")) ids.push_back(trim(i->text));
            r.push_back({Maker::Lenovo, m->attribute("name"), system, join(ids), secure(trim(p->text)), p->attribute("crc"), p->attribute("md5"), 0, false});
        }
    return r;
}
} // namespace

const char *maker_name(Maker m) { return m == Maker::Dell ? "Dell" : m == Maker::HP ? "HP" : "Lenovo"; }

// ---- Which computers ----

Target::Target(const std::string &manufacturer, const std::string &model) {
    std::string maker = trim(manufacturer), name = trim(std::regex_replace(trim(model), std::regex("\\s+"), " ")), brand = maker, l = lower(maker);
    if (l.starts_with("dell")) {
        brand = "Dell";
        manufacturers = {"Dell Inc."};
        append_unique(models, name);
        if (name.find('-') != std::string::npos) append_unique(models, replace_all(name, "-", " "));
        // OptiPlex 7010 SFF calls itself OptiPlex SFF 7010.
        std::smatch m;
        if (std::regex_match(name, m, std::regex("(OptiPlex) (\\d{4}) (.+)", std::regex::icase))) append_unique(models, m[1].str() + " " + m[3].str() + " " + m[2].str());
    } else if (l == "hp" || l.starts_with("hp ") || l.starts_with("hewlett")) {
        brand = "HP";
        manufacturers = {"HP", "Hewlett-Packard"}; // the old name, until 2016
        // The Driver Pack Creator removes the "HP " that the model starts with.
        if (!name.empty()) models = {name, lower(name).starts_with("hp ") ? name.substr(3) : "HP " + name};
    } else if (l.starts_with("lenovo")) {
        brand = "Lenovo";
        manufacturers = {"LENOVO"};
        // Windows gives the machine type (20XW004AUS) as the model of a Lenovo computer. The name in the
        // catalogs would never match, so the hardware ids alone tell which computers get the drivers.
        if (std::regex_match(name, std::regex("\\d[0-9A-Z]{3}([0-9A-Z]{6})?", std::regex::icase))) models = {name};
    } else {
        if (!maker.empty()) manufacturers = {maker};
        if (!name.empty()) models = {name};
    }
    if (!brand.empty() && !lower(name).starts_with(lower(brand))) name = trim(brand + " " + name);
    if (g_utf8_strlen(name.c_str(), -1) > 128) name = trim(name.substr(0, size_t(g_utf8_offset_to_pointer(name.c_str(), 128) - name.c_str())));
    group = name;
}
Json Target::request(const std::string &description) const {
    Json f(Json::Array{});
    if (!manufacturers.empty()) f.push(Json::object({{"type", "Manufacturer"}, {"policy", "Include"}, {"values", Json::array(manufacturers)}}));
    if (!models.empty()) f.push(Json::object({{"type", "Model"}, {"policy", "Include"}, {"values", Json::array(models)}}));
    return Json::object({{"name", group}, {"description", description}, {"enabled", true}, {"applicability", "Matching"}, {"filters", f}});
}

// ---- Folders and downloads ----

fs::path make_folder() {
    // Not /tmp, which is often in memory: a pack can be several gigabytes.
    fs::path parent = fs::path(g_get_user_cache_dir()) / "sds-manager-gtk";
    fs::create_directories(parent);
    std::string name = (parent / "pack-XXXXXX").string();
    if (!g_mkdtemp(name.data())) throw std::runtime_error(g_strerror(errno));
    return name;
}
void delete_folder(const fs::path &f) {
    if (!f.filename().string().starts_with("pack-")) return;
    std::thread([f] {
        std::error_code ec;
        // Files of an archive can be read-only, and folders too.
        for (auto it = fs::recursive_directory_iterator(f, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_directory(ec) && !it->is_symlink(ec)) fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add, ec);
        fs::remove_all(f, ec);
    }).detach();
}

Task<> fetch(std::string url, fs::path file, std::string sha256, std::string md5, Progress progress, Cancel cancel) {
    GError *e = nullptr;
    auto check = [&](bool ok) {
        if (ok) return;
        bool stopped = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED), slow = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
        std::string text = take_error(e);
        if (stopped) throw Cancelled();
        throw std::runtime_error(slow ? S("NoAnswer.Message") : T("DriverPackWizard", "DownloadFailed.Message", {text}));
    };
    auto session = Ref<SoupSession>::take(soup_session_new_with_options("timeout", 60, "user-agent", "SDS-Manager", nullptr));
    auto message = Ref<SoupMessage>::take(soup_message_new("GET", url.c_str()));
    if (!message) throw std::runtime_error(T("DriverPackWizard", "DownloadFailed.Message", {url}));
    auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { soup_session_send_async(session.get(), message.get(), G_PRIORITY_DEFAULT, cancel.get(), cb, d); });
    auto in = Ref<GInputStream>::take(soup_session_send_finish(session.get(), res.get(), &e));
    check(bool(in));
    if (guint s = soup_message_get_status(message.get()); s != 200) throw std::runtime_error(T("DriverPackWizard", "DownloadFailed.Message", {std::to_string(s) + " " + soup_message_get_reason_phrase(message.get())}));
    goffset total = soup_message_headers_get_content_length(soup_message_get_response_headers(message.get())), done = 0;
    std::string expected = sha256.empty() ? md5 : sha256;
    struct Sum {
        GChecksum *c;
        ~Sum() { g_checksum_free(c); }
    } sum{g_checksum_new(sha256.empty() ? G_CHECKSUM_MD5 : G_CHECKSUM_SHA256)};
    struct Partial { // a file that is not complete does not stay
        fs::path file;
        bool keep = false;
        ~Partial() { if (!keep) g_unlink(file.c_str()); }
    } partial{file};
    auto target = Ref<GFile>::take(g_file_new_for_path(file.c_str()));
    auto out = Ref<GFileOutputStream>::take(g_file_replace(target.get(), nullptr, FALSE, G_FILE_CREATE_PRIVATE, nullptr, &e));
    check(bool(out));
    int last = -1;
    while (true) {
        res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_input_stream_read_bytes_async(in.get(), 256 * 1024, G_PRIORITY_DEFAULT, cancel.get(), cb, d); });
        GBytes *b = g_input_stream_read_bytes_finish(in.get(), res.get(), &e);
        check(b != nullptr);
        struct Free { GBytes *b; ~Free() { g_bytes_unref(b); } } free_bytes{b};
        gsize n = 0;
        auto *data = static_cast<const guchar *>(g_bytes_get_data(b, &n));
        if (n == 0) break;
        g_checksum_update(sum.c, data, gssize(n));
        res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_output_stream_write_all_async(G_OUTPUT_STREAM(out.get()), data, n, G_PRIORITY_DEFAULT, cancel.get(), cb, d); });
        check(g_output_stream_write_all_finish(G_OUTPUT_STREAM(out.get()), res.get(), nullptr, &e));
        done += goffset(n);
        int p = total > 0 ? int(done * 100 / total) : 0;
        if (p != last && progress) progress(p);
        last = p;
    }
    check(g_output_stream_close(G_OUTPUT_STREAM(out.get()), nullptr, &e));
    if (total > 0 && done < total) throw std::runtime_error(S("Incomplete.Message"));
    if (!expected.empty() && !same(g_checksum_get_string(sum.c), expected)) throw std::runtime_error(S("WrongHash.Message", {file.filename().string()}));
    partial.keep = true;
}

Task<std::shared_ptr<std::vector<CatalogPack>>> catalog(Maker m, Progress progress, Cancel cancel) {
    static std::map<Maker, std::shared_ptr<std::vector<CatalogPack>>> read;
    if (auto it = read.find(m); it != read.end()) co_return it->second;
    std::string url = m == Maker::Dell ? "https://downloads.dell.com/catalog/DriverPackCatalog.cab" : m == Maker::HP ? "https://ftp.hp.com/pub/caps-softpaq/cmit/HPClientDriverPackCatalog.cab" : "https://download.lenovo.com/cdrt/td/catalogv2.xml";
    std::string name = basename_of(url);
    if (auto b = catalog_base(); !b.empty()) url = b + "/" + name;
    fs::path folder = make_folder();
    struct Clean { fs::path f; ~Clean() { delete_folder(f); } } clean{folder};
    fs::path file = folder / name;
    co_await fetch(url, file, "", "", progress, cancel);
    if (same(file.extension(), ".cab")) {
        co_await unpack(file, folder / "x", false, {}, cancel);
        file = find_path(folder / "x", fs::path(name).stem().string() + ".xml");
        if (file.empty()) throw std::runtime_error(S("EmptyCatalog.Message"));
    }
    auto packs = co_await in_thread([m, file] {
        auto root = read_xml(file);
        auto r = m == Maker::Dell ? read_dell(*root) : m == Maker::HP ? read_hp(*root) : read_lenovo(*root);
        std::erase_if(r, [](auto &p) { return p.model.empty() || p.url.empty(); });
        std::vector<std::pair<std::string, CatalogPack>> keyed;
        for (auto &p : r) keyed.emplace_back(lower(p.model), std::move(p));
        std::ranges::stable_sort(keyed, [](auto &a, auto &b) { return a.first != b.first ? a.first < b.first : a.second.system > b.second.system; });
        auto out = std::make_shared<std::vector<CatalogPack>>();
        for (auto &[k, p] : keyed) out->push_back(std::move(p));
        return out;
    });
    if (packs->empty()) throw std::runtime_error(S("EmptyCatalog.Message"));
    read[m] = packs;
    co_return packs;
}

// The names of the files without data in a ZIP archive; none for other formats, and for a damaged archive. The Driver
// Pack Creator used to write them as compressed files, and 7-Zip fails with a data error on those.
static std::vector<std::string> empty_files(const fs::path &archive) {
    std::ifstream in(archive, std::ios::binary);
    auto read = [&](uint64_t from, uint64_t size) {
        std::string bytes(size, 0);
        in.clear();
        in.seekg(std::streamoff(from));
        in.read(bytes.data(), std::streamsize(size));
        bytes.resize(size_t(std::max<std::streamsize>(0, in.gcount())));
        return bytes;
    };
    auto number = [](const std::string &b, size_t at, int size) {
        uint64_t n = 0;
        while (size--) n = n << 8 | uint8_t(b[at + size_t(size)]);
        return n;
    };
    std::error_code ec;
    uint64_t length = fs::file_size(archive, ec);
    if (ec || length < 22) return {};
    // The archive ends with a record of 22 bytes and a comment of up to 65535.
    uint64_t start = length - std::min<uint64_t>(length, 22 + 65535);
    std::string tail = read(start, length - start);
    size_t at = tail.rfind(std::string("PK\5\6", 4), tail.size() < 22 ? 0 : tail.size() - 22);
    if (at == std::string::npos || at + 22 > tail.size()) return {};
    uint64_t end = start + at, size = number(tail, at + 12, 4);
    if (at >= 20 && tail.compare(at - 20, 4, "PK\6\7", 4) == 0) { // ZIP64 has a longer record before it
        end = number(tail, at - 12, 8);
        if (end > length) return {};
        std::string record = read(end, 56);
        if (record.size() < 56 || record.compare(0, 4, "PK\6\6", 4) != 0) return {};
        size = number(record, 40, 8);
    }
    if (size > end || size > (uint64_t(256) << 20)) return {};
    std::string directory = read(end - size, size);
    std::vector<std::string> names;
    for (size_t i = 0; i < directory.size();) {
        if (i + 46 > directory.size() || directory.compare(i, 4, "PK\1\2", 4) != 0) return {};
        uint64_t flags = number(directory, i + 8, 2), packed = number(directory, i + 20, 4), unpacked = number(directory, i + 24, 4), nameSize = number(directory, i + 28, 2);
        std::string name = directory.substr(i + 46, nameSize);
        i += 46 + nameSize + number(directory, i + 30, 2) + number(directory, i + 32, 2);
        if (packed || unpacked || name.empty() || name.back() == '/') continue; // that is a folder
        // Left to 7-Zip: names that lead out of the folder, and ones that would not match in the list for it.
        bool plain = !(flags & 1) && name[0] != '"' && name[0] != ' ' && name.back() != ' ';
        for (unsigned char c : name) if (c < 32 || (c > 126 && !(flags & 0x800))) plain = false;
        for (auto &part : fs::path(name)) if (part.empty() || part == "/" || part == "." || part == "..") plain = false;
        if (plain) names.push_back(name);
    }
    return names;
}

Task<> unpack(fs::path archive, fs::path folder, bool inno, Progress progress, Cancel cancel) {
    fs::create_directories(folder);
    std::vector<std::string> empty, command; // made before they are used: GCC 14 crashes on lists of texts in a co_await expression
    if (inno) { // an Inno Setup program, which 7-Zip cannot read
        std::string p = program({"innoextract"});
        if (p.empty()) throw std::runtime_error(T("Gtk", "NoInnoextract"));
        command = {p, "--extract", "--silent", "--progress=1", "--color=0", "--output-dir", folder.string(), "--", archive.string()};
    } else { // -p-: an archive with a password fails
        command = {seven_zip(), "x", "-y", "-p-", "-bso0", "-bsp1", "-o" + folder.string()};
        empty = co_await in_thread([archive] { return empty_files(archive); });
        if (!empty.empty()) {
            std::string list = folder.string() + ".empty";
            write_file(list, join(empty, "\n") + "\n");
            command.insert(command.end(), {"-spd", "-scsUTF-8", "-x@" + list}); // -spd: the names are not patterns
        }
        command.insert(command.end(), {"--", archive.string()});
    }
    std::string name = archive.filename();
    co_await run_program(command, {}, inno ? 0 : 1, name, progress, cancel); // 1 is a warning of 7-Zip, such as data after the end
    co_await in_thread([folder, empty] {
        // Links in an archive could lead out of the folder. Without them the empty files can be made.
        std::vector<fs::path> links;
        for (auto &e : fs::recursive_directory_iterator(folder)) if (e.is_symlink()) links.push_back(e.path());
        for (auto &l : links) fs::remove(l);
        for (auto &n : empty) {
            fs::path to = folder / n;
            fs::create_directories(to.parent_path());
            if (!std::ofstream(to, std::ios::app)) throw std::runtime_error(to.string());
        }
    });
}

Task<> pack(fs::path root, std::vector<fs::path> infs, fs::path zip, Progress progress, Cancel cancel) {
    fs::path names = zip;
    names += ".txt";
    co_await in_thread([=] {
        std::set<fs::path> chosen(infs.begin(), infs.end()), folders, files;
        for (auto &i : chosen) folders.insert(i.parent_path());
        std::error_code ec;
        for (auto &f : folders)
            for (auto it = fs::recursive_directory_iterator(f, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                if (it->is_regular_file(ec) && !it->is_symlink(ec) && (!same(it->path().extension(), ".inf") || chosen.contains(it->path()))) files.insert(it->path());
        std::ofstream o(names);
        for (auto &f : files) o << fs::relative(f, root).string() << "\n";
        if (!o.flush()) throw std::runtime_error(g_strerror(errno));
    });
    std::vector<std::string> command = {seven_zip(), "a", "-tzip", "-mx1", "-y", "-bso0", "-bsp1", "-scsUTF-8", "-spd", zip.string(), "@" + names.string()};
    co_await run_program(command, root, 1, zip.filename(), progress, cancel);
}

// ---- What is in a pack ----

Content read_pack(const fs::path &folder, const std::string &file_name) {
    fs::path metadata = find_path(folder, "DRV_METADATA.XML"), mark = find_path(folder, "PAKDAT");
    if (metadata.empty() || mark.empty() || read_file(mark).find("Driver Pack File") == std::string::npos) throw std::runtime_error(S("NotADriverPack.Message", {file_name}));
    auto root = read_xml(metadata);
    std::string title = root->value("name");
    Content c{folder, title.empty() ? file_name : title, {}};
    std::map<std::string, std::vector<fs::path>> drivers;
    for (auto *l : root->all("drivers"))
        for (auto *d : l->all("driver")) {
            std::string id = d->attribute("ID"), digits;
            if (id.empty()) continue;
            for (char ch : id) if (g_ascii_isdigit(ch)) digits += ch;
            if (digits.size() < 10) digits.insert(0, 10 - digits.size(), '0');
            fs::path home = find_path(folder, "DRIVERS/DRV_" + digits);
            if (home.empty()) { drivers[id]; continue; }
            std::vector<std::string> names = {d->value("mainFile")};
            for (auto *s : d->all("subDrivers")) for (auto *i : s->all("subDriver")) names.push_back(trim(i->text));
            auto &found = drivers[id];
            for (auto &n : names) if (!n.empty()) if (fs::path f = find_path(home, n); !f.empty() && fs::is_regular_file(f)) found.push_back(f);
            if (found.empty()) found = infs_below(home);
        }
    auto merge = [](std::vector<fs::path> &into, const std::vector<fs::path> &more) { for (auto &m : more) if (std::ranges::find(into, m) == into.end()) into.push_back(m); };
    std::set<std::string> used;
    for (auto *l : root->all("computers"))
        for (auto *pc : l->all("computer")) {
            const Node *info = pc->child("compinfo");
            std::vector<std::string> ids;
            for (auto *d : pc->all("drivers")) for (auto *i : d->all("driver")) if (drivers.contains(trim(i->text))) ids.push_back(trim(i->text));
            if (!info || ids.empty()) continue;
            auto target = std::make_shared<Target>(info->value("manufacturer"), info->value("model"));
            if (target->group.empty()) continue; // without a name there is no group: listed below
            // The same model can be there twice, for example with other processors.
            auto it = std::ranges::find_if(c.items, [&](auto &i) { return same(i.name, target->group); });
            if (it == c.items.end()) it = c.items.insert(c.items.end(), {target->group, target, {}});
            for (auto &i : ids) { used.insert(i); merge(it->infs, drivers[i]); }
        }
    std::vector<fs::path> others;
    for (auto &[id, files] : drivers) if (!used.contains(id)) merge(others, files);
    if (!others.empty()) c.items.push_back({S("NoComputer.Label"), nullptr, others});
    check_not_empty(c);
    return c;
}

Content read_folder(const fs::path &folder, const CatalogPack &pack) {
    // Down to the folder with the categories.
    fs::path top = folder;
    while (list(top, false).empty()) {
        std::vector<fs::path> inner;
        fs::path wide;
        for (auto &d : list(top, true)) {
            if (infs_below(d).empty()) continue;
            inner.push_back(d);
            if (same(d.filename(), "x64") || same(d.filename(), "amd64")) wide = d;
        }
        if (wide.empty() && inner.size() != 1) break;
        fs::path next = wide.empty() ? inner[0] : wide;
        if (wide.empty() && !list(next, false).empty()) break; // a pack with one category keeps its name
        top = next;
    }
    auto target = std::make_shared<Target>(maker_name(pack.maker), pack.model);
    Content c{folder, pack.model, {}};
    if (auto loose = list(top, false); !loose.empty()) c.items.push_back({pack.model, target, loose});
    for (auto &d : list(top, true)) if (auto files = infs_below(d); !files.empty()) c.items.push_back({d.filename(), target, files});
    check_not_empty(c);
    return c;
}

std::vector<Batch> batches(const std::vector<Item> &items) {
    std::vector<std::pair<fs::path, std::vector<TargetPtr>>> owners;
    std::map<fs::path, size_t> where;
    for (auto &i : items)
        for (auto &f : i.infs) {
            auto [it, is_new] = where.emplace(f, owners.size());
            if (is_new) owners.push_back({f, {}});
            auto &t = owners[it->second].second;
            if (i.target && std::ranges::find(t, i.target) == t.end()) t.push_back(i.target);
        }
    std::vector<Batch> r;
    for (auto &[f, t] : owners) {
        auto it = std::ranges::find_if(r, [&](auto &b) { return b.targets == t; });
        if (it == r.end()) it = r.insert(r.end(), {t, {}});
        it->infs.push_back(f);
    }
    return r;
}

} // namespace sds::packs
