// SPDX-License-Identifier: GPL-3.0-or-later
// Texts from the language files of SDS Manager (language/*.ini), plus gtk.ini for the few that
// only this client has. A text that a language lacks is shown in English.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sds {

struct Arg {
    std::string text;
    int64_t number = 0;
    bool numeric = false;
    Arg(std::string s) : text(std::move(s)) {}
    Arg(const char *s) : text(s) {}
    Arg(int n) : number(n), numeric(true) {}
    Arg(int64_t n) : number(n), numeric(true) {}
    Arg(size_t n) : number(int64_t(n)), numeric(true) {}
};

struct Language { std::string code, name; };

namespace loc {
void init(const std::string &code); // empty: the language of the system
const std::vector<Language> &languages();
bool has(const std::string &section, const std::string &key);
}

// The text of [section] key, with .NET style placeholders ({0}, {1:N0}) filled in.
std::string T(const std::string &section, const std::string &key, const std::vector<Arg> &args = {});
// The same for a label: without the mnemonic mark, the final colon and wizard arrows.
std::string L(const std::string &section, const std::string &key, const std::vector<Arg> &args = {});
// "Values" and "Items": server values and counted messages.
std::string value_text(const std::string &kind, const std::string &value);
std::string count_text(size_t n, const std::string &what, const std::string &detail = "");

} // namespace sds
