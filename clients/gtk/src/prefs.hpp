// SPDX-License-Identifier: GPL-3.0-or-later
// What the program remembers, in $XDG_CONFIG_HOME/sds-manager-gtk. Never a password: those go to
// the Secret Service (secrets.hpp).
#pragma once
#include "async.hpp"
#include <set>
#include <string>

namespace sds {

enum class SignInMethod { Kerberos, OtherAccount, Password };

struct Preferences {
    std::string server;
    bool https = true;
    int port = 0; // 0: the default one
    SignInMethod method = SignInMethod::Password;
    std::string user;
    std::string other_user;
    bool remember_password = false;
    std::string color_mode; // "", "light" or "dark"
    std::string language;   // empty: the one of the system
    int idle_lock_minutes = 10; // 0: never
    int width = 1180, height = 760;
    std::set<std::string> trusted; // SHA-256 thumbprints of certificates

    void load();
    void save() const;
};

Preferences &prefs();

// Account pictures: $XDG_DATA_HOME/sds-manager-gtk/pictures, one 256 pixel PNG per account.
std::string picture_path(const std::string &account);

// Passwords saved in the Secret Service, one per server and account.
namespace secrets {
Task<std::string> lookup(std::string server, std::string user); // empty: none
Task<bool> has(std::string server, std::string user); // does not unlock the keyring
Task<> store(std::string server, std::string user, std::string password); // throws
Task<> forget(std::string server, std::string user);
}

} // namespace sds
