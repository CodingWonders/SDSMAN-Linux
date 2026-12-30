// Kerberos tokens for "Authorization: Negotiate". These calls may ask a domain controller, so they
// must run on a worker thread.
#pragma once

#include "core/error.h"

#include <QByteArray>
#include <QString>

#include <memory>

/// The realm knows the account but does not let it in, for example because the password is wrong.
class KerberosRefusedError : public AppError
{
public:
    using AppError::AppError;
};

/// Credentials got with a password; null stands for the ticket cache of the user.
struct KerberosCredential;

namespace Kerberos
{
/// Whether the program was built with GSSAPI.
bool isAvailable();
/// SPNEGO token for HTTP/<host>. Throws AppError.
QByteArray createToken(const QString &host, const std::shared_ptr<KerberosCredential> &credential);
/// Signs in as "user@REALM". Throws AppError.
std::shared_ptr<KerberosCredential> signIn(const QString &principal, const QString &password);
/// Account of the current ticket, or an empty text without one.
QString currentPrincipal();
}
