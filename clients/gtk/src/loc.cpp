// SPDX-License-Identifier: GPL-3.0-or-later
#include "loc.hpp"
#include "util.hpp"
#include <algorithm>
#include <gio/gio.h>
#include <map>

namespace sds {

using Table = std::map<std::string, std::string>; // "section\nkey", lower case
static Table english, current;
static std::vector<Language> known;
static const char *const Root = "/net/codingwonders/SdsManager/language/";

static std::string resource(const std::string &path) {
    GBytes *b = g_resources_lookup_data(path.c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!b) return {};
    gsize n = 0;
    auto *p = static_cast<const char *>(g_bytes_get_data(b, &n));
    std::string s(p, n);
    g_bytes_unref(b);
    return s;
}

static std::string decode(std::string s) {
    std::erase(s, '"');
    static const std::pair<const char *, const char *> codes[] = {
        {"{quot;}", "\""}, {"{lbrace;}", "\x01"}, {"{rbrace;}", "\x02"}, {"{crlf;}", "\n"}, {"{space;}", " "}, {"{tab;}", "\t"}};
    for (auto &[from, to] : codes) s = replace_all(std::move(s), from, to);
    return s;
}

// only: read just the section [only] of a file with one section per language.
static void read(const std::string &text, Table &into, const std::string &only = "") {
    std::string section;
    for (auto &raw : split(text, "\n")) {
        std::string line = trim(raw);
        if (line.starts_with("\xEF\xBB\xBF")) line = line.substr(3);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[' && line.back() == ']') { section = lower(line.substr(1, line.size() - 2)); continue; }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (!only.empty() && section != lower(only)) continue;
        into[(only.empty() ? section : "gtk") + "\n" + lower(trim(line.substr(0, eq)))] = decode(trim(line.substr(eq + 1)));
    }
}

static void load(const std::string &code, Table &into) {
    into.clear();
    read(resource(Root + code + ".ini"), into);
    read(resource(std::string(Root) + "gtk.ini"), into, code);
}

void loc::init(const std::string &wanted) {
    if (known.empty()) {
        char **names = g_resources_enumerate_children(Root, G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
        for (char **n = names; n && *n; n++) {
            std::string file = *n;
            if (file == "gtk.ini" || !file.ends_with(".ini")) continue;
            Table t;
            read(resource(Root + file).substr(0, 600), t);
            known.push_back({file.substr(0, file.size() - 4), t["languagefileinformation\nlanguagename"]});
        }
        g_strfreev(names);
        std::ranges::sort(known, {}, &Language::name);
        load("en-US", english);
    }
    std::string code = wanted;
    if (code.empty()) {
        for (auto *l = g_get_language_names(); *l && code.empty(); l++) {
            std::string sys = replace_all(split(*l, ".")[0], "_", "-");
            for (auto &k : known)
                if (lower(k.code) == lower(sys)) code = k.code;
            for (auto &k : known)
                if (code.empty() && sys.size() >= 2 && lower(k.code.substr(0, 2)) == lower(sys.substr(0, 2))) code = k.code;
        }
    }
    load(code.empty() ? "en-US" : code, current);
}

const std::vector<Language> &loc::languages() { return known; }

static const std::string *find(const std::string &section, const std::string &key) {
    std::string id = lower(section) + "\n" + lower(key);
    if (auto i = current.find(id); i != current.end()) return &i->second;
    if (auto i = english.find(id); i != english.end()) return &i->second;
    return nullptr;
}

bool loc::has(const std::string &section, const std::string &key) { return find(section, key) != nullptr; }

static std::string grouped(int64_t n) {
    char *s = g_strdup_printf("%'" G_GINT64_FORMAT, gint64(n));
    std::string r = s;
    g_free(s);
    return r;
}

std::string T(const std::string &section, const std::string &key, const std::vector<Arg> &args) {
    auto *found = find(section, key);
    if (!found) {
        g_warning("missing text: [%s] %s", section.c_str(), key.c_str());
        return key;
    }
    std::string out;
    const std::string &s = *found;
    for (size_t i = 0; i < s.size(); i++) {
        size_t end;
        if (!args.empty() && s[i] == '{' && i + 1 < s.size() && g_ascii_isdigit(s[i + 1]) && (end = s.find('}', i)) != std::string::npos) {
            size_t n = size_t(s[i + 1] - '0');
            bool group = s.substr(i, end - i).find(":N") != std::string::npos;
            if (n < args.size()) {
                auto &a = args[n];
                out += !a.numeric ? a.text : group ? grouped(a.number) : std::to_string(a.number);
            }
            i = end;
        } else out += s[i] == '\x01' ? '{' : s[i] == '\x02' ? '}' : s[i];
    }
    return out;
}

std::string L(const std::string &section, const std::string &key, const std::vector<Arg> &args) {
    std::string s = T(section, key, args);
    // Chinese puts the mnemonic in brackets at the end: "name(&N)".
    if (auto p = s.find("(&"); p != std::string::npos && p + 3 < s.size() && s[p + 3] == ')') s.erase(p, 4);
    std::erase(s, '&');
    if (s.starts_with("< ")) s = s.substr(2);
    if (s.ends_with(" >")) s.resize(s.size() - 2);
    s = trim(s);
    if (s.ends_with(":")) s = trim(s.substr(0, s.size() - 1));
    if (s.ends_with("：")) s.resize(s.size() - 3);
    return s;
}

std::string value_text(const std::string &kind, const std::string &value) {
    std::string key = kind + "." + value;
    return value.empty() || !loc::has("Values", key) ? value : T("Values", key);
}

std::string count_text(size_t n, const std::string &what, const std::string &detail) {
    return T("Items", what + (n == 1 ? ".One" : ".Many"), {n, detail});
}

} // namespace sds
