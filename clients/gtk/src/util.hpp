// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "json.hpp"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace sds {

std::string trim(const std::string &s);
std::string lower(const std::string &s); // Unicode
bool same(const std::string &a, const std::string &b); // case ignored
bool contains(const std::string &text, const std::string &part); // case ignored
std::vector<std::string> split(const std::string &s, const std::string &separator);
std::string join(const std::vector<std::string> &items, const std::string &separator = ", ");
std::string replace_all(std::string s, const std::string &from, const std::string &to);
std::vector<std::string> split_list(const std::string &text); // at commas and semicolons
std::string escape(const std::string &text); // for Pango markup
std::string basename_of(const std::string &path); // of a Linux or a Windows path
bool whole_number(const std::string &text, int64_t &value);
bool valid_file_name(const std::string &text); // as Windows sees it
std::string xml_problem(const std::string &text); // empty: well formed
std::string read_file(const std::string &path); // throws
void write_file(const std::string &path, const std::string &text, int mode = 0600); // throws
std::string hash_text(const std::string &text); // SHA-256

std::string format_bytes(int64_t bytes);
std::string format_duration(double seconds);
double unix_time(const std::string &utc); // of an ISO 8601 time; 0 when there is none
std::string format_date(const std::string &utc); // in local time
std::string describe_progress(const Json &job);
inline bool job_finished(const Json &job) { return job["status"].str() == "Succeeded" || job["status"].str() == "Failed"; }

// Normalizes a MAC address or SMBIOS GUID; empty when it is not one.
std::string clean_mac(const std::string &text);
std::string clean_guid(const std::string &text);

} // namespace sds
