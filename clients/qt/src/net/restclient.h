// JSON requests to the SDS server, with the sign-in of the session.
#pragma once

#include "httpclient.h"
#include "kerberos.h"
#include "ntlm.h"

#include <QUrlQuery>

enum class AuthMode {
    Password, ///< session cookie from api/auth/login
    Ticket, ///< Kerberos ticket of the desktop session
    Account, ///< another account, by Kerberos or NTLM
};

class RestClient : public QObject
{
    Q_OBJECT
public:
    static constexpr int DefaultTimeout = 30000;

    RestClient(const Endpoint &endpoint, AuthMode mode, std::shared_ptr<CertificateTrust> trust, QObject *parent = nullptr);
    ~RestClient() override;

    const Endpoint &endpoint() const { return m_endpoint; }
    AuthMode mode() const { return m_mode; }

    /// Prepares the account of AuthMode::Account. Throws AppError.
    Task<> useAccount(QString userName, QString password);

    Task<QJsonValue> get(QString path);
    Task<QJsonValue> post(QString path, QJsonValue body = QJsonValue::Undefined);
    Task<QJsonValue> put(QString path, QJsonValue body);
    Task<QJsonValue> patch(QString path, QJsonValue body);
    Task<QJsonValue> remove(QString path);
    Task<QJsonValue> request(QByteArray method, QString path, QJsonValue body, int timeout, CancelToken token);

    /// Any request; answers with an error status are thrown as ApiError.
    Task<HttpResponse> send(HttpRequest request);

private:
    Task<HttpResponse> exchange(HttpRequest request);
    HttpConnection *takeConnection();
    void giveBack(HttpConnection *connection);
    void storeCookies(const HttpResponse &response);
    QByteArray cookieHeader() const;

    Endpoint m_endpoint;
    AuthMode m_mode;
    std::shared_ptr<CertificateTrust> m_trust;
    std::shared_ptr<KerberosCredential> m_kerberos;
    std::unique_ptr<NtlmClient> m_ntlm;
    QHash<QByteArray, QByteArray> m_cookies;
    QList<HttpConnection *> m_idle;
};
