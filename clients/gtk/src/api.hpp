// SPDX-License-Identifier: GPL-3.0-or-later
// The REST API of an SDS server over libsoup. Nothing here blocks the main loop.
#pragma once
#include "async.hpp"
#include "json.hpp"
#include <functional>
#include <libsoup/soup.h>
#include <optional>
#include <string>
#include <vector>

namespace sds {

struct Endpoint {
    std::string host;
    bool https = true;
    int port = 0;
    static constexpr int HttpPort = 8350, HttpsPort = 8352;
    // Takes a pasted URL too, and keeps its host. Throws std::runtime_error.
    static Endpoint make(const std::string &host, bool https, int port);
    std::string base() const;
};

struct ApiError : std::runtime_error {
    int status; // 0: the server was not reached
    Json problem;
    ApiError(int status, const std::string &message, Json problem = {})
        : std::runtime_error(message), status(status), problem(std::move(problem)) {}
};
struct UntrustedCertificate : ApiError {
    Ref<GTlsCertificate> certificate;
    GTlsCertificateFlags errors;
    UntrustedCertificate(Ref<GTlsCertificate> c, GTlsCertificateFlags e, const std::string &m)
        : ApiError(0, m), certificate(std::move(c)), errors(e) {}
};
// The message of an error, with the fields that the server refused.
std::string describe_error(const std::exception &e);

enum class AuthMode { Password, Negotiate };
struct Credential { std::string user, password; }; // user: name, DOMAIN\name or name@domain

using Progress = std::function<void(int percent)>;
using Cancel = Ref<GCancellable>;
inline Cancel new_cancel() { return Cancel::take(g_cancellable_new()); }

std::string thumbprint(GTlsCertificate *c, GChecksumType type); // upper case hex

// Path segments and queries.
std::string seg(const std::string &value);
// query("search", text, "take", "200"): empty values are left out. No braces: GCC 14 crashes on
// lists with members of a class in a co_await expression.
inline std::string query() { return {}; }
template <class... More> std::string query(const std::string &name, const std::string &value, const More &...more) {
    std::string rest = query(more...);
    if (value.empty()) return rest;
    if (!rest.empty()) rest[0] = '&';
    return "?" + seg(name) + "=" + seg(value) + rest;
}

class Client : public std::enable_shared_from_this<Client> {
public:
    Client(Endpoint e, AuthMode mode, std::optional<Credential> credential = {});
    Client(const Client &) = delete;

    const Endpoint endpoint;
    const AuthMode mode;
    const std::optional<Credential> credential;

    // body: null for none; a string is sent as XML, anything else as JSON.
    Task<Json> send(std::string method, std::string path, Json body = {}, Cancel cancel = {}, guint timeout = 30);
    Task<std::string> send_text(std::string method, std::string path, Json body = {}, Cancel cancel = {}, guint timeout = 30);
    Task<Json> get(std::string path) { return send("GET", std::move(path)); }
    Task<Json> post(std::string path, Json body = {}) { return send("POST", std::move(path), std::move(body)); }
    Task<Json> put(std::string path, Json body) { return send("PUT", std::move(path), std::move(body)); }
    Task<Json> patch(std::string path, Json body) { return send("PATCH", std::move(path), std::move(body)); }
    Task<> del(std::string path);
    // The long poll of api/changes, on a connection of its own.
    Task<Json> changes(std::string path, Cancel cancel, guint timeout);

    Task<std::optional<std::string>> optional_text(std::string path); // nothing: 404
    Task<> set_optional_xml(std::string path, std::string xml);       // empty: DELETE

    Task<Json> upload(std::string file, Progress progress, Cancel cancel);
    Task<> delete_upload(std::string id);
    Task<> download(std::string path, std::string destination, Progress progress, Cancel cancel);

private:
    struct Channel; // connections that share their sign-in state
    struct ChannelFree { void operator()(Channel *c) const; };
    using ChannelPtr = std::unique_ptr<Channel, ChannelFree>;
    ChannelPtr main_, watch_;
    Ref<SoupCookieJar> jar_;

    ChannelPtr channel(int connections) const;
    struct Answer { int status = 0; std::string reason; Ref<SoupMessage> message; Ref<GInputStream> stream; };
    using Prepare = std::function<void(SoupMessage *)>;
    Task<Answer> exchange(Channel &ch, std::string method, std::string path, Prepare prepare, GCancellable *cancel);
    Task<std::string> talk(Channel &ch, std::string method, std::string path, Json body, Cancel cancel, guint timeout);
};
using ClientPtr = std::shared_ptr<Client>;

struct Session {
    ClientPtr client;
    Json account;
    bool admin() const { return account["isAdmin"].b(); }
    std::string name() const { return account["name"].str(); }
};
using SessionPtr = std::shared_ptr<Session>;

// Credential missing in Negotiate mode: the Kerberos ticket of this session.
Task<SessionPtr> sign_in(Endpoint e, AuthMode mode, std::optional<Credential> credential);
Task<> sign_out(SessionPtr s); // best effort, 5 seconds at most

} // namespace sds
