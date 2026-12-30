#include "driverpack.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <map>
#include <regex>
#include <set>
#include <unistd.h>

namespace fs = std::filesystem;
static const char *section = "DriverPackFiles";

// ---------------------------------------------------------------- XML
namespace {
class Xml {
public:
    explicit Xml(const std::string &file) {
        doc_ = xmlReadFile(file.c_str(), nullptr, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
        if (!doc_ || doc_->intSubset) { // a document type could name other files
            if (doc_) xmlFreeDoc(doc_);
            throw std::runtime_error(trf("SettingsPage", "NotValidXMLFile.Message", fs::path(file).filename().string(), "XML"));
        }
    }
    ~Xml() { xmlFreeDoc(doc_); }
    Xml(const Xml &) = delete;
    xmlNodePtr root() const { return xmlDocGetRootElement(doc_); }
private:
    xmlDocPtr doc_;
};
using Nodes = std::vector<xmlNodePtr>;
bool named(xmlNodePtr n, const char *name) { return n->type == XML_ELEMENT_NODE && !xmlStrcmp(n->name, BAD_CAST name); }
Nodes children(xmlNodePtr parent, const char *name) {
    Nodes out;
    if (parent) for (auto n = parent->children; n; n = n->next) if (named(n, name)) out.push_back(n);
    return out;
}
Nodes path(xmlNodePtr parent, std::initializer_list<const char *> names) {
    Nodes now{parent};
    for (auto name : names) {
        Nodes next;
        for (auto n : now) for (auto c : children(n, name)) next.push_back(c);
        now = next;
    }
    return now;
}
void descendants(xmlNodePtr parent, const char *name, Nodes &out) {
    for (auto n = parent->children; n; n = n->next) {
        if (named(n, name)) out.push_back(n);
        if (n->type == XML_ELEMENT_NODE) descendants(n, name, out);
    }
}
std::string content(xmlNodePtr n) {
    if (!n) return "";
    xmlChar *t = xmlNodeGetContent(n);
    std::string s = t ? trim(reinterpret_cast<char *>(t)) : "";
    xmlFree(t);
    return s;
}
std::string childText(xmlNodePtr parent, const char *name) { auto c = children(parent, name); return c.empty() ? "" : content(c[0]); }
std::string attribute(xmlNodePtr n, const char *name) {
    xmlChar *t = xmlGetNoNsProp(n, BAD_CAST name);
    std::string s = t ? trim(reinterpret_cast<char *>(t)) : "";
    xmlFree(t);
    return s;
}
bool startsWith(const std::string &text, const std::string &start) { return sameText(text.substr(0, start.size()), start); }
std::string secureUrl(const std::string &url) { return startsWith(url, "http://") ? "https://" + url.substr(7) : url; }
void addOnce(Strings &list, const std::string &v) { if (std::find(list.begin(), list.end(), v) == list.end()) list.push_back(v); }
int64_t toSize(const std::string &t) { auto n = parseInteger(t); return n ? *n : 0; }
} // namespace

// ---------------------------------------------------------------- Targets
DriverTarget::DriverTarget(const std::string &manufacturer, const std::string &model) {
    std::string maker = trim(manufacturer), shortMaker = maker;
    std::string name = std::regex_replace(trim(model), std::regex("\\s+"), " ");
    if (startsWith(maker, "dell")) {
        shortMaker = "Dell";
        manufacturers = {"Dell Inc."};
        if (!name.empty()) {
            models.push_back(name);
            if (name.find('-') != std::string::npos) { std::string n = name; std::replace(n.begin(), n.end(), '-', ' '); models.push_back(n); }
            std::smatch m; // newer models name themselves the other way round
            if (std::regex_match(name, m, std::regex("(OptiPlex) (\\d{4}) (.+)", std::regex::icase))) models.push_back(m[1].str() + " " + m[3].str() + " " + m[2].str());
        }
    } else if (sameText(maker, "HP") || startsWith(maker, "hp ") || startsWith(maker, "hewlett")) {
        shortMaker = "HP";
        manufacturers = {"HP", "Hewlett-Packard"};
        if (!name.empty()) models = {name, startsWith(name, "hp ") ? name.substr(3) : "HP " + name};
    } else if (startsWith(maker, "lenovo")) {
        // Lenovo computers report a machine type instead of the name of the model.
        shortMaker = "Lenovo";
        manufacturers = {"LENOVO"};
        if (std::regex_match(name, std::regex("\\d[0-9A-Z]{3}([0-9A-Z]{6})?", std::regex::icase))) models.push_back(name);
    } else {
        if (!maker.empty()) manufacturers.push_back(maker);
        if (!name.empty()) models.push_back(name);
    }
    if (!shortMaker.empty() && !startsWith(name, shortMaker)) name = trim(shortMaker + " " + name);
    if (name.size() > 128) {
        size_t n = 128;
        while (n && (name[n] & 0xC0) == 0x80) --n;
        name = trim(name.substr(0, n));
    }
    groupName = name;
}
Json DriverTarget::group(const std::string &description) const {
    Json::Array filters;
    auto add = [&](const char *type, const Strings &values) {
        if (values.empty()) return;
        Json f;
        filters.push_back(f.set("type", type).set("policy", "Include").set("values", values));
    };
    add("Manufacturer", manufacturers);
    add("Model", models);
    Json g;
    return g.set("name", groupName).set("description", description).set("enabled", true).set("applicability", "Matching").set("filters", Json(filters));
}

// ---------------------------------------------------------------- Files
TemporaryFolder::TemporaryFolder() {
    path = xdgDir("XDG_CACHE_HOME", ".cache") + "/drivers-XXXXXX";
    if (!mkdtemp(path.data())) throw std::runtime_error(path);
}
TemporaryFolder::~TemporaryFolder() {
    std::error_code ec;
    for (fs::recursive_directory_iterator i(path, ec), end; !ec && i != end; i.increment(ec))
        if (std::error_code e; i->is_directory(e) && !i->is_symlink(e)) fs::permissions(i->path(), fs::perms::owner_all, fs::perm_options::add, e);
    fs::remove_all(path, ec);
}
static std::string sevenZip() {
    for (auto name : {"7z", "7zz", "7za"}) if (auto p = findProgram(name); !p.empty()) return p;
    throw std::runtime_error(tr("Motif", "NoSevenZip"));
}
static void check(const Outcome &o, const std::string &file, const CancelFlag &cancel, int good) {
    if (cancel && *cancel) throw Cancelled();
    if (o.status < 0 || o.status > good) throw std::runtime_error(trf(section, "UnpackFailed.Message", fs::path(file).filename().string(), trim(o.output).empty() ? std::to_string(o.status) : trim(o.output)));
}
// The names of the files without data in a ZIP archive; none for other formats, and for a damaged archive. The Driver
// Pack Creator used to write them as compressed files, and 7-Zip fails with a data error on those.
static Strings findEmptyFiles(const std::string &archive) {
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
    Strings names;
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
void unpackDrivers(const std::string &file, const std::string &folder, const std::string &maker, Progress progress, CancelFlag cancel) {
    Strings emptyFiles;
    if (maker == "Lenovo") { // an Inno Setup program
        std::string tool = findProgram("innoextract");
        if (tool.empty()) throw std::runtime_error(tr("Motif", "NoInnoextract"));
        fs::create_directories(folder);
        check(runProgram({tool, "--silent", "--output-dir", folder, file}, {}, {}, cancel.get()), file, cancel, 0);
    } else {
        Strings command{sevenZip(), "x", file, "-o" + folder, "-y", "-bso0", "-bsp1"};
        TemporaryFolder lists;
        emptyFiles = findEmptyFiles(file);
        if (!emptyFiles.empty()) {
            std::string list = lists.path + "/empty.txt";
            std::ofstream out(list, std::ios::binary);
            for (auto &name : emptyFiles) out << name << '\n';
            out.close();
            if (!out) throw std::runtime_error(list);
            command.insert(command.end(), {"-spd", "-scsUTF-8", "-x@" + list}); // -spd: the names are not patterns
        }
        check(runProgram(command, {}, {}, cancel.get(), progress.get()), file, cancel, 1);
        fs::create_directories(folder);
    }
    // Links in an archive could lead out of the folder.
    std::vector<fs::path> links;
    for (auto &e : fs::recursive_directory_iterator(folder)) if (e.is_symlink()) links.push_back(e.path());
    for (auto &l : links) fs::remove(l);
    // So these are created now that the links are gone.
    for (auto &name : emptyFiles) {
        fs::path to = fs::path(folder) / name;
        fs::create_directories(to.parent_path());
        if (!std::ofstream(to, std::ios::app)) throw std::runtime_error(to.string());
    }
}
static bool isInf(const fs::path &p) { return lower(p.extension().string()) == ".inf" && lower(p.filename().string()) != "autorun.inf"; }
static Strings listInfFiles(const fs::path &folder) {
    Strings out;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return out;
    for (auto &e : fs::recursive_directory_iterator(folder)) if (e.is_regular_file() && isInf(e.path())) out.push_back(e.path().string());
    std::sort(out.begin(), out.end());
    return out;
}
static Strings infFilesIn(const fs::path &folder) {
    Strings out;
    for (auto &e : fs::directory_iterator(folder)) if (e.is_regular_file() && isInf(e.path())) out.push_back(e.path().string());
    return out;
}
// Finds a file named by Windows: any case, either slash. Nothing outside the folder.
static fs::path findInside(fs::path folder, std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    for (auto &part : splitList(name, "/")) {
        if (part == "." ) continue;
        if (part == "..") return {};
        std::error_code ec;
        fs::path next;
        for (auto &e : fs::directory_iterator(folder, ec)) if (sameText(e.path().filename().string(), part)) next = e.path();
        if (next.empty()) return {};
        folder = next;
    }
    return folder;
}
static void checkNotEmpty(const DriverPackContent &c) {
    if (std::all_of(c.items.begin(), c.items.end(), [](auto &i) { return i.infFiles.empty(); })) throw std::runtime_error(tr(section, "NoDrivers.Message"));
}

DriverPackContent readDriverPack(const std::string &folder, const std::string &fileName) {
    fs::path metadata = findInside(folder, "DRV_METADATA.XML"), mark = findInside(folder, "PAKDAT");
    if (metadata.empty() || mark.empty() || !fs::is_regular_file(mark) || readFile(mark.string()).find("Driver Pack File") == std::string::npos) throw std::runtime_error(trf(section, "NotADriverPack.Message", fileName));
    Xml xml(metadata.string());
    DriverPackContent c;
    c.root = folder;
    c.name = childText(xml.root(), "name").empty() ? fileName : childText(xml.root(), "name");
    std::vector<std::pair<std::string, Strings>> drivers;
    auto find = [&](const std::string &id) { return std::find_if(drivers.begin(), drivers.end(), [&](auto &d) { return d.first == id; }); };
    for (auto driver : path(xml.root(), {"drivers", "driver"})) {
        std::string id = attribute(driver, "ID"), digits;
        if (id.empty() || find(id) != drivers.end()) continue;
        for (char ch : id) if (ch >= '0' && ch <= '9') digits += ch;
        if (digits.size() < 10) digits.insert(0, 10 - digits.size(), '0');
        fs::path home = findInside(folder, "DRIVERS/DRV_" + digits);
        Strings names{childText(driver, "mainFile")}, found;
        for (auto s : path(driver, {"subDrivers", "subDriver"})) names.push_back(content(s));
        if (!home.empty())
            for (auto &n : names) if (!n.empty()) if (auto f = findInside(home, n); !f.empty() && fs::is_regular_file(f)) addOnce(found, f.string());
        drivers.emplace_back(id, found.empty() && !home.empty() ? listInfFiles(home) : found);
    }
    std::set<std::string> used;
    for (auto computer : path(xml.root(), {"computers", "computer"})) {
        auto info = children(computer, "compinfo");
        if (info.empty()) continue;
        auto target = std::make_shared<DriverTarget>(childText(info[0], "manufacturer"), childText(info[0], "model"));
        if (target->groupName.empty()) continue;
        Strings files;
        bool any = false;
        for (auto d : path(computer, {"drivers", "driver"})) {
            auto i = find(content(d));
            if (i == drivers.end()) continue;
            any = true;
            used.insert(i->first);
            for (auto &f : i->second) addOnce(files, f);
        }
        if (!any) continue;
        auto same = std::find_if(c.items.begin(), c.items.end(), [&](auto &i) { return sameText(i.name, target->groupName); });
        if (same == c.items.end()) c.items.push_back({target->groupName, target, files});
        else for (auto &f : files) addOnce(same->infFiles, f);
    }
    Strings others;
    for (auto &[id, files] : drivers) if (!used.count(id)) others.insert(others.end(), files.begin(), files.end());
    if (!others.empty()) c.items.push_back({tr(section, "NoComputer.Label"), nullptr, others});
    checkNotEmpty(c);
    return c;
}

DriverPackContent readDriverFolder(const std::string &folder, const CatalogPack &pack) {
    DriverPackContent c;
    c.root = folder;
    c.name = pack.model;
    auto target = std::make_shared<DriverTarget>(pack.maker, pack.model);
    // Goes down to the folder that has one folder for each category.
    fs::path top = folder;
    while (infFilesIn(top).empty()) {
        std::vector<fs::path> inner;
        fs::path wide;
        for (auto &e : fs::directory_iterator(top)) {
            if (!e.is_directory() || listInfFiles(e.path()).empty()) continue;
            inner.push_back(e.path());
            std::string n = lower(e.path().filename().string());
            if (n == "x64" || n == "amd64") wide = e.path();
        }
        if (wide.empty() && inner.size() != 1) break;
        fs::path next = wide.empty() ? inner[0] : wide;
        if (wide.empty() && !infFilesIn(next).empty()) break;
        top = next;
    }
    if (auto loose = infFilesIn(top); !loose.empty()) c.items.push_back({pack.model, target, loose});
    std::vector<fs::path> categories;
    for (auto &e : fs::directory_iterator(top)) if (e.is_directory()) categories.push_back(e.path());
    std::sort(categories.begin(), categories.end(), [](auto &a, auto &b) { return lower(a.string()) < lower(b.string()); });
    for (auto &d : categories) if (auto files = listInfFiles(d); !files.empty()) c.items.push_back({d.filename().string(), target, files});
    checkNotEmpty(c);
    return c;
}

std::vector<DriverBatch> createBatches(const std::vector<DriverPackItem> &items) {
    std::vector<std::pair<std::string, std::vector<TargetPtr>>> owners;
    std::map<std::string, size_t> where;
    for (auto &item : items)
        for (auto &f : item.infFiles) {
            auto [i, fresh] = where.emplace(f, owners.size());
            if (fresh) owners.push_back({f, {}});
            auto &targets = owners[i->second].second;
            if (item.target && std::find(targets.begin(), targets.end(), item.target) == targets.end()) targets.push_back(item.target);
        }
    std::vector<DriverBatch> batches;
    for (auto &[file, targets] : owners) {
        auto b = std::find_if(batches.begin(), batches.end(), [&t = targets](auto &x) { return x.targets == t; });
        if (b == batches.end()) batches.push_back({targets, {file}});
        else b->infFiles.push_back(file);
    }
    return batches;
}

void packDrivers(const std::string &root, const Strings &infFiles, const std::string &zipFile, Progress progress, CancelFlag cancel) {
    std::set<std::string> chosen(infFiles.begin(), infFiles.end()), folders;
    for (auto &f : infFiles) folders.insert(fs::path(f).parent_path().string());
    fs::path staging = zipFile + ".files";
    for (auto &folder : folders)
        for (auto &e : fs::recursive_directory_iterator(folder)) {
            if (cancel && *cancel) throw Cancelled();
            if (!e.is_regular_file() || e.is_symlink()) continue;
            if (lower(e.path().extension().string()) == ".inf" && !chosen.count(e.path().string())) continue;
            fs::path to = staging / fs::relative(e.path(), root);
            fs::create_directories(to.parent_path());
            std::error_code ec;
            if (fs::exists(to, ec)) continue;
            fs::create_hard_link(e.path(), to, ec);
            if (ec) fs::copy_file(e.path(), to);
        }
    Outcome packed = runProgram({sevenZip(), "a", "-tzip", "-mx=1", "-bso0", "-bsp1", zipFile, staging.string() + "/*"}, {}, {}, cancel.get(), progress.get());
    if (packed.status) throw std::runtime_error("7-Zip: " + (trim(packed.output).empty() ? std::to_string(packed.status) : trim(packed.output)));
    fs::remove_all(staging);
}

// ---------------------------------------------------------------- Catalogs
std::vector<CatalogPack> readCatalog(const std::string &maker, const std::string &file) {
    std::string xmlFile = file;
    if (lower(fs::path(file).extension().string()) == ".cab") {
        std::string folder = fs::path(file).parent_path().string(), tool = findProgram("cabextract");
        check(tool.empty() ? runProgram({sevenZip(), "x", file, "-o" + folder, "-y", "-bso0", "-bsp0"}) : runProgram({tool, "-q", "-d", folder, file}), file, nullptr, 0);
        xmlFile = findInside(folder, fs::path(file).stem().string() + ".xml").string();
        if (xmlFile.empty()) throw std::runtime_error(tr(section, "EmptyCatalog.Message"));
    }
    Xml xml(xmlFile);
    auto root = xml.root();
    std::vector<CatalogPack> packs;
    if (maker == "Dell") {
        std::string site = attribute(root, "baseLocation");
        if (site.empty()) site = "downloads.dell.com";
        if (site.find("://") == std::string::npos) site = "https://" + site;
        while (site.ends_with("/")) site.pop_back();
        for (auto p : children(root, "DriverPackage")) {
            if (!sameText(attribute(p, "type"), "win")) continue;
            Nodes systems, models;
            descendants(p, "OperatingSystem", systems);
            descendants(p, "Model", models);
            CatalogPack pack;
            pack.maker = maker;
            Strings names;
            pack.only32Bit = !systems.empty();
            for (auto s : systems) { addOnce(names, childText(s, "Display")); if (!sameText(attribute(s, "osArch"), "x86")) pack.only32Bit = false; }
            pack.system = join(names);
            std::string at = attribute(p, "path");
            if (at.empty()) continue;
            pack.url = secureUrl(site + "/" + at.substr(std::min(at.size(), at.find_first_not_of('/'))));
            pack.size = toSize(attribute(p, "size"));
            pack.md5 = attribute(p, "hashMD5");
            for (auto h : path(p, {"Cryptography", "Hash"})) if (sameText(attribute(h, "algorithm"), "SHA256")) pack.sha256 = content(h);
            std::vector<std::pair<std::string, Strings>> grouped;
            for (auto m : models) {
                std::string name = attribute(m, "name");
                auto g = std::find_if(grouped.begin(), grouped.end(), [&](auto &x) { return sameText(x.first, name); });
                if (g == grouped.end()) g = grouped.insert(grouped.end(), {name, {}});
                addOnce(g->second, attribute(m, "systemID"));
            }
            for (auto &[name, ids] : grouped) { pack.model = name; pack.ids = join(ids); packs.push_back(pack); }
        }
    } else if (maker == "HP") {
        std::map<std::string, xmlNodePtr> softPaqs;
        for (auto s : path(root, {"HPClientDriverPackCatalog", "SoftPaqList", "SoftPaq"})) softPaqs[lower(childText(s, "Id"))] = s;
        for (auto p : path(root, {"HPClientDriverPackCatalog", "ProductOSDriverPackList", "ProductOSDriverPack"})) {
            auto s = softPaqs.find(lower(childText(p, "SoftPaqId")));
            if (s == softPaqs.end()) continue;
            packs.push_back({maker, childText(p, "SystemName"), childText(p, "OSName"), join(splitList(childText(p, "SystemId"))), secureUrl(childText(s->second, "Url")), childText(s->second, "SHA256"), childText(s->second, "MD5"),
                             toSize(childText(s->second, "Size")), childText(p, "Architecture").starts_with("32")});
        }
    } else {
        for (auto m : children(root, "Model"))
            for (auto p : children(m, "SCCM")) {
                std::string system = attribute(p, "os"), release = attribute(p, "version");
                if (startsWith(system, "win")) system = "Windows " + system.substr(3);
                if (!release.empty() && release != "*") system += " " + release;
                Strings types;
                for (auto t : path(m, {"Types", "Type"})) types.push_back(content(t));
                packs.push_back({maker, attribute(m, "name"), system, join(types), secureUrl(content(p)), attribute(p, "crc"), attribute(p, "md5"), 0, false});
            }
    }
    std::erase_if(packs, [](auto &p) { return p.model.empty() || p.url.empty(); });
    std::stable_sort(packs.begin(), packs.end(), [](auto &a, auto &b) {
        std::string x = lower(a.model), y = lower(b.model);
        return x != y ? x < y : lower(a.system) > lower(b.system);
    });
    if (packs.empty()) throw std::runtime_error(tr(section, "EmptyCatalog.Message"));
    return packs;
}
std::vector<CatalogPack> loadCatalog(const std::string &maker, Progress progress, CancelFlag cancel) {
    std::string url = maker == "Dell" ? "https://downloads.dell.com/catalog/DriverPackCatalog.cab" : maker == "HP" ? "https://ftp.hp.com/pub/caps-softpaq/cmit/HPClientDriverPackCatalog.cab" : "https://download.lenovo.com/cdrt/td/catalogv2.xml";
    TemporaryFolder folder;
    std::string file = folder.path + url.substr(url.rfind('/'));
    downloadPublic(url, file, "", "", progress, cancel);
    return readCatalog(maker, file);
}
