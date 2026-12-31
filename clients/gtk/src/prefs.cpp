// SPDX-License-Identifier: GPL-3.0-or-later
#include "prefs.hpp"
#include "loc.hpp"
#include "util.hpp"
#include <libsecret/secret.h>

namespace sds {

static std::string config_file() { return std::string(g_get_user_config_dir()) + "/sds-manager-gtk/preferences.json"; }

void Preferences::load() {
    if (!g_file_test(config_file().c_str(), G_FILE_TEST_EXISTS)) return;
    try {
        Json j = Json::parse(read_file(config_file()));
        server = j["serverAddress"].str();
        https = j["useHttps"].b(true);
        port = int(j["port"].i64());
        std::string m = j["signInMethod"].str();
        method = m == "kerberos" ? SignInMethod::Kerberos : m == "otherAccount" ? SignInMethod::OtherAccount : SignInMethod::Password;
        user = j["userName"].str();
        other_user = j["otherUserName"].str();
        remember_password = j["rememberPassword"].b();
        color_mode = j["colorMode"].str();
        language = j["languageCode"].str();
        idle_lock_minutes = int(j["idleLockMinutes"].i64(10));
        width = int(j["windowWidth"].i64(width));
        height = int(j["windowHeight"].i64(height));
        for (auto &t : j["trustedCertificates"].strings()) trusted.insert(t);
    } catch (const std::exception &e) {
        g_warning("Could not read %s: %s", config_file().c_str(), e.what());
    }
}

void Preferences::save() const {
    Json j;
    j.set("serverAddress", server).set("useHttps", https).set("port", port);
    j.set("signInMethod", method == SignInMethod::Kerberos ? "kerberos" : method == SignInMethod::OtherAccount ? "otherAccount" : "password");
    j.set("userName", user).set("otherUserName", other_user).set("rememberPassword", remember_password);
    j.set("colorMode", color_mode).set("languageCode", language).set("idleLockMinutes", idle_lock_minutes);
    j.set("windowWidth", width).set("windowHeight", height);
    j.set("trustedCertificates", Json::array({trusted.begin(), trusted.end()}));
    try {
        g_mkdir_with_parents((std::string(g_get_user_config_dir()) + "/sds-manager-gtk").c_str(), 0700);
        write_file(config_file(), j.dump(true));
    } catch (const std::exception &e) {
        g_warning("Could not write %s: %s", config_file().c_str(), e.what());
    }
}

Preferences &prefs() {
    static Preferences p;
    return p;
}

std::string picture_path(const std::string &account) {
    std::string dir = std::string(g_get_user_data_dir()) + "/sds-manager-gtk/pictures";
    g_mkdir_with_parents(dir.c_str(), 0700);
    char *up = g_utf8_strup(account.c_str(), -1);
    std::string path = dir + "/" + hash_text(up) + ".png";
    g_free(up);
    return path;
}

static const SecretSchema *schema() {
    static const SecretSchema s = {
        "net.codingwonders.SdsManager", SECRET_SCHEMA_NONE,
        {{"server", SECRET_SCHEMA_ATTRIBUTE_STRING}, {"user", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}},
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    return &s;
}

Task<std::string> secrets::lookup(std::string server, std::string user) {
    user = lower(user);
    auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) {
        secret_password_lookup(schema(), nullptr, cb, d, "server", server.c_str(), "user", user.c_str(), nullptr);
    });
    GError *e = nullptr;
    char *p = secret_password_lookup_finish(res.get(), &e);
    if (e) throw std::runtime_error(take_error(e));
    std::string r = p ? p : "";
    secret_password_free(p);
    co_return r;
}

Task<bool> secrets::has(std::string server, std::string user) {
    user = lower(user);
    auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) {
        secret_password_search(schema(), SECRET_SEARCH_NONE, nullptr, cb, d, "server", server.c_str(), "user", user.c_str(), nullptr);
    });
    GError *e = nullptr;
    GList *items = secret_password_search_finish(res.get(), &e);
    if (e) g_debug("Secret Service: %s", take_error(e).c_str());
    bool found = items != nullptr;
    g_list_free_full(items, g_object_unref);
    co_return found;
}

Task<> secrets::store(std::string server, std::string user, std::string password) {
    std::string label = "SDS Manager - " + user + " @ " + server;
    user = lower(user);
    auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) {
        secret_password_store(schema(), SECRET_COLLECTION_DEFAULT, label.c_str(), password.c_str(), nullptr, cb, d,
                              "server", server.c_str(), "user", user.c_str(), nullptr);
    });
    GError *e = nullptr;
    if (!secret_password_store_finish(res.get(), &e)) throw std::runtime_error(e ? take_error(e) : "Secret Service");
}

Task<> secrets::forget(std::string server, std::string user) {
    user = lower(user);
    auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) {
        secret_password_clear(schema(), nullptr, cb, d, "server", server.c_str(), "user", user.c_str(), nullptr);
    });
    GError *e = nullptr;
    secret_password_clear_finish(res.get(), &e);
    if (e) g_debug("Secret Service: %s", take_error(e).c_str());
}

} // namespace sds
