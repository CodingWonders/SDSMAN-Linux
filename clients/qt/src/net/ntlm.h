// NTLMv2 client messages ([MS-NLMP]) for signing in as another account when there is no Kerberos.
#pragma once

#include <QByteArray>
#include <QString>

class NtlmClient
{
public:
    /// The user name is DOMAIN\user, user@domain or a bare name of an account of the server.
    NtlmClient(const QString &userName, const QString &password);

    QByteArray negotiate();
    /// The answer to the challenge of the server; empty when the challenge makes no sense.
    QByteArray authenticate(const QByteArray &challenge) const;

    /// NTOWFv2: the key made from the account and its password.
    static QByteArray responseKey(const QString &user, const QString &domain, const QString &password);

private:
    QString m_user;
    QString m_domain;
    QByteArray m_key;
    QByteArray m_negotiate;
};
