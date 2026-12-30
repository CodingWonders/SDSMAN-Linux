#include "json.h"
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace {
const Json kNull;
struct Parser {
    const std::string &s;
    size_t i = 0;
    [[noreturn]] void fail(const char *what) { throw std::runtime_error(std::string("Invalid JSON: ") + what); }
    void space() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
    bool eat(char c) { space(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    void need(char c) { if (!eat(c)) fail("unexpected character"); }
    unsigned hex4() {
        unsigned v = 0;
        if (i + 4 > s.size() || std::from_chars(&s[i], &s[i] + 4, v, 16).ptr != &s[i] + 4) fail("bad escape");
        i += 4;
        return v;
    }
    static void utf8(std::string &out, unsigned c) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
        else { out += char(0xF0 | c >> 18); out += char(0x80 | (c >> 12 & 63)); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
    }
    std::string string() {
        need('"');
        std::string out;
        while (true) {
            if (i >= s.size()) fail("unterminated string");
            char c = s[i++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) fail("unterminated string");
            switch (c = s[i++]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                unsigned u = hex4();
                if (u >= 0xD800 && u < 0xDC00 && s.compare(i, 2, "\\u") == 0) {
                    i += 2;
                    unsigned low = hex4();
                    u = low >= 0xDC00 && low < 0xE000 ? 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00) : 0xFFFD;
                } else if (u >= 0xD800 && u < 0xE000) u = 0xFFFD;
                utf8(out, u);
                break;
            }
            default: out += c;
            }
        }
    }
    Json value(int depth) {
        if (depth > 200) fail("too deep");
        space();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            ++i;
            Json::Object o;
            if (eat('}')) return Json::object();
            do { space(); std::string k = string(); need(':'); o.emplace_back(std::move(k), value(depth + 1)); } while (eat(','));
            need('}');
            return Json::object(std::move(o));
        }
        if (c == '[') {
            ++i;
            Json::Array a;
            if (eat(']')) return Json(std::move(a));
            do a.push_back(value(depth + 1)); while (eat(','));
            need(']');
            return Json(std::move(a));
        }
        if (c == '"') return Json(string());
        if (!s.compare(i, 4, "true")) { i += 4; return Json(true); }
        if (!s.compare(i, 5, "false")) { i += 5; return Json(false); }
        if (!s.compare(i, 4, "null")) { i += 4; return Json(); }
        size_t start = i;
        while (i < s.size() && (isdigit((unsigned char)s[i]) || strchr_(s[i]))) ++i;
        int64_t n;
        auto r = std::from_chars(&s[start], s.data() + i, n);
        if (i > start && r.ec == std::errc() && r.ptr == s.data() + i) return Json(n);
        double d;
        auto rd = std::from_chars(&s[start], s.data() + i, d);
        if (i == start || rd.ec != std::errc() || rd.ptr != s.data() + i) fail("unexpected character");
        return Json(d);
    }
    static bool strchr_(char c) { return c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E'; }
};
void quote(std::string &out, const std::string &s) {
    out += '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += char(c);
    }
    out += '"';
}
} // namespace

Json Json::parse(const std::string &text) {
    Parser p{text};
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) p.i = 3;
    Json v = p.value(0);
    p.space();
    if (p.i != text.size()) p.fail("trailing text");
    return v;
}
const Json::Array &Json::items() const { static const Array none; auto a = std::get_if<Array>(&v_); return a ? *a : none; }
const Json::Object &Json::members() const { static const Object none; auto o = std::get_if<Object>(&v_); return o ? *o : none; }
const Json &Json::operator[](const std::string &name) const {
    for (auto &m : members()) if (m.first == name) return m.second;
    return kNull;
}
Json &Json::set(const std::string &name, Json value) {
    if (!isObject()) v_ = Object{};
    auto &o = std::get<Object>(v_);
    for (auto &m : o) if (m.first == name) { m.second = std::move(value); return *this; }
    o.emplace_back(name, std::move(value));
    return *this;
}
void Json::remove(const std::string &name) {
    if (auto o = std::get_if<Object>(&v_)) std::erase_if(*o, [&](auto &m) { return m.first == name; });
}
std::vector<std::string> Json::strings(const std::string &name) const {
    std::vector<std::string> out;
    for (auto &j : (*this)[name].items()) out.push_back(j.text());
    return out;
}
std::string Json::text() const {
    if (auto s = std::get_if<std::string>(&v_)) return *s;
    if (isNull()) return {};
    return dump();
}
int64_t Json::integer(int64_t fallback) const {
    if (auto n = std::get_if<int64_t>(&v_)) return *n;
    if (auto d = std::get_if<double>(&v_)) return int64_t(*d);
    return fallback;
}
std::string Json::dump(int indent) const { std::string out; write(out, indent, 0); return out; }
void Json::write(std::string &out, int indent, int level) const {
    auto line = [&](int l) { if (indent >= 0) { out += '\n'; out.append(size_t(indent * l), ' '); } };
    if (isNull()) out += "null";
    else if (auto b = std::get_if<bool>(&v_)) out += *b ? "true" : "false";
    else if (auto n = std::get_if<int64_t>(&v_)) out += std::to_string(*n);
    else if (auto d = std::get_if<double>(&v_)) { char buf[40]; auto r = std::to_chars(buf, buf + sizeof buf, *d); out.append(buf, r.ptr); }
    else if (auto s = std::get_if<std::string>(&v_)) quote(out, *s);
    else {
        bool arr = isArray(), first = true;
        out += arr ? '[' : '{';
        auto next = [&] { if (!first) out += ','; first = false; line(level + 1); };
        for (auto &j : items()) { next(); j.write(out, indent, level + 1); }
        for (auto &m : members()) { next(); quote(out, m.first); out += indent >= 0 ? ": " : ":"; m.second.write(out, indent, level + 1); }
        if (!first) line(level);
        out += arr ? ']' : '}';
    }
}
