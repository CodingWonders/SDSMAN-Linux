#include "util.h"
#include "task.h"
#include <regex>
#include <chrono>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <libxml/parser.h>
#include <map>
#include <openssl/evp.h>
#include <poll.h>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
extern char **environ;

// ---------------------------------------------------------------- Translations
namespace {
using Section = std::map<std::string, std::string>;
using Language = std::map<std::string, Section>;
Language gText, gEnglish;
Options gLanguages;
std::string gCode;

fs::path dataFolder() {
    std::error_code ec;
    if (const char *own = getenv("SDSMAN_MOTIF_DATA")) return own;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    for (fs::path p : {exe.parent_path() / "../share/sdsman-motif", fs::path(SDSMAN_DATA_DIR), fs::path(SDSMAN_SOURCE_DIR)})
        if (fs::exists(p / "language/en-US.ini", ec)) return p;
    return SDSMAN_DATA_DIR;
}
void readIni(const fs::path &file, Language &into) {
    std::ifstream in(file);
    std::string line, section;
    while (std::getline(in, line)) {
        if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        if (line[0] == '[' && line.back() == ']') { section = line.substr(1, line.size() - 2); continue; }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string value = line.substr(eq + 1);
        static const std::pair<const char *, const char *> marks[] = {{"{crlf;}", "\n"}, {"{quot;}", "\""}, {"{space;}", " "}, {"{lbrace;}", "{"}, {"{rbrace;}", "}"}};
        for (auto &[mark, text] : marks)
            for (size_t at = 0; (at = value.find(mark, at)) != std::string::npos; at += strlen(text)) value.replace(at, strlen(mark), text);
        into[section][line.substr(0, eq)] = value;
    }
}
const std::string *lookup(const std::string &section, const std::string &key) {
    for (auto *l : {&gText, &gEnglish})
        if (auto s = l->find(section); s != l->end())
            if (auto v = s->second.find(key); v != s->second.end()) return &v->second;
    return nullptr;
}
} // namespace

void loadLanguages(const std::string &code) {
    fs::path folder = dataFolder() / "language";
    std::error_code ec;
    if (gEnglish.empty()) {
        readIni(folder / "en-US.ini", gEnglish);
        readIni(folder / "motif/en-US.ini", gEnglish);
        for (auto &f : fs::directory_iterator(folder, ec)) {
            if (f.path().extension() != ".ini") continue;
            Language info;
            std::ifstream in(f.path());
            readIni(f.path(), info);
            gLanguages.emplace_back(f.path().stem().string(), info["LanguageFileInformation"]["LanguageName"]);
        }
        std::sort(gLanguages.begin(), gLanguages.end(), [](auto &a, auto &b) { return a.second < b.second; });
    }
    std::string wanted = code;
    if (wanted.empty()) {
        for (const char *name : {"LC_ALL", "LC_MESSAGES", "LANG"})
            if (const char *v = getenv(name); v && *v) { wanted = v; break; }
        std::replace(wanted.begin(), wanted.end(), '_', '-');
        wanted = wanted.substr(0, wanted.find_first_of(".@"));
    }
    gCode = "en-US";
    for (auto &l : gLanguages)
        if (sameText(l.first.substr(0, 2), wanted.substr(0, 2))) gCode = l.first;
    for (auto &l : gLanguages)
        if (sameText(l.first, wanted)) gCode = l.first;
    gText.clear();
    readIni(folder / (gCode + ".ini"), gText);
    readIni(folder / "motif" / (gCode + ".ini"), gText);
}
const Options &availableLanguages() { return gLanguages; }
std::string currentLanguage() { return gCode; }
bool hasText(const std::string &section, const std::string &key) { return lookup(section, key); }
std::string tr(const std::string &section, const std::string &key) {
    auto v = lookup(section, key);
    return v ? *v : key;
}
std::string format(std::string pattern, const Strings &args) {
    std::string out;
    for (size_t i = 0; i < pattern.size(); ++i) {
        size_t end;
        if (pattern[i] == '{' && (end = pattern.find('}', i)) != std::string::npos && end > i + 1 && isdigit((unsigned char)pattern[i + 1])) {
            size_t n = size_t(atoi(&pattern[i + 1]));
            if (n < args.size()) out += args[n];
            i = end;
        } else out += pattern[i];
    }
    return out;
}

// ---------------------------------------------------------------- Formatting
std::string trim(const std::string &s) {
    auto a = s.find_first_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
std::string lower(std::string s) {
    for (char &c : s) if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}
bool sameText(const std::string &a, const std::string &b) { return lower(a) == lower(b); }
std::string join(const Strings &list, const std::string &separator) {
    std::string out;
    for (auto &s : list) { if (&s != &list.front()) out += separator; out += s; }
    return out;
}
Strings splitList(const std::string &text, const char *separators) {
    Strings out;
    for (size_t i = 0; i <= text.size();) {
        size_t end = std::min(text.find_first_of(separators, i), text.size());
        if (auto s = trim(text.substr(i, end - i)); !s.empty()) out.push_back(s);
        i = end + 1;
    }
    return out;
}
std::string wrapText(const std::string &text, size_t columns) {
    std::string out;
    size_t width = 0;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        if (!out.empty()) out += '\n';
        width = 0;
        std::istringstream words(line);
        for (std::string w; words >> w;) {
            size_t len = size_t(std::count_if(w.begin(), w.end(), [](char c) { return (c & 0xC0) != 0x80; }));
            // Text without spaces (Chinese) breaks between characters.
            size_t part = w.size() > len * 2 ? columns / 2 : columns; // these are twice as wide
            while (len > part) {
                size_t bytes = 0, chars = 0;
                while (bytes < w.size() && chars < part) { ++bytes; while (bytes < w.size() && (w[bytes] & 0xC0) == 0x80) ++bytes; ++chars; }
                if (size_t dash = w.rfind('-', bytes - 1); bytes && dash != std::string::npos && dash > 2) { bytes = dash + 1; chars = size_t(std::count_if(w.begin(), w.begin() + long(bytes), [](char c) { return (c & 0xC0) != 0x80; })); }
                if (width) out += '\n';
                out += w.substr(0, bytes);
                width = columns;
                w.erase(0, bytes);
                len -= chars;
            }
            if (width && width + 1 + len > columns) { out += '\n'; width = 0; }
            if (width) { out += ' '; ++width; }
            out += w;
            width += len;
        }
    }
    return out;
}
std::string describeValue(const std::string &kind, const std::string &value) {
    auto v = value.empty() ? nullptr : lookup("Values", kind + "." + value);
    return v ? *v : value;
}
Options describeValues(const std::string &kind, const Strings &values, const char *emptyLabel) {
    Options out;
    if (emptyLabel) out.emplace_back("", emptyLabel);
    for (auto &v : values) out.emplace_back(v, describeValue(kind, v));
    return out;
}
std::string formatBytes(int64_t bytes) {
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024 && u < 4) { v /= 1024; ++u; }
    char buf[40];
    snprintf(buf, sizeof buf, u ? "%.1f " : "%.0f ", v);
    return buf + describeValue("Unit", units[u]);
}
std::string formatDuration(double seconds) {
    long s = std::lround(std::max(0.0, seconds));
    if (s < 60) return std::to_string(s) + " s";
    long m = std::lround(double(s) / 60);
    if (m < 60) return std::to_string(m) + " min";
    return std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min";
}
double upSeconds() {
    timespec t{};
    clock_gettime(CLOCK_BOOTTIME, &t);
    return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
}
double nowSeconds() { return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) / 1000; }
std::optional<double> parseUtc(const std::string &iso) {
    tm t{};
    int used = 0;
    if (sscanf(iso.c_str(), "%d-%d-%d%*1[T ]%d:%d:%d%n", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec, &used) != 6 || !used) return {};
    if (t.tm_year <= 1) return {}; // .NET's DateTime.MinValue
    t.tm_year -= 1900;
    --t.tm_mon;
    double v = double(timegm(&t));
    const char *p = iso.c_str() + used;
    if (*p == '.') { char *end; v += strtod(p, &end); p = end; }
    int h, m;
    if ((*p == '+' || *p == '-') && sscanf(p + 1, "%d:%d", &h, &m) == 2) v -= (*p == '-' ? -1 : 1) * (h * 3600 + m * 60);
    return v;
}
std::string isoUtc(double seconds) {
    time_t s = time_t(seconds);
    tm t;
    char buf[40];
    strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", gmtime_r(&s, &t));
    return buf;
}
std::string formatDate(const std::string &iso, bool longForm) {
    auto v = parseUtc(iso);
    if (!v) return {};
    time_t s = time_t(*v);
    tm t;
    char buf[80];
    strftime(buf, sizeof buf, longForm ? "%x %X" : "%Y-%m-%d %H:%M", localtime_r(&s, &t));
    return buf;
}
std::optional<double> parseLocalDate(const std::string &text) {
    tm t{};
    char extra;
    int n = sscanf(text.c_str(), "%4d-%2d-%2d %2d:%2d %c", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &extra);
    if (n != 3 && n != 5) return {};
    if (t.tm_mon < 1 || t.tm_mon > 12 || t.tm_mday < 1 || t.tm_mday > 31 || t.tm_hour > 23 || t.tm_min > 59 || t.tm_hour < 0 || t.tm_min < 0) return {};
    t.tm_year -= 1900;
    int month = --t.tm_mon;
    t.tm_isdst = -1;
    time_t v = mktime(&t);
    if (v == -1 || t.tm_mon != month) return {}; // such as 31 February
    return double(v);
}
bool jobFinished(const Json &job) { auto s = job.str("status"); return s == "Succeeded" || s == "Failed"; }
Json jobResult(const Json &job) {
    try { auto s = job.str("resultJson"); return s.empty() ? Json() : Json::parse(s); } catch (const std::exception &) { return {}; }
}
std::string describeJobProgress(const Json &job) {
    int64_t progress = job.num("progress");
    std::string percent = std::to_string(progress) + "%";
    if (job.str("status") == "Queued") return tr("JobProgress", "Waiting.Label");
    auto started = parseUtc(job.str("startedUtc"));
    if (jobFinished(job) || !started) return percent;
    double now = nowSeconds();
    Strings parts{percent, trf("JobProgress", "Elapsed.Label", formatDuration(now - *started))};
    double saved = parseUtc(job.str("progressUtc")).value_or(now), worked = saved - *started;
    if (progress >= 2 && progress < 100 && worked >= 10) {
        double left = worked * double(100 - progress) / double(progress) - (now - saved);
        parts.push_back(left < 5 ? tr("JobProgress", "AlmostDone.Label") : trf("JobProgress", "Left.Label", formatDuration(left)));
    }
    return join(parts);
}
namespace {
std::string hexDigits(const std::string &text, const char *allowed) {
    std::string out;
    for (char c : text) {
        if (isxdigit((unsigned char)c)) out += char(toupper(c));
        else if (!strchr(allowed, c)) return {};
    }
    return out;
}
} // namespace
std::string normalizeMac(const std::string &text) {
    auto h = hexDigits(trim(text), ":-. ");
    if (h.size() != 12) return {};
    std::string out;
    for (size_t i = 0; i < 12; i += 2) out += (i ? ":" : "") + h.substr(i, 2);
    return out;
}
std::string normalizeGuid(const std::string &text) {
    auto h = lower(hexDigits(trim(text), "{}-"));
    if (h.size() != 32) return {};
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}
std::optional<int64_t> parseInteger(const std::string &text) {
    auto s = trim(text);
    int64_t v;
    auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (s.empty() || r.ec != std::errc() || r.ptr != s.data() + s.size()) return {};
    return v;
}

namespace enums {
const Strings architectures{"x86", "amd64", "arm64"}, responsePolicies{"RespondToNone", "KnownOnly", "All"},
    accountLocations{"ServerDomain", "UserDomain", "UserOrganizationalUnit", "Specific"}, joinRights{"JoinOnly", "Full"},
    logLevels{"None", "Errors", "Warnings", "Info"}, transferModes{"SingleSession", "TwoStreams", "ThreeStreams"},
    pendingStatuses{"Pending", "Approved", "Rejected"}, aclAccess{"Read", "Modify", "FullControl"}, filterPolicies{"Include", "Exclude"},
    imageFilterTypes{"Manufacturer", "Model", "ChassisType", "BiosVendor", "BiosVersion", "Uuid"},
    driverFilterTypes{"Manufacturer", "Model", "ChassisType", "BiosVendor", "BiosVersion", "InstallImage", "OsVersion", "OsEdition", "OsLanguage"},
    chassisTypes{"Advanced TCA", "All-in-One", "Bus Expansion Chassis", "Compact PCI", "Desktop", "Docking Station", "Expansion Chassis", "Handheld", "Laptop",
                 "Low Profile Desktop", "Lunch Box", "Main System Chassis", "Mini Tower", "Multi System Chassis", "Notebook", "Other", "Peripheral Chassis", "Pizza Box", "Portable",
                 "Rack Mount Chassis", "Sealed Case Computer", "Space Saving", "Storage Chassis", "Sub Chassis", "Sub-Notebook", "Tower", "Unknown Chassis"};
}

// ---------------------------------------------------------------- Files and programs
std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(path + ": " + strerror(errno));
    std::ostringstream s;
    s << in.rdbuf();
    if (in.bad()) throw std::runtime_error(path + ": " + strerror(errno));
    return s.str();
}
void writeFile(const std::string &path, const std::string &data, int mode) {
    // Written beside the target and renamed, so a failure never leaves half a file.
    std::string temporary = path + ".XXXXXX";
    int fd = mkostemp(temporary.data(), O_CLOEXEC);
    if (fd < 0) throw std::runtime_error(path + ": " + strerror(errno));
    bool ok = fchmod(fd, mode_t(mode)) == 0;
    for (size_t done = 0; ok && done < data.size();) {
        ssize_t n = write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        ok = n > 0;
        if (ok) done += size_t(n);
    }
    ok = close(fd) == 0 && ok;
    if (!ok || rename(temporary.c_str(), path.c_str()) != 0) {
        int e = errno;
        unlink(temporary.c_str());
        throw std::runtime_error(path + ": " + strerror(e));
    }
}
std::string xdgDir(const char *variable, const char *fallback) {
    const char *own = getenv(variable), *home = getenv("HOME");
    fs::path p = own && *own == '/' ? fs::path(own) : fs::path(home ? home : "/") / fallback;
    p /= "sdsman-motif";
    std::error_code ec;
    fs::create_directories(p, ec);
    chmod(p.c_str(), 0700);
    return p.string();
}
std::string checkXml(const std::string &text) {
    auto ctx = xmlNewParserCtxt();
    auto doc = xmlCtxtReadMemory(ctx, text.data(), int(text.size()), nullptr, nullptr, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
    std::string problem;
    if (!doc) {
        auto e = xmlCtxtGetLastError(ctx);
        problem = e && e->message ? trim(e->message) + " (" + std::to_string(e->line) + ")" : "XML";
    } else if (doc->intSubset) problem = "DTD";
    xmlFreeDoc(doc);
    xmlFreeParserCtxt(ctx);
    return problem;
}
std::string findProgram(const std::string &name) {
    const char *path = getenv("PATH");
    for (auto &d : splitList(path ? path : "/usr/bin:/bin", ":"))
        if (auto p = d + "/" + name; access(p.c_str(), X_OK) == 0) return p;
    return {};
}
static std::string withoutProgress(const std::string &output) {
    static const std::regex step(" *\\d+(%|M Scan)[^\\n\b]*"), blank("\b+( +\b+)*");
    return std::regex_replace(std::regex_replace(output, step, ""), blank, "");
}
Outcome runProgram(const Strings &argv, const std::string &input, const Strings &env, const std::atomic<bool> *cancel, std::atomic<int> *percent) {
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC)) throw std::runtime_error(strerror(errno));
    if (pipe2(out, O_CLOEXEC)) { close(in[0]); close(in[1]); throw std::runtime_error(strerror(errno)); }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], 0);
    posix_spawn_file_actions_adddup2(&actions, out[1], 1);
    posix_spawn_file_actions_adddup2(&actions, out[1], 2);
    posix_spawnattr_t attributes; // the program must not inherit that SIGPIPE is ignored
    posix_spawnattr_init(&attributes);
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF);
    std::vector<char *> args, vars;
    for (auto &a : argv) args.push_back(const_cast<char *>(a.c_str()));
    args.push_back(nullptr);
    for (char **e = environ; *e; ++e) {
        std::string name(*e, strcspn(*e, "=") + 1);
        if (std::none_of(env.begin(), env.end(), [&](auto &v) { return v.starts_with(name); })) vars.push_back(*e);
    }
    for (auto &v : env) vars.push_back(const_cast<char *>(v.c_str()));
    vars.push_back(nullptr);
    pid_t pid;
    int error = posix_spawnp(&pid, args[0], &actions, &attributes, args.data(), vars.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    close(in[0]);
    close(out[1]);
    if (error) { close(in[1]); close(out[0]); throw std::runtime_error(argv[0] + ": " + strerror(error)); }
    fcntl(in[1], F_SETFL, O_NONBLOCK);
    Outcome result;
    size_t sent = 0;
    int writeEnd = in[1];
    bool stopped = false;
    while (true) {
        if (writeEnd >= 0 && sent >= input.size()) { close(writeEnd); writeEnd = -1; }
        pollfd p[2] = {{out[0], POLLIN, 0}, {writeEnd, POLLOUT, 0}};
        poll(p, 2, 200);
        if (cancel && *cancel && !stopped) { kill(pid, SIGTERM); stopped = true; }
        if (writeEnd >= 0 && p[1].revents) {
            ssize_t n = write(writeEnd, input.data() + sent, input.size() - sent);
            if (n > 0) sent += size_t(n);
            else if (errno != EAGAIN && errno != EINTR) sent = input.size();
        }
        if (p[0].revents) {
            char buf[8192];
            ssize_t n = read(out[0], buf, sizeof buf);
            if (n > 0) {
                if (percent && result.output.size() > 65536) result.output = withoutProgress(result.output);
                if (result.output.size() < (1u << 20)) result.output.append(buf, size_t(n));
                size_t sign = percent ? result.output.rfind('%') : std::string::npos, from = sign;
                while (sign != std::string::npos && from > 0 && isdigit(static_cast<unsigned char>(result.output[from - 1]))) --from;
                if (sign != from && sign - from <= 3) *percent = std::max(int(*percent), std::min(100, atoi(result.output.c_str() + from))); // 7-Zip may go back a little
            }
            else if (n == 0 || errno != EINTR) break;
        }
    }
    if (writeEnd >= 0) close(writeEnd);
    close(out[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (stopped) throw Cancelled();
    if (percent) result.output = withoutProgress(result.output);
    result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    return result;
}
void openExternally(const std::string &address) {
    std::thread([address] { try { runProgram({"xdg-open", address}); } catch (const std::exception &) {} }).detach();
}
std::string sha256Hex(const std::string &data) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    EVP_Digest(data.data(), data.size(), md, &n, EVP_sha256(), nullptr);
    std::string out;
    char b[3];
    for (unsigned i = 0; i < n; ++i) { snprintf(b, sizeof b, "%02X", md[i]); out += b; }
    return out;
}

// ---------------------------------------------------------------- Preferences
static std::string preferencesFile() { return xdgDir("XDG_CONFIG_HOME", ".config") + "/preferences.json"; }
Preferences Preferences::load() {
    Preferences p;
    try {
        Json j = Json::parse(readFile(preferencesFile()));
        p.server = j.str("server");
        p.userName = j.str("userName");
        p.otherUser = j.str("otherUser");
        p.language = j.str("language");
        p.font = j.str("font");
        if (j.has("colorMode")) p.colorMode = j.str("colorMode");
        p.https = j.flag("https", true);
        p.remember = j.flag("remember");
        p.method = int(std::clamp<int64_t>(j.num("method"), 0, 2));
        p.idleLockMinutes = int(std::clamp<int64_t>(j.num("idleLockMinutes", 10), 0, 1440));
        p.trusted = j.strings("trustedCertificates");
    } catch (const std::exception &) {} // first run, or a damaged file: defaults
    return p;
}
void Preferences::save() const {
    Json j;
    j.set("server", server).set("userName", userName).set("otherUser", otherUser).set("language", language).set("colorMode", colorMode).set("font", font)
        .set("https", https).set("remember", remember).set("method", method).set("idleLockMinutes", idleLockMinutes).set("trustedCertificates", trusted);
    writeFile(preferencesFile(), j.dump(2) + "\n", 0600);
}
