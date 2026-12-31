// SPDX-License-Identifier: GPL-3.0-or-later
#include "util.hpp"
#include "async.hpp"
#include "loc.hpp"
#include <cmath>
#include <glib/gstdio.h>

namespace sds {

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
std::string lower(const std::string &s) {
    char *p = g_utf8_strdown(s.c_str(), -1);
    std::string r = p;
    g_free(p);
    return r;
}
bool same(const std::string &a, const std::string &b) { return lower(a) == lower(b); }
bool contains(const std::string &text, const std::string &part) { return lower(text).find(lower(part)) != std::string::npos; }

std::vector<std::string> split(const std::string &s, const std::string &sep) {
    std::vector<std::string> r;
    size_t at = 0, p;
    while ((p = s.find(sep, at)) != std::string::npos) { r.push_back(s.substr(at, p - at)); at = p + sep.size(); }
    r.push_back(s.substr(at));
    return r;
}
std::string join(const std::vector<std::string> &items, const std::string &sep) {
    std::string r;
    for (size_t i = 0; i < items.size(); i++) r += (i ? sep : "") + items[i];
    return r;
}
std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}
std::vector<std::string> split_list(const std::string &text) {
    std::vector<std::string> r;
    for (auto &part : split(replace_all(text, ";", ","), ","))
        if (auto t = trim(part); !t.empty()) r.push_back(t);
    return r;
}
std::string escape(const std::string &text) {
    char *p = g_markup_escape_text(text.c_str(), -1);
    std::string r = p;
    g_free(p);
    return r;
}
std::string basename_of(const std::string &path) {
    auto p = path.find_last_of("/\\");
    return p == std::string::npos ? path : path.substr(p + 1);
}
bool whole_number(const std::string &text, int64_t &value) {
    std::string t = trim(text);
    gint64 v = 0;
    if (!g_ascii_string_to_signed(t.c_str(), 10, G_MININT32, G_MAXINT32, &v, nullptr)) return false;
    value = v;
    return true;
}
bool valid_file_name(const std::string &text) {
    return text.find_first_of("\\/:*?\"<>|") == std::string::npos && text != "." && text != "..";
}

std::string xml_problem(const std::string &text) {
    // GMarkup reads all of XML that an unattend file uses, but not a DOCTYPE with entities, which
    // Windows Setup does not take either.
    std::string body = text.starts_with("\xEF\xBB\xBF") ? text.substr(3) : text;
    static const GMarkupParser nothing = {};
    GMarkupParseContext *c = g_markup_parse_context_new(&nothing, G_MARKUP_DEFAULT_FLAGS, nullptr, nullptr);
    GError *e = nullptr;
    if (g_markup_parse_context_parse(c, body.data(), gssize(body.size()), &e)) g_markup_parse_context_end_parse(c, &e);
    g_markup_parse_context_free(c);
    return take_error(e);
}

std::string read_file(const std::string &path) {
    char *p = nullptr;
    gsize n = 0;
    GError *e = nullptr;
    if (!g_file_get_contents(path.c_str(), &p, &n, &e)) throw std::runtime_error(take_error(e));
    std::string s(p, n);
    g_free(p);
    // Notepad saves "Unicode" files as UTF-16.
    if (s.starts_with("\xFF\xFE") || s.starts_with("\xFE\xFF")) {
        if (char *u = g_convert(s.data(), gssize(s.size()), "UTF-8", "UTF-16", nullptr, &n, nullptr)) {
            s.assign(u, n);
            g_free(u);
        }
    }
    return s;
}
void write_file(const std::string &path, const std::string &text, int mode) {
    GError *e = nullptr;
    if (!g_file_set_contents_full(path.c_str(), text.data(), gssize(text.size()), G_FILE_SET_CONTENTS_CONSISTENT, mode, &e))
        throw std::runtime_error(take_error(e));
}
std::string hash_text(const std::string &text) {
    char *h = g_compute_checksum_for_string(G_CHECKSUM_SHA256, text.data(), gssize(text.size()));
    std::string r = h;
    g_free(h);
    return r;
}

std::string format_bytes(int64_t bytes) {
    static const char *const units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024 && u < 4) { v /= 1024; u++; }
    char buf[64];
    if (u == 0) g_snprintf(buf, sizeof buf, "%" G_GINT64_FORMAT, gint64(bytes));
    else g_snprintf(buf, sizeof buf, "%.1f", v);
    return std::string(buf) + " " + value_text("Unit", units[u]);
}
std::string format_duration(double seconds) {
    int s = int(std::max(0.0, std::round(seconds)));
    if (s < 60) return std::to_string(s) + " s";
    int m = int(std::round(s / 60.0));
    if (m < 60) return std::to_string(m) + " min";
    return std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min";
}

static GDateTime *parse(const std::string &utc) {
    if (utc.empty()) return nullptr;
    GTimeZone *z = g_time_zone_new_utc();
    GDateTime *t = g_date_time_new_from_iso8601(utc.c_str(), z);
    g_time_zone_unref(z);
    if (t && g_date_time_get_year(t) <= 1) g_clear_pointer(&t, g_date_time_unref);
    return t;
}
double unix_time(const std::string &utc) {
    GDateTime *t = parse(utc);
    if (!t) return 0;
    double r = double(g_date_time_to_unix_usec(t)) / 1e6;
    g_date_time_unref(t);
    return r;
}
std::string format_date(const std::string &utc) {
    GDateTime *t = parse(utc);
    if (!t) return "";
    GDateTime *l = g_date_time_to_local(t);
    char *s = g_date_time_format(l, "%x %H:%M");
    std::string r = s ? s : "";
    g_free(s);
    g_date_time_unref(l);
    g_date_time_unref(t);
    return r;
}

std::string describe_progress(const Json &job) {
    if (job["status"].str() == "Queued") return T("JobProgress", "Waiting.Label");
    int64_t progress = job["progress"].i64();
    std::string percent = std::to_string(progress) + "%";
    double started = unix_time(job["startedUtc"].str());
    if (job_finished(job) || started == 0) return percent;
    double now = double(g_get_real_time()) / 1e6;
    std::string s = percent + ", " + T("JobProgress", "Elapsed.Label", {format_duration(now - started)});
    double saved = unix_time(job["progressUtc"].str());
    if (saved == 0) saved = now;
    double worked = saved - started;
    if (progress >= 2 && progress < 100 && worked >= 10) {
        double left = worked * double(100 - progress) / double(progress) - (now - saved);
        s += ", " + (left < 5 ? T("JobProgress", "AlmostDone.Label") : T("JobProgress", "Left.Label", {format_duration(left)}));
    }
    return s;
}

static std::string hex_digits(const std::string &text, const std::string &ignored) {
    std::string r;
    for (char c : trim(text)) {
        if (g_ascii_isxdigit(c)) r += g_ascii_toupper(c);
        else if (ignored.find(c) == std::string::npos) return "";
    }
    return r;
}
std::string clean_mac(const std::string &text) {
    std::string h = hex_digits(text, "-:. "), r;
    if (h.size() != 12) return "";
    for (size_t i = 0; i < 12; i += 2) r += (i ? "-" : "") + h.substr(i, 2);
    return r;
}
std::string clean_guid(const std::string &text) {
    std::string h = hex_digits(text, "-{} ");
    if (h.size() != 32) return "";
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

} // namespace sds
