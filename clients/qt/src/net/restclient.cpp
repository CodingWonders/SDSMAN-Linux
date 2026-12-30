#include "restclient.h"

#include "core/localizer.h"

#include <QJsonDocument>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("SdsRestClient");
/// The server closes connections that have been quiet for two minutes.
constexpr qint64 MaxIdle = 60000;

ApiError makeError(const HttpResponse &response)
{
    const Json problem = QJsonDocument::fromJson(response.body).object();
    QString message = str(problem, "detail").trimmed();
    if (message.isEmpty())
        message = str(problem, "title").trimmed();
    if (message.isEmpty()) {
        switch (response.status) {
        case 401:
            message = loc("ServerDidNotAcceptYour.Message");
            break;
        case 403:
            message = loc("YourAccountNotAllowedDo.Message");
            break;
        case 404:
            message = loc("ServerDoesNotKnowAddress.Message");
            break;
        case 429:
            message = loc("TooManyAttemptsWaitFew.Message");
            break;
        default:
            message = loc.f("ServerAnswered.Message", response.status, QString::fromLatin1(response.reason));
        }
    }
    return ApiError(response.status, message, problem);
}

/// The token of a "WWW-Authenticate: Negotiate <token>" header.
QByteArray challengeOf(const HttpResponse &response)
{
    for (const auto &[name, value] : response.headers) {
        if (name == "www-authenticate" && value.toLower().startsWith("negotiate "))
            return QByteArray::fromBase64(value.sliced(10).trimmed());
    }
    return {};
}
}

RestClient::RestClient(const Endpoint &endpoint, AuthMode mode, std::shared_ptr<CertificateTrust> trust, QObject *parent)
    : QObject(parent)
    , m_endpoint(endpoint)
    , m_mode(mode)
    , m_trust(std::move(trust))
{
}

RestClient::~RestClient() = default;

Task<> RestClient::useAccount(QString userName, QString password)
{
    // "user@realm" can be tried with Kerberos. When that finds the account but not its password,
    // trying again with NTLM would only count as a second wrong attempt, so its error is final; when
    // there is no such realm, the server has to check the account itself.
    if (userName.contains(u'@') && Kerberos::isAvailable()) {
        const QString realm = userName.section(u'@', -1).toUpper();
        const QString principal = userName.section(u'@', 0, -2) + u'@' + realm;
        try {
            m_kerberos = co_await runInThread([principal, password] { return Kerberos::signIn(principal, password); });
            co_await runInThread([host = m_endpoint.host, credential = m_kerberos] { return Kerberos::createToken(host, credential); });
            co_return;
        } catch (const KerberosRefusedError &) {
            throw;
        } catch (const AppError &e) {
            qInfo("Kerberos cannot sign in: %s", e.what());
            m_kerberos.reset();
        }
    }
    m_ntlm = std::make_unique<NtlmClient>(userName, password);
}

HttpConnection *RestClient::takeConnection()
{
    while (!m_idle.isEmpty()) {
        HttpConnection *connection = m_idle.takeLast();
        if (connection->isReusable() && connection->idleMilliseconds() < MaxIdle)
            return connection;
        connection->deleteLater();
    }
    auto *connection = new HttpConnection(m_endpoint, m_trust);
    connection->setParent(this);
    return connection;
}

void RestClient::giveBack(HttpConnection *connection)
{
    if (connection->isReusable())
        m_idle.append(connection);
    else
        connection->deleteLater();
}

void RestClient::storeCookies(const HttpResponse &response)
{
    if (m_mode != AuthMode::Password)
        return;
    for (const auto &[name, value] : response.headers) {
        if (name != "set-cookie")
            continue;
        const QList<QByteArray> parts = value.split(';');
        const qsizetype equals = parts.first().indexOf('=');
        if (equals <= 0)
            continue;
        const QByteArray cookie = parts.first().first(equals).trimmed();
        const QByteArray content = parts.first().sliced(equals + 1).trimmed();
        // The server ends the session by sending the cookie without a value.
        if (content.isEmpty())
            m_cookies.remove(cookie);
        else
            m_cookies.insert(cookie, content);
    }
}

QByteArray RestClient::cookieHeader() const
{
    QByteArrayList parts;
    for (auto it = m_cookies.begin(); it != m_cookies.end(); ++it)
        parts << it.key() + '=' + it.value();
    return parts.join("; ");
}

Task<HttpResponse> RestClient::exchange(HttpRequest request)
{
    const auto baseHeaders = request.headers;
    for (int attempt = 0;; ++attempt) {
        request.token.throwIfCancelled();
        request.headers = baseHeaders;
        if (request.upload)
            request.upload->seek(0);

        if (m_mode == AuthMode::Password) {
            if (!m_cookies.isEmpty())
                request.headers.append({"Cookie", cookieHeader()});
        } else if (!m_ntlm) {
            const QByteArray token = co_await runInThread([host = m_endpoint.host, credential = m_kerberos] { return Kerberos::createToken(host, credential); });
            request.headers.append({"Authorization", "Negotiate " + token.toBase64()});
        }

        HttpConnection *connection = takeConnection();
        struct Guard {
            QPointer<HttpConnection> connection;
            ~Guard()
            {
                if (connection) {
                    connection->cancel();
                    connection->deleteLater();
                }
            }
        } guard{connection};
        Completion<HttpResponse> current;
        const auto registration = request.token.onCancel([&current] { current.fail(std::make_exception_ptr(Cancelled())); });

        bool retry = false;
        HttpResponse response;
        try {
            if (m_ntlm && !connection->isAuthenticated) {
                HttpRequest hello;
                hello.method = request.method;
                hello.path = request.path;
                hello.headers = baseHeaders;
                hello.headers.append({"Authorization", "Negotiate " + m_ntlm->negotiate().toBase64()});
                current = connection->send(hello);
                response = co_await current;
                const QByteArray answer = m_ntlm->authenticate(challengeOf(response));
                if (response.status != 401 || answer.isEmpty() || !connection->isReusable())
                    throw response.isSuccess() ? ApiError(401, loc("ServerDidNotAcceptYour.Message")) : makeError(response);
                request.headers.append({"Authorization", "Negotiate " + answer.toBase64()});
            }
            request.token.throwIfCancelled();
            current = connection->send(request);
            response = co_await current;
            // The body of an answer is all JSON; 401 means that the server has not signed the connection in.
            connection->isAuthenticated = m_ntlm && response.status != 401;
        } catch (const ApiError &e) {
            if (!e.isConnectionFailure() || !connection->wasStale() || attempt >= 2)
                throw;
            retry = true;
        }
        if (retry)
            continue;

        guard.connection = nullptr;
        if (response.status == 401)
            connection->deleteLater();
        else
            giveBack(connection);
        storeCookies(response);
        co_return response;
    }
}

Task<HttpResponse> RestClient::send(HttpRequest request)
{
    HttpResponse response = co_await exchange(std::move(request));
    if (!response.isSuccess())
        throw makeError(response);
    co_return response;
}

Task<QJsonValue> RestClient::request(QByteArray method, QString path, QJsonValue body, int timeout, CancelToken token)
{
    HttpRequest request;
    request.method = std::move(method);
    request.path = std::move(path);
    request.timeout = timeout;
    request.token = std::move(token);
    if (body.isObject() || body.isArray()) {
        request.body = (body.isObject() ? QJsonDocument(body.toObject()) : QJsonDocument(body.toArray())).toJson(QJsonDocument::Compact);
        request.contentType = "application/json; charset=utf-8";
    } else if (body.isString()) {
        request.body = body.toString().toUtf8();
        request.contentType = "application/xml; charset=utf-8";
    }
    const HttpResponse response = co_await send(std::move(request));
    const QByteArray text = response.body.trimmed();
    if (text.isEmpty())
        co_return QJsonValue(QJsonValue::Null);
    if (response.header("content-type").contains("json")) {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(text, &error);
        if (error.error == QJsonParseError::NoError)
            co_return document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object());
        // Something else answers at this address.
        throw ApiError(response.status, loc("ServerDoesNotKnowAddress.Message"));
    }
    co_return QJsonValue(QString::fromUtf8(response.body));
}

Task<QJsonValue> RestClient::get(QString path)
{
    return request("GET", std::move(path), QJsonValue::Undefined, DefaultTimeout, {});
}

Task<QJsonValue> RestClient::post(QString path, QJsonValue body)
{
    return request("POST", std::move(path), std::move(body), DefaultTimeout, {});
}

Task<QJsonValue> RestClient::put(QString path, QJsonValue body)
{
    return request("PUT", std::move(path), std::move(body), DefaultTimeout, {});
}

Task<QJsonValue> RestClient::patch(QString path, QJsonValue body)
{
    return request("PATCH", std::move(path), std::move(body), DefaultTimeout, {});
}

Task<QJsonValue> RestClient::remove(QString path)
{
    return request("DELETE", std::move(path), QJsonValue::Undefined, DefaultTimeout, {});
}
