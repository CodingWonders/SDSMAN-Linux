// REST client of the SDS server.
#pragma once
#include "json.h"
#include "task.h"
#include "util.h"
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>

struct ApiError : std::runtime_error {
    int status; // 0: no answer from the server
    Json problem;
    ApiError(int s, const std::string &message, Json p = {}) : std::runtime_error(message), status(s), problem(std::move(p)) {}
};
struct Certificate {
    std::string sha256, sha1, subject, issuer, from, to, problem;
};
struct UntrustedCertificate : ApiError {
    Certificate certificate;
    explicit UntrustedCertificate(Certificate c);
};
std::string describeError(const std::exception &e);

struct Endpoint {
    std::string host;
    int port = 8352;
    bool https = true;
    // Reads "host", "host:port" or a full address. Throws std::runtime_error.
    static Endpoint parse(const std::string &text, bool https);
    std::string hostPort() const;
    std::string base() const { return (https ? "https://" : "http://") + hostPort() + "/"; }
};

std::string seg(const std::string &value); // for one part of a path
inline std::string seg(int64_t value) { return std::to_string(value); }
std::string query(const Options &values);  // empty values are left out

using Progress = std::shared_ptr<std::atomic<int>>;

class Client : public std::enable_shared_from_this<Client> {
public:
    Client(Endpoint endpoint, bool negotiate, Strings trusted);
    ~Client();
    Client(const Client &) = delete;
    const Endpoint endpoint;
    const bool negotiate; // Kerberos instead of the session cookie

    struct Request {
        std::string method, path;
        std::string body, type;     // sent when type is not empty
        std::string uploadFile;     // sent instead of body
        std::string downloadFile;   // receives the answer
        long timeoutMs = 30000;     // 0: none
        Progress progress;
        CancelFlag cancel;
    };
    std::string perform(const Request &request); // blocking, from any thread
    Task<Json> send(Request request);
    Task<Json> get(std::string path);
    Task<Json> post(std::string path, Json body = {});
    Task<Json> put(std::string path, Json body);
    Task<Json> patch(std::string path, Json body);
    Task<> remove(std::string path, bool optional = false);
    Task<std::optional<std::string>> xml(std::string path);    // nothing on 404
    Task<> setXml(std::string path, std::string text);         // empty text deletes
    Task<Json> upload(std::string file, Progress progress, CancelFlag cancel);
    void trust(const std::string &sha256);

private:
    struct Handle;
    std::unique_ptr<Handle> take();
    std::mutex lock_, cookieLock_;
    std::vector<std::unique_ptr<Handle>> idle_;
    Strings trusted_;
    void *share_;
};
using ClientPtr = std::shared_ptr<Client>;

// Downloads a public file, checking its hash when there is one. Blocking.
void downloadPublic(const std::string &url, const std::string &destination, const std::string &sha256, const std::string &md5, Progress progress, CancelFlag cancel);

// --- Kerberos ticket of another account, kept in a cache of this process only.
void kerberosSignIn(const std::string &user, const std::string &password); // blocking
void useKerberosCache(bool own); // from the Xt thread, before a client starts
void forgetKerberosTicket();

// --- Password in the desktop's keyring, through secret-tool. Blocking.
bool keyringAvailable();
std::string keyringLookup(const std::string &server, const std::string &user);
bool keyringStore(const std::string &server, const std::string &user, const std::string &password);
void keyringForget(const std::string &server, const std::string &user);
