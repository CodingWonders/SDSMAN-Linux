// Translations, text formatting, files and preferences.
#pragma once
#include "json.h"
#include <atomic>
#include <optional>
#include <string>
#include <vector>

using Strings = std::vector<std::string>;
using Options = std::vector<std::pair<std::string, std::string>>; // value, text shown

// --- Translations: the language files of the Windows program, by section and key.
void loadLanguages(const std::string &code); // "" follows the locale
const Options &availableLanguages();         // code, name
std::string currentLanguage();
bool hasText(const std::string &section, const std::string &key);
std::string tr(const std::string &section, const std::string &key);
std::string format(std::string pattern, const Strings &args); // {0}, {1}...
template <class... A> std::string trf(const std::string &section, const std::string &key, const A &...args);

// --- Formatting
inline std::string toText(const std::string &s) { return s; }
inline std::string toText(const char *s) { return s; }
template <class N> std::string toText(N n) { return std::to_string(n); }
template <class... A> std::string trf(const std::string &section, const std::string &key, const A &...args) {
    return format(tr(section, key), Strings{toText(args)...});
}
std::string trim(const std::string &s);
std::string lower(std::string s);
bool sameText(const std::string &a, const std::string &b); // ASCII case ignored
std::string join(const Strings &list, const std::string &separator = ", ");
Strings splitList(const std::string &text, const char *separators = ",;");
std::string wrapText(const std::string &text, size_t columns);
std::string formatBytes(int64_t bytes);
std::string formatDuration(double seconds);
std::optional<double> parseUtc(const std::string &iso);         // seconds since the epoch
std::string isoUtc(double seconds);
std::string formatDate(const std::string &iso, bool longForm = false);
std::optional<double> parseLocalDate(const std::string &text);  // YYYY-MM-DD [HH:MM]
double nowSeconds();
double upSeconds(); // since the computer started, sleep included; setting the clock does not change it
std::string describeValue(const std::string &kind, const std::string &value);
Options describeValues(const std::string &kind, const Strings &values, const char *emptyLabel = nullptr);
std::string describeJobProgress(const Json &job);
bool jobFinished(const Json &job);
Json jobResult(const Json &job); // resultJson parsed, null when there is none
std::string normalizeMac(const std::string &text); // "" when not a MAC address
std::string normalizeGuid(const std::string &text); // "" when not a GUID
std::optional<int64_t> parseInteger(const std::string &text);

// --- Known values of the server's enums
namespace enums {
extern const Strings architectures, responsePolicies, accountLocations, joinRights, logLevels, transferModes, pendingStatuses, aclAccess, filterPolicies, imageFilterTypes, driverFilterTypes, chassisTypes;
}

// --- Files and programs
std::string readFile(const std::string &path);                    // throws std::runtime_error
void writeFile(const std::string &path, const std::string &data, int mode = 0644);
std::string xdgDir(const char *variable, const char *fallback);    // .../sdsman-motif, created
std::string checkXml(const std::string &text);                    // "" when well formed, else the problem
std::string findProgram(const std::string &name);
// Runs a program without a shell. input is written to its stdin.
struct Outcome { int status = -1; std::string output; };
// `percent` gets the last "12%" that the program wrote; what 7-Zip writes of its progress is then left out of the output.
Outcome runProgram(const Strings &argv, const std::string &input = {}, const Strings &env = {}, const std::atomic<bool> *cancel = nullptr, std::atomic<int> *percent = nullptr);
void openExternally(const std::string &address);
std::string sha256Hex(const std::string &data);

// --- What the program remembers between runs. Passwords are never in it.
struct Preferences {
    std::string server, userName, otherUser, language, colorMode = "system", font; // font: "" for the one of the desktop
    bool https = true, remember = false;
    int method = 0; // 0 Kerberos ticket, 1 other account, 2 password
    int idleLockMinutes = 10;
    Strings trusted; // SHA-256 of the certificates the user accepted
    static Preferences load();
    void save() const;
};
