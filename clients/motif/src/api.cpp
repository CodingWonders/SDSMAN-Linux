#include "api.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <curl/curl.h>
#include <filesystem>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <unistd.h>

#define USER_AGENT "SdsManager/" SDSMAN_VERSION

UntrustedCertificate::UntrustedCertificate(Certificate c)
    : ApiError(0, tr("SdsUntrustedCertificateException", "ServersCertificateNotTrustedComputer.Message")), certificate(std::move(c)) {}

std::string describeError(const std::exception &e) {
    std::string text = e.what();
    if (auto api = dynamic_cast<const ApiError *>(&e))
        for (auto &[name, messages] : api->problem["errors"].members())
            for (auto &m : messages.items()) text += "\n" + (name.empty() ? "" : name + ": ") + m.text();
    return text;
}

Endpoint Endpoint::parse(const std::string &text, bool https) {
    Endpoint e;
    e.https = https;
    std::string s = trim(text);
    if (auto at = s.find("://"); at != std::string::npos) {
        auto scheme = lower(s.substr(0, at));
        if (scheme != "http" && scheme != "https") throw std::runtime_error(trf("SdsServerEndpoint", "NotValidServerNameAddress.Message", trim(text)));
        e.https = scheme == "https";
        s.erase(0, at + 3);
    }
    s = s.substr(0, s.find('/'));
    if (s.empty()) throw std::runtime_error(tr("SdsServerEndpoint", "EnterAddressSDSServer.Message"));
    e.port = e.https ? 8352 : 8350;
    std::string port;
    if (s[0] == '[') {
        auto end = s.find(']');
        e.host = s.substr(1, end == std::string::npos ? end : end - 1);
        if (end != std::string::npos && s.size() > end + 1 && s[end + 1] == ':') port = s.substr(end + 2);
    } else if (std::count(s.begin(), s.end(), ':') > 1) e.host = s; // IPv6 without brackets
    else {
        auto colon = s.find(':');
        e.host = s.substr(0, colon);
        if (colon != std::string::npos) port = s.substr(colon + 1);
    }
    bool good = !e.host.empty() && e.host.size() < 254 &&
                std::all_of(e.host.begin(), e.host.end(), [](char c) { return isalnum((unsigned char)c) || strchr("-._:", c) || (c & 0x80); });
    if (!port.empty()) {
        auto n = parseInteger(port);
        good = good && n && *n > 0 && *n < 65536;
        if (good) e.port = int(*n);
    }
    if (!good) throw std::runtime_error(trf("SdsServerEndpoint", "NotValidServerNameAddress.Message", trim(text)));
    return e;
}
std::string Endpoint::hostPort() const {
    return (host.find(':') == std::string::npos ? host : "[" + host + "]") + ":" + std::to_string(port);
}
std::string seg(const std::string &value) {
    std::string out;
    char b[4];
    for (unsigned char c : value)
        if (isalnum(c) || strchr("-._~", c)) out += char(c);
        else { snprintf(b, sizeof b, "%%%02X", c); out += b; }
    return out;
}
std::string query(const Options &values) {
    std::string out;
    for (auto &[k, v] : values)
        if (!v.empty()) out += (out.empty() ? "?" : "&") + k + "=" + seg(v);
    return out;
}

// ---------------------------------------------------------------- Transfers
namespace {
struct Transfer {
    CURL *curl = nullptr;
    std::string answer;
    FILE *in = nullptr, *out = nullptr;
    int64_t inSize = 0;
    Progress progress;
    CancelFlag cancel;
    bool diskError = false;
    EVP_MD_CTX *hash = nullptr;
    ~Transfer() {
        if (in) fclose(in);
        if (out) fclose(out);
        EVP_MD_CTX_free(hash);
    }
};
size_t onData(char *data, size_t, size_t n, void *arg) {
    auto t = static_cast<Transfer *>(arg);
    long status = 0;
    curl_easy_getinfo(t->curl, CURLINFO_RESPONSE_CODE, &status);
    if (t->out && status >= 200 && status < 300) {
        if (fwrite(data, 1, n, t->out) != n) { t->diskError = true; return 0; }
        if (t->hash) EVP_DigestUpdate(t->hash, data, n);
    } else if (t->answer.size() + n < (256u << 20)) t->answer.append(data, n);
    else return 0;
    return n;
}
size_t onRead(char *buffer, size_t, size_t n, void *arg) {
    auto t = static_cast<Transfer *>(arg);
    size_t got = fread(buffer, 1, n, t->in);
    if (!got && ferror(t->in)) { t->diskError = true; return 0x10000000; } // CURL_READFUNC_ABORT
    return got;
}
int onSeek(void *arg, curl_off_t offset, int origin) { return fseeko(static_cast<Transfer *>(arg)->in, off_t(offset), origin) ? 1 : 0; }
int onProgress(void *arg, curl_off_t dlTotal, curl_off_t dl, curl_off_t ulTotal, curl_off_t ul) {
    auto t = static_cast<Transfer *>(arg);
    if (t->cancel && *t->cancel) return 1;
    if (t->progress) {
        if (t->in && ulTotal > 0) *t->progress = int(ul * 100 / ulTotal);
        else if (t->out && dlTotal > 0) *t->progress = int(dl * 100 / dlTotal);
    }
    return 0;
}
void lockCookies(CURL *, curl_lock_data, curl_lock_access, void *m) { static_cast<std::mutex *>(m)->lock(); }
void unlockCookies(CURL *, curl_lock_data, void *m) { static_cast<std::mutex *>(m)->unlock(); }

std::string nameLine(X509_NAME *name) {
    BIO *b = BIO_new(BIO_s_mem());
    X509_NAME_print_ex(b, name, 0, XN_FLAG_ONELINE & ~ASN1_STRFLGS_ESC_MSB);
    char *p;
    long n = BIO_get_mem_data(b, &p);
    std::string out(p, size_t(n));
    BIO_free(b);
    return out;
}
std::string day(const ASN1_TIME *time) {
    tm t{};
    char buf[32] = "?";
    if (ASN1_TIME_to_tm(time, &t)) strftime(buf, sizeof buf, "%Y-%m-%d", &t);
    return buf;
}
std::string thumbprint(X509 *cert, const EVP_MD *kind) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    X509_digest(cert, kind, md, &n);
    std::string out;
    char b[4];
    for (unsigned i = 0; i < n; ++i) { snprintf(b, sizeof b, i ? ":%02X" : "%02X", md[i]); out += b; }
    return out;
}
void initCurl() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}
} // namespace

struct Client::Handle {
    CURL *curl = nullptr;
    std::string host;
    Strings trusted;
    std::optional<Certificate> rejected;
    ~Handle() { if (curl) curl_easy_cleanup(curl); }

    // The usual checks first. A certificate that fails them is accepted only when the user trusted exactly that one.
    static int verify(X509_STORE_CTX *ctx, void *arg) {
        auto h = static_cast<Handle *>(arg);
        X509 *cert = X509_STORE_CTX_get0_cert(ctx);
        bool good = X509_verify_cert(ctx) == 1;
        std::string problem;
        if (!good) problem = X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx));
        if (!cert) return 0;
        bool named = X509_check_ip_asc(cert, h->host.c_str(), 0) == 1 || X509_check_host(cert, h->host.c_str(), 0, 0, nullptr) == 1;
        if (!named) {
            if (!problem.empty()) problem += "; ";
            problem += X509_verify_cert_error_string(X509_V_ERR_HOSTNAME_MISMATCH);
        }
        if (good && named) return 1;
        auto sha = thumbprint(cert, EVP_sha256());
        if (std::find(h->trusted.begin(), h->trusted.end(), sha) != h->trusted.end()) {
            X509_STORE_CTX_set_error(ctx, X509_V_OK);
            return 1;
        }
        h->rejected = Certificate{sha, thumbprint(cert, EVP_sha1()), nameLine(X509_get_subject_name(cert)), nameLine(X509_get_issuer_name(cert)),
                                  day(X509_get0_notBefore(cert)), day(X509_get0_notAfter(cert)), problem};
        if (good) X509_STORE_CTX_set_error(ctx, X509_V_ERR_HOSTNAME_MISMATCH);
        return 0;
    }
    static CURLcode setContext(CURL *, void *ctx, void *arg) {
        SSL_CTX_set_cert_verify_callback(static_cast<SSL_CTX *>(ctx), verify, arg);
        return CURLE_OK;
    }
};

Client::Client(Endpoint e, bool n, Strings trusted) : endpoint(std::move(e)), negotiate(n), trusted_(std::move(trusted)) {
    initCurl();
    share_ = curl_share_init();
    curl_share_setopt(share_, CURLSHOPT_LOCKFUNC, lockCookies);
    curl_share_setopt(share_, CURLSHOPT_UNLOCKFUNC, unlockCookies);
    curl_share_setopt(share_, CURLSHOPT_USERDATA, &cookieLock_);
    curl_share_setopt(share_, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
}
Client::~Client() {
    idle_.clear();
    curl_share_cleanup(share_);
}
void Client::trust(const std::string &sha256) {
    std::lock_guard g(lock_);
    trusted_.push_back(sha256);
}
std::unique_ptr<Client::Handle> Client::take() {
    std::lock_guard g(lock_);
    std::unique_ptr<Handle> h;
    if (idle_.empty()) {
        h = std::make_unique<Handle>();
        h->curl = curl_easy_init();
        if (!h->curl) throw std::runtime_error("curl_easy_init");
    } else {
        h = std::move(idle_.back());
        idle_.pop_back();
    }
    h->host = endpoint.host;
    h->trusted = trusted_;
    h->rejected.reset();
    return h;
}

std::string Client::perform(const Request &r) {
    auto h = take();
    CURL *c = h->curl;
    Transfer t;
    t.curl = c;
    t.progress = r.progress;
    t.cancel = r.cancel;
    curl_easy_reset(c);
    curl_easy_setopt(c, CURLOPT_SHARE, share_);
    curl_easy_setopt(c, CURLOPT_COOKIEFILE, "");
    curl_easy_setopt(c, CURLOPT_URL, (endpoint.base() + r.path).c_str());
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, endpoint.https ? "https" : "http");
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 15000L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, r.timeoutMs);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &t);
    char problem[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, problem);
    if (negotiate) {
        curl_easy_setopt(c, CURLOPT_HTTPAUTH, long(CURLAUTH_NEGOTIATE));
        curl_easy_setopt(c, CURLOPT_USERPWD, ":"); // the current ticket
    }
    if (endpoint.https) {
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L); // Handle::verify checks the name
        // Without this callback the name would not be checked, so refuse to go on.
        if (curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, Handle::setContext) != CURLE_OK || curl_easy_setopt(c, CURLOPT_SSL_CTX_DATA, h.get()) != CURLE_OK)
            throw ApiError(0, "libcurl must use OpenSSL.");
    }
    struct Headers {
        curl_slist *list = nullptr;
        void add(const std::string &s) { list = curl_slist_append(list, s.c_str()); }
        ~Headers() { curl_slist_free_all(list); }
    } headers;
    headers.add("Accept: application/json, application/problem+json");
    headers.add("X-SDS-Request: 1");
    headers.add("Expect:");
    if (!r.uploadFile.empty()) {
        t.in = fopen(r.uploadFile.c_str(), "rbe");
        if (!t.in) throw std::runtime_error(r.uploadFile + ": " + strerror(errno));
        fseeko(t.in, 0, SEEK_END);
        t.inSize = ftello(t.in);
        rewind(t.in);
        headers.add("Content-Type: application/octet-stream");
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(t.inSize));
        curl_easy_setopt(c, CURLOPT_READFUNCTION, onRead);
        curl_easy_setopt(c, CURLOPT_READDATA, &t);
        curl_easy_setopt(c, CURLOPT_SEEKFUNCTION, onSeek);
        curl_easy_setopt(c, CURLOPT_SEEKDATA, &t);
    } else if (!r.type.empty() || r.method == "POST") {
        if (!r.type.empty()) headers.add("Content-Type: " + r.type);
        else headers.add("Content-Type:");
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(r.body.size()));
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, r.body.c_str());
    } else curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
    if (r.method != "GET" && r.method != "POST") curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, r.method.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers.list);

    std::string part = r.downloadFile + ".part";
    if (!r.downloadFile.empty()) {
        t.out = fopen(part.c_str(), "wbe");
        if (!t.out) throw std::runtime_error(part + ": " + strerror(errno));
    }
    CURLcode code = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (t.out) {
        bool ok = fclose(t.out) == 0;
        t.out = nullptr;
        ok = ok && code == CURLE_OK && status >= 200 && status < 300;
        if (!ok) unlink(part.c_str());
        else if (rename(part.c_str(), r.downloadFile.c_str())) {
            int e = errno;
            unlink(part.c_str());
            throw std::runtime_error(r.downloadFile + ": " + strerror(e));
        }
    }
    auto rejected = h->rejected;
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, nullptr); // it lives on this stack
    {
        std::lock_guard g(lock_);
        if (idle_.size() < 6) idle_.push_back(std::move(h));
    }
    if (code != CURLE_OK) {
        if (rejected) throw UntrustedCertificate(*rejected);
        if (r.cancel && *r.cancel) throw Cancelled();
        if (t.diskError) throw std::runtime_error((r.uploadFile.empty() ? r.downloadFile : r.uploadFile) + ": " + strerror(EIO));
        if (code == CURLE_OPERATION_TIMEDOUT) throw ApiError(0, trf("SdsRestClient", "ServerDidNotAnswerTime.Message", endpoint.host));
        throw ApiError(0, trf("SdsRestClient", "CouldNotConnect.Label", endpoint.hostPort(), *problem ? problem : curl_easy_strerror(code)));
    }
    if (status < 200 || status > 299) {
        Json details;
        try { details = Json::parse(t.answer); } catch (const std::exception &) {} // such as a proxy's HTML page
        std::string message = trim(details.str("detail"));
        if (message.empty()) message = trim(details.str("title"));
        if (message.empty()) {
            const char *key = status == 401 ? "ServerDidNotAcceptYour.Message" : status == 403 ? "YourAccountNotAllowedDo.Message"
                            : status == 404 ? "ServerDoesNotKnowAddress.Message" : status == 429 ? "TooManyAttemptsWaitFew.Message" : nullptr;
            message = key ? tr("SdsRestClient", key) : trf("SdsRestClient", "ServerAnswered.Message", status, "");
        }
        throw ApiError(int(status), message, details);
    }
    return std::move(t.answer);
}

Task<Json> Client::send(Request request) {
    auto self = shared_from_this();
    std::string text = co_await background([self, request] { return self->perform(request); });
    if (trim(text).empty()) co_return Json();
    co_return Json::parse(text);
}
namespace {
Client::Request jsonRequest(const char *method, std::string path, const Json &body) {
    Client::Request r;
    r.method = method;
    r.path = std::move(path);
    if (!body.isNull()) { r.body = body.dump(); r.type = "application/json; charset=utf-8"; }
    return r;
}
} // namespace
Task<Json> Client::get(std::string path) { co_return co_await send(jsonRequest("GET", path, {})); }
Task<Json> Client::post(std::string path, Json body) { co_return co_await send(jsonRequest("POST", path, body)); }
Task<Json> Client::put(std::string path, Json body) { co_return co_await send(jsonRequest("PUT", path, body)); }
Task<Json> Client::patch(std::string path, Json body) { co_return co_await send(jsonRequest("PATCH", path, body)); }
Task<> Client::remove(std::string path, bool optional) {
    try { co_await send(jsonRequest("DELETE", path, {})); }
    catch (const ApiError &e) { if (!optional || e.status != 404) throw; }
}
Task<std::optional<std::string>> Client::xml(std::string path) {
    auto self = shared_from_this();
    auto r = jsonRequest("GET", path, {});
    try { co_return std::optional<std::string>(co_await background([self, r] { return self->perform(r); })); }
    catch (const ApiError &e) { if (e.status != 404) throw; }
    co_return std::optional<std::string>();
}
Task<> Client::setXml(std::string path, std::string text) {
    text = trim(text);
    if (text.empty()) { co_await remove(path, true); co_return; }
    Request r;
    r.method = "PUT";
    r.path = path;
    r.body = text;
    r.type = "application/xml; charset=utf-8";
    auto self = shared_from_this();
    co_await background([self, r] { return self->perform(r); });
}
Task<Json> Client::upload(std::string file, Progress progress, CancelFlag cancel) {
    Request r;
    r.method = "POST";
    r.path = "api/uploads" + query({{"fileName", std::filesystem::path(file).filename().string()}});
    r.uploadFile = file;
    r.timeoutMs = 0;
    r.progress = progress;
    r.cancel = cancel;
    co_return co_await send(r);
}

void downloadPublic(const std::string &url, const std::string &destination, const std::string &sha256, const std::string &md5, Progress progress, CancelFlag cancel) {
    initCurl();
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> c(curl_easy_init(), curl_easy_cleanup);
    Transfer t;
    t.curl = c.get();
    t.progress = progress;
    t.cancel = cancel;
    t.out = fopen(destination.c_str(), "wbe");
    if (!t.out) throw std::runtime_error(destination + ": " + strerror(errno));
    const std::string &expected = sha256.empty() ? md5 : sha256;
    if (!expected.empty()) {
        t.hash = EVP_MD_CTX_new();
        EVP_DigestInit_ex(t.hash, sha256.empty() ? EVP_md5() : EVP_sha256(), nullptr);
    }
    char problem[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(c.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(c.get(), CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c.get(), CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(c.get(), CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(c.get(), CURLOPT_CONNECTTIMEOUT_MS, 30000L);
    curl_easy_setopt(c.get(), CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c.get(), CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(c.get(), CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c.get(), CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(c.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c.get(), CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(c.get(), CURLOPT_XFERINFODATA, &t);
    curl_easy_setopt(c.get(), CURLOPT_ERRORBUFFER, problem);
    CURLcode code = curl_easy_perform(c.get());
    long status = 0;
    curl_easy_getinfo(c.get(), CURLINFO_RESPONSE_CODE, &status);
    bool written = fclose(t.out) == 0 && !t.diskError;
    t.out = nullptr;
    std::string failure;
    if (cancel && *cancel) { unlink(destination.c_str()); throw Cancelled(); }
    if (!written) failure = destination + ": " + strerror(EIO);
    else if (code == CURLE_OPERATION_TIMEDOUT) failure = tr("DriverPackFiles", "NoAnswer.Message");
    else if (code != CURLE_OK) failure = trf("SdsRestClient", "CouldNotConnect.Label", url, *problem ? problem : curl_easy_strerror(code));
    else if (status != 200) failure = trf("SdsRestClient", "ServerAnswered.Message", status, "");
    else if (t.hash) {
        unsigned char md[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        EVP_DigestFinal_ex(t.hash, md, &n);
        std::string got;
        char b[3];
        for (unsigned i = 0; i < n; ++i) { snprintf(b, sizeof b, "%02x", md[i]); got += b; }
        if (!sameText(got, trim(expected))) failure = trf("DriverPackFiles", "WrongHash.Message", std::filesystem::path(destination).filename().string());
    }
    if (!failure.empty()) { unlink(destination.c_str()); throw std::runtime_error(failure); }
}

// ---------------------------------------------------------------- Kerberos and keyring
namespace {
std::string cacheFile() {
    static const std::string file = [] {
        const char *run = getenv("XDG_RUNTIME_DIR");
        std::string dir = (run && *run ? std::string(run) : xdgDir("XDG_CACHE_HOME", ".cache"));
        return dir + "/sdsman-motif-krb5cc-" + std::to_string(getpid());
    }();
    return file;
}
} // namespace
void kerberosSignIn(const std::string &user, const std::string &password) {
    if (findProgram("kinit").empty()) throw std::runtime_error(tr("Motif", "KinitMissing"));
    std::string principal = user;
    if (auto slash = user.find('\\'); slash != std::string::npos) principal = user.substr(slash + 1) + "@" + user.substr(0, slash);
    if (auto at = principal.find('@'); at != std::string::npos)
        for (size_t i = at; i < principal.size(); ++i) principal[i] = char(toupper((unsigned char)principal[i]));
    auto r = runProgram({"kinit", "-c", "FILE:" + cacheFile(), "--", principal}, password + "\n");
    if (r.status != 0) throw std::runtime_error(trf("Motif", "KinitFailed", principal, trim(r.output)));
}
void useKerberosCache(bool own) {
    static const std::optional<std::string> original = getenv("KRB5CCNAME") ? std::optional<std::string>(getenv("KRB5CCNAME")) : std::nullopt;
    if (own) setenv("KRB5CCNAME", ("FILE:" + cacheFile()).c_str(), 1);
    else if (original) setenv("KRB5CCNAME", original->c_str(), 1);
    else unsetenv("KRB5CCNAME");
}
void forgetKerberosTicket() { unlink(cacheFile().c_str()); }

bool keyringAvailable() { return !findProgram("secret-tool").empty(); }
std::string keyringLookup(const std::string &server, const std::string &user) {
    auto r = runProgram({"secret-tool", "lookup", "application", "sdsman-motif", "server", server, "user", user});
    if (r.status != 0) return {};
    if (!r.output.empty() && r.output.back() == '\n') r.output.pop_back();
    return r.output;
}
bool keyringStore(const std::string &server, const std::string &user, const std::string &password) {
    return runProgram({"secret-tool", "store", "--label=SDS Manager: " + user + " (" + server + ")", "application", "sdsman-motif", "server", server, "user", user}, password).status == 0;
}
void keyringForget(const std::string &server, const std::string &user) {
    runProgram({"secret-tool", "clear", "application", "sdsman-motif", "server", server, "user", user});
}
