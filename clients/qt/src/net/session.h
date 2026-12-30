#pragma once

#include "api.h"

/// Someone signed in to a server.
class Session : public QObject
{
    Q_OBJECT
public:
    Session(std::unique_ptr<RestClient> client, const Json &account)
        : m_client(std::move(client))
        , m_api(m_client.get())
        , m_account(account)
    {
    }

    Api &api() { return m_api; }
    RestClient &client() { return *m_client; }
    const Endpoint &endpoint() const { return m_client->endpoint(); }
    AuthMode mode() const { return m_client->mode(); }
    QString accountName() const { return str(m_account, "name"); }
    QString role() const { return has(m_account, "role") ? str(m_account, "role") : isAdmin() ? QStringLiteral("Admin") : QStringLiteral("Reader"); }
    bool isAdmin() const { return flag(m_account, "isAdmin"); }

    /// The account may have another role by now.
    void setAccount(const Json &account) { m_account = account; }

    /// Signs in; the user name and the password are not used with AuthMode::Ticket.
    /// Throws UntrustedCertificateError when the user has to look at the certificate first.
    static Task<std::shared_ptr<Session>> signIn(Endpoint endpoint, AuthMode mode, QString userName, QString password, std::shared_ptr<CertificateTrust> trust);
    /// Ends the session on the server. Never throws.
    Task<> signOut();

private:
    std::unique_ptr<RestClient> m_client;
    Api m_api;
    Json m_account;
};
