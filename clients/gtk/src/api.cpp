// SPDX-License-Identifier: GPL-3.0-or-later
#include "api.hpp"
#include "gss.hpp"
#include "loc.hpp"
#include "prefs.hpp"
#include "util.hpp"

namespace sds {

// ---- Addresses ----

Endpoint Endpoint::make(const std::string &text, bool https, int port) {
    std::string host = trim(text);
    if (host.empty()) throw std::runtime_error(T("SdsServerEndpoint", "EnterAddressSDSServer.Message"));
    if (host.find("://") != std::string::npos) {
        if (GUri *u = g_uri_parse(host.c_str(), G_URI_FLAGS_NONE, nullptr)) {
            host = g_uri_get_host(u) ? g_uri_get_host(u) : "";
            g_uri_unref(u);
        }
    }
    if (host.starts_with("[") && host.ends_with("]")) host = host.substr(1, host.size() - 2);
    bool ok = !host.empty() && (g_hostname_is_ip_address(host.c_str()) || host.find_first_of(" /\\:?#@[]%<>\"'") == std::string::npos);
    if (!ok) throw std::runtime_error(T("SdsServerEndpoint", "NotValidServerNameAddress.Message", {trim(text)}));
    return {host, https, port > 0 && port < 65536 ? port : https ? HttpsPort : HttpPort};
}

std::string Endpoint::base() const {
    std::string h = host.find(':') == std::string::npos ? host : "[" + host + "]";
    return (https ? "https://" : "http://") + h + ":" + std::to_string(port) + "/";
}

std::string seg(const std::string &value) {
    char *s = g_uri_escape_string(value.c_str(), nullptr, FALSE);
    std::string r = s;
    g_free(s);
    return r;
}
std::string thumbprint(GTlsCertificate *c, GChecksumType type) {
    GByteArray *der = nullptr;
    g_object_get(c, "certificate", &der, nullptr);
    if (!der) return "";
    char *hex = g_compute_checksum_for_data(type, der->data, der->len);
    char *up = g_ascii_strup(hex, -1);
    std::string r = up;
    g_free(up);
    g_free(hex);
    g_byte_array_unref(der);
    return r;
}

std::string describe_error(const std::exception &e) {
    std::string text = e.what();
    if (auto *api = dynamic_cast<const ApiError *>(&e))
        for (auto &[field, messages] : api->problem["errors"].obj())
            for (auto &m : messages.strings()) text += "\n" + (field.empty() ? m : field + ": " + m);
    return text;
}

// ---- Requests ----

struct Client::Channel {
    Ref<SoupSession> session;
    // Negotiate: the server signs in each connection or, with Kerberos, each request. Then the
    // token goes along with the first try instead of after a refusal.
    bool every_request = false;
    // Negotiate runs one request at a time, so that a handshake stays on its connection.
    bool busy = false;
    std::vector<Deferred<bool>> queue;
    ~Channel() { if (session) soup_session_abort(session.get()); }
};

namespace {
// One cancellable for a request: the one of the caller, a time limit and the end of the client.
struct Limit {
    Cancel own = new_cancel(), outer;
    guint timer = 0;
    gulong linked = 0;
    bool late = false;
    Limit(Cancel c, guint seconds) : outer(std::move(c)) {
        if (seconds)
            timer = g_timeout_add_seconds(seconds, [](gpointer p) -> gboolean {
                auto *l = static_cast<Limit *>(p);
                l->timer = 0;
                l->late = true;
                g_cancellable_cancel(l->own.get());
                return G_SOURCE_REMOVE;
            }, this);
        if (outer) linked = g_cancellable_connect(outer.get(), G_CALLBACK(+[](GCancellable *, gpointer p) {
            g_cancellable_cancel(static_cast<GCancellable *>(p));
        }), own.get(), nullptr);
    }
    Limit(const Limit &) = delete;
    ~Limit() {
        if (timer) g_source_remove(timer);
        if (linked) g_cancellable_disconnect(outer.get(), linked);
    }
    bool cancelled() const { return outer && g_cancellable_is_cancelled(outer.get()); }
};

struct Refused { Ref<GTlsCertificate> certificate; GTlsCertificateFlags errors = GTlsCertificateFlags(0); };

// Trusts a certificate that the system does not only when the user accepted this very one.
gboolean accept_certificate(SoupMessage *m, GTlsCertificate *c, GTlsCertificateFlags errors, gpointer) {
    if (prefs().trusted.contains(thumbprint(c, G_CHECKSUM_SHA256))) return TRUE;
    auto *r = new Refused{Ref<GTlsCertificate>::keep(c), errors};
    g_object_set_data_full(G_OBJECT(m), "sds-refused", r, [](gpointer p) { delete static_cast<Refused *>(p); });
    return FALSE;
}

[[noreturn]] void fail(GError *e, SoupMessage *m, const Limit &limit, const Endpoint &to) {
    std::string text = take_error(e);
    if (limit.cancelled()) throw Cancelled();
    if (limit.late) throw ApiError(0, T("SdsRestClient", "ServerDidNotAnswerTime.Message", {to.host}));
    if (auto *r = m ? static_cast<Refused *>(g_object_get_data(G_OBJECT(m), "sds-refused")) : nullptr)
        throw UntrustedCertificate(r->certificate, r->errors, T("SdsUntrustedCertificateException", "ServersCertificateNotTrustedComputer.Message"));
    throw ApiError(0, T("SdsRestClient", "CouldNotConnect.Label", {to.base(), text}));
}

ApiError answer_error(int status, const std::string &reason, const std::string &text) {
    Json problem;
    try { if (!trim(text).empty()) problem = Json::parse(text); }
    catch (const std::exception &) {} // for example the HTML error page of a proxy
    std::string message = trim(problem["detail"].str());
    if (message.empty()) message = trim(problem["title"].str());
    if (message.empty())
        message = status == 401 ? T("SdsRestClient", "ServerDidNotAcceptYour.Message")
                : status == 403 ? T("SdsRestClient", "YourAccountNotAllowedDo.Message")
                : status == 404 ? T("SdsRestClient", "ServerDoesNotKnowAddress.Message")
                : status == 429 ? T("SdsRestClient", "TooManyAttemptsWaitFew.Message")
                                : T("SdsRestClient", "ServerAnswered.Message", {status, reason});
    return ApiError(status, message, problem);
}

Task<std::string> read_all(Ref<GInputStream> in, GCancellable *cancel, GError **error) {
    std::string text;
    while (in) {
        auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_input_stream_read_bytes_async(in.get(), 256 * 1024, G_PRIORITY_DEFAULT, cancel, cb, d); });
        GBytes *b = g_input_stream_read_bytes_finish(in.get(), res.get(), error);
        if (!b) break;
        gsize n = 0;
        auto *p = static_cast<const char *>(g_bytes_get_data(b, &n));
        text.append(p, n);
        g_bytes_unref(b);
        if (n == 0) break;
    }
    co_return text;
}

// The token of the Negotiate challenge, if the answer has one.
std::optional<std::string> challenge(SoupMessage *m) {
    std::optional<std::string> found;
    SoupMessageHeadersIter i;
    soup_message_headers_iter_init(&i, soup_message_get_response_headers(m));
    const char *name, *value;
    while (soup_message_headers_iter_next(&i, &name, &value))
        if (g_ascii_strcasecmp(name, "WWW-Authenticate") == 0)
            for (auto &part : split(value, ","))
                if (std::string p = trim(part); lower(p.substr(0, 9)) == "negotiate") found = trim(p.substr(9));
    return found;
}
Task<std::string> next_token(Handshake &shake, std::string token) {
    try {
        co_return co_await in_thread([&] { return shake.step(token); });
    } catch (const std::exception &x) {
        throw ApiError(401, x.what());
    }
}
} // namespace

Client::ChannelPtr Client::channel(int connections) const {
    ChannelPtr ch(new Channel);
    if (mode == AuthMode::Negotiate) connections = 1;
    // No time limit on the socket: uploads can make the server think for long. Requests have theirs.
    ch->session = Ref<SoupSession>::take(soup_session_new_with_options(
        "user-agent", "SdsManager-GTK/" SDS_VERSION, "timeout", 0, "idle-timeout", 90,
        "max-conns", connections, "max-conns-per-host", connections, nullptr));
    // The sign-in is done here, and never with Basic or Digest.
    soup_session_remove_feature_by_type(ch->session.get(), SOUP_TYPE_AUTH_MANAGER);
    if (mode == AuthMode::Password) soup_session_add_feature(ch->session.get(), SOUP_SESSION_FEATURE(jar_.get()));
    return ch;
}

Client::Client(Endpoint e, AuthMode m, std::optional<Credential> c)
    : endpoint(std::move(e)), mode(m), credential(std::move(c)), jar_(Ref<SoupCookieJar>::take(soup_cookie_jar_new())) {
    main_ = channel(6);
    watch_ = channel(1);
}
void Client::ChannelFree::operator()(Channel *c) const { delete c; }

Task<Client::Answer> Client::exchange(Channel &ch, std::string method, std::string path, Prepare prepare, GCancellable *cancel) {
    std::unique_ptr<Handshake> shake;
    std::string token;
    if (mode == AuthMode::Negotiate && ch.every_request) {
        shake = std::make_unique<Handshake>(endpoint.host, credential);
        token = co_await next_token(*shake, "");
    }
    for (int round = 0;; round++) {
        Answer a;
        a.message = Ref<SoupMessage>::take(soup_message_new(method.c_str(), (endpoint.base() + path).c_str()));
        if (!a.message) throw ApiError(0, T("SdsServerEndpoint", "NotValidServerNameAddress.Message", {endpoint.host}));
        SoupMessage *m = a.message.get();
        soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
        soup_message_set_force_http1(m, TRUE); // Negotiate signs in connections, which HTTP/2 shares
        auto *h = soup_message_get_request_headers(m);
        soup_message_headers_append(h, "Accept", "application/json, application/problem+json");
        soup_message_headers_append(h, "X-SDS-Request", "1");
        if (!token.empty()) soup_message_headers_append(h, "Authorization", ("Negotiate " + token).c_str());
        g_signal_connect(m, "accept-certificate", G_CALLBACK(accept_certificate), nullptr);
        if (prepare) prepare(m);
        auto session = ch.session;
        auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { soup_session_send_async(session.get(), m, G_PRIORITY_DEFAULT, cancel, cb, d); });
        GError *e = nullptr;
        a.stream = Ref<GInputStream>::take(soup_session_send_finish(session.get(), res.get(), &e));
        if (e) {
            // The caller knows why it was cancelled.
            g_object_set_data_full(G_OBJECT(m), "sds-error", e, [](gpointer p) { g_error_free(static_cast<GError *>(p)); });
            co_return a;
        }
        a.status = int(soup_message_get_status(m));
        a.reason = soup_message_get_reason_phrase(m) ? soup_message_get_reason_phrase(m) : "";
        if (a.status != 401 || mode != AuthMode::Negotiate || round > 4) {
            co_return a;
        }
        auto asked = challenge(m);
        if (!asked || (shake && asked->empty())) co_return a; // refused
        // The rest of the answer has to be read before the connection can be used again.
        co_await read_all(a.stream, cancel, nullptr);
        bool first = !shake;
        if (first) shake = std::make_unique<Handshake>(endpoint.host, credential);
        token = co_await next_token(*shake, *asked);
        if (token.empty()) co_return a;
        ch.every_request = first; // a second round shows that this is not Kerberos
    }
}

namespace {
struct Turn {
    bool *busy;
    std::vector<Deferred<bool>> *queue;
    ~Turn() {
        if (!busy) return;
        *busy = false;
        if (!queue->empty()) {
            auto next = queue->front();
            queue->erase(queue->begin());
            *busy = true;
            next.set(true);
        }
    }
};
void check_sent(SoupMessage *m, const Limit &limit, const Endpoint &to) {
    if (auto *e = static_cast<GError *>(g_object_steal_data(G_OBJECT(m), "sds-error"))) fail(e, m, limit, to);
}
} // namespace

Task<std::string> Client::talk(Channel &ch, std::string method, std::string path, Json body, Cancel cancel, guint timeout) {
    auto self = shared_from_this(); // the shell can sign out meanwhile
    Limit limit(cancel, timeout);
    Turn turn{nullptr, nullptr};
    if (mode == AuthMode::Negotiate) {
        if (ch.busy) {
            Deferred<bool> d;
            ch.queue.push_back(d);
            co_await d;
        }
        ch.busy = true;
        turn.busy = &ch.busy;
        turn.queue = &ch.queue;
    }
    std::string text = body.null() ? "" : body.is_string() ? body.str() : body.dump();
    const char *type = body.is_string() ? "application/xml; charset=utf-8" : "application/json; charset=utf-8";
    bool has_body = !body.null();
    Answer a = co_await exchange(ch, method, path, [&](SoupMessage *m) {
        if (!has_body) return;
        GBytes *b = g_bytes_new(text.data(), text.size());
        soup_message_set_request_body_from_bytes(m, type, b);
        g_bytes_unref(b);
    }, limit.own.get());
    check_sent(a.message.get(), limit, endpoint);
    GError *e = nullptr;
    std::string answer = co_await read_all(a.stream, limit.own.get(), &e);
    if (e) fail(e, a.message.get(), limit, endpoint);
    if (a.status < 200 || a.status > 299) throw answer_error(a.status, a.reason, answer);
    co_return answer;
}

Task<std::string> Client::send_text(std::string method, std::string path, Json body, Cancel cancel, guint timeout) {
    return talk(*main_, std::move(method), std::move(path), std::move(body), std::move(cancel), timeout);
}

static Json parse_answer(const std::string &text) {
    if (trim(text).empty()) return {};
    try { return Json::parse(text); }
    catch (const std::exception &) { throw ApiError(404, T("MainForm", "ServerDoesNotOfferSDS.Message")); }
}

Task<Json> Client::send(std::string method, std::string path, Json body, Cancel cancel, guint timeout) {
    co_return parse_answer(co_await talk(*main_, std::move(method), std::move(path), std::move(body), std::move(cancel), timeout));
}
Task<Json> Client::changes(std::string path, Cancel cancel, guint timeout) {
    co_return parse_answer(co_await talk(*watch_, "GET", std::move(path), {}, std::move(cancel), timeout));
}
Task<> Client::del(std::string path) { co_await send_text("DELETE", std::move(path)); }

Task<std::optional<std::string>> Client::optional_text(std::string path) {
    try {
        co_return co_await send_text("GET", std::move(path));
    } catch (const ApiError &e) {
        if (e.status != 404) throw;
    }
    co_return std::nullopt;
}
Task<> Client::set_optional_xml(std::string path, std::string xml) {
    if (!trim(xml).empty()) {
        co_await send_text("PUT", std::move(path), Json(trim(xml)));
        co_return;
    }
    try {
        co_await del(std::move(path));
    } catch (const ApiError &e) {
        if (e.status != 404) throw;
    }
}
Task<> Client::delete_upload(std::string id) {
    try {
        co_await del("api/uploads/" + seg(id));
    } catch (const ApiError &e) {
        if (e.status != 404) throw;
    }
}

namespace {
struct Counter {
    Progress progress;
    goffset done = 0, total = 0;
    int last = -1;
    void add(goffset n) {
        done += n;
        if (total <= 0 || !progress) return;
        int p = int(std::min<goffset>(100, done * 100 / total));
        if (p != last) progress(last = p);
    }
};
} // namespace

// Uploads and downloads have a channel of their own each: the pages go on working, and the
// connection is signed in before the file is sent.
Task<Json> Client::upload(std::string file, Progress progress, Cancel cancel) {
    auto self = shared_from_this();
    auto ch = channel(1);
    if (mode == AuthMode::Negotiate) co_await talk(*ch, "GET", "api/auth/me", {}, cancel, 30);
    Limit limit(cancel, 0);
    auto f = Ref<GFile>::take(g_file_new_for_path(file.c_str()));
    auto r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_file_query_info_async(f.get(), G_FILE_ATTRIBUTE_STANDARD_SIZE, G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, limit.own.get(), cb, d); });
    GError *e = nullptr;
    auto info = Ref<GFileInfo>::take(g_file_query_info_finish(f.get(), r.get(), &e));
    if (e) throw std::runtime_error(take_error(e));
    Counter count{std::move(progress), 0, g_file_info_get_size(info.get())};
    r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_file_read_async(f.get(), G_PRIORITY_DEFAULT, limit.own.get(), cb, d); });
    auto in = Ref<GInputStream>::take(G_INPUT_STREAM(g_file_read_finish(f.get(), r.get(), &e)));
    if (e) throw std::runtime_error(take_error(e));
    Ref<SoupMessage> sent;
    Answer a = co_await exchange(*ch, "POST", "api/uploads" + query("fileName", basename_of(file)), [&](SoupMessage *m) {
        // A second round, after a refusal, sends the file again.
        g_seekable_seek(G_SEEKABLE(in.get()), 0, G_SEEK_SET, nullptr, nullptr);
        count.done = 0;
        sent = Ref<SoupMessage>::keep(m);
        soup_message_set_request_body(m, "application/octet-stream", in.get(), count.total);
        g_signal_connect(m, "wrote-body-data", G_CALLBACK(+[](SoupMessage *, guint n, gpointer p) { static_cast<Counter *>(p)->add(n); }), &count);
    }, limit.own.get());
    if (sent) g_signal_handlers_disconnect_by_data(sent.get(), &count);
    check_sent(a.message.get(), limit, endpoint);
    std::string answer = co_await read_all(a.stream, limit.own.get(), &e);
    if (e) fail(e, a.message.get(), limit, endpoint);
    if (a.status < 200 || a.status > 299) throw answer_error(a.status, a.reason, answer);
    co_return parse_answer(answer);
}

Task<> Client::download(std::string path, std::string destination, Progress progress, Cancel cancel) {
    auto self = shared_from_this();
    auto ch = channel(1);
    Limit limit(cancel, 0);
    Answer a = co_await exchange(*ch, "GET", path, {}, limit.own.get());
    check_sent(a.message.get(), limit, endpoint);
    GError *e = nullptr;
    if (a.status < 200 || a.status > 299) {
        std::string text = co_await read_all(a.stream, limit.own.get(), &e);
        if (e) fail(e, a.message.get(), limit, endpoint);
        throw answer_error(a.status, a.reason, text);
    }
    Counter count{std::move(progress), 0, soup_message_headers_get_content_length(soup_message_get_response_headers(a.message.get()))};
    auto f = Ref<GFile>::take(g_file_new_for_path(destination.c_str()));
    // Written beside the file and renamed at the end: a download that stops leaves the old one.
    auto r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_file_replace_async(f.get(), nullptr, FALSE, G_FILE_CREATE_NONE, G_PRIORITY_DEFAULT, limit.own.get(), cb, d); });
    auto out = Ref<GOutputStream>::take(G_OUTPUT_STREAM(g_file_replace_finish(f.get(), r.get(), &e)));
    if (e) throw std::runtime_error(take_error(e));
    std::string problem;
    bool network = false;
    while (true) {
        r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_input_stream_read_bytes_async(a.stream.get(), 512 * 1024, G_PRIORITY_DEFAULT, limit.own.get(), cb, d); });
        GBytes *b = g_input_stream_read_bytes_finish(a.stream.get(), r.get(), &e);
        if (e) { network = true; break; }
        gsize n = 0;
        const void *data = g_bytes_get_data(b, &n);
        if (n) {
            r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_output_stream_write_all_async(out.get(), data, n, G_PRIORITY_DEFAULT, limit.own.get(), cb, d); });
            g_output_stream_write_all_finish(out.get(), r.get(), nullptr, &e);
        }
        g_bytes_unref(b);
        if (e || n == 0) break;
        count.add(goffset(n));
    }
    if (!e && count.total > 0 && count.done < count.total) {
        g_set_error(&e, G_IO_ERROR, G_IO_ERROR_PARTIAL_INPUT, "%s", T("DriverPackFiles", "Incomplete.Message").c_str());
        network = true;
    }
    // Closing with a cancelled cancellable leaves the destination as it was.
    if (e) g_cancellable_cancel(limit.own.get());
    r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { g_output_stream_close_async(out.get(), G_PRIORITY_DEFAULT, limit.own.get(), cb, d); });
    g_output_stream_close_finish(out.get(), r.get(), e ? nullptr : &e);
    if (e && network) fail(e, a.message.get(), limit, endpoint);
    if (e && limit.cancelled()) { g_error_free(e); throw Cancelled(); }
    if (e) throw std::runtime_error(take_error(e));
}

// ---- Sessions ----

Task<SessionPtr> sign_in(Endpoint e, AuthMode mode, std::optional<Credential> credential) {
    auto s = std::make_shared<Session>();
    if (mode == AuthMode::Password) {
        s->client = std::make_shared<Client>(e, mode);
        Json body;
        body.set("userName", trim(credential->user)).set("password", credential->password);
        co_await s->client->post("api/auth/login", body);
    } else {
        s->client = std::make_shared<Client>(e, mode, std::move(credential));
    }
    s->account = co_await s->client->get("api/auth/me");
    if (!s->account["signedIn"].b(true)) throw ApiError(401, T("AuthService", "ServerDidNotSignYou.Message"));
    if (!s->account["isReader"].b()) throw ApiError(403, T("AuthService", "NotAuthorizedManageSDSMust.Message", {s->name()}));
    co_return s;
}

Task<> sign_out(SessionPtr s) {
    if (!s || s->client->mode != AuthMode::Password) co_return;
    try {
        co_await s->client->send("POST", "api/auth/logout", {}, {}, 5);
    } catch (const std::exception &e) {
        // The session on the server also ends by itself.
        g_debug("sign-out: %s", e.what());
    }
}

} // namespace sds
