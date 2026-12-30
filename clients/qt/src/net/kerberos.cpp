#include "kerberos.h"

#include "core/localizer.h"

#ifdef HAVE_GSSAPI
#include <gssapi/gssapi.h>
#include <gssapi/gssapi_ext.h>
#include <gssapi/gssapi_krb5.h>
#include <krb5.h>

#include <QStringList>

struct KerberosCredential {
    gss_cred_id_t handle = GSS_C_NO_CREDENTIAL;
    KerberosCredential() = default;
    KerberosCredential(const KerberosCredential &) = delete;
    KerberosCredential &operator=(const KerberosCredential &) = delete;
    ~KerberosCredential()
    {
        OM_uint32 minor;
        gss_release_cred(&minor, &handle);
    }
};

namespace
{
constexpr Loc loc("LinuxSignIn");

// 1.3.6.1.5.5.2
gss_OID_desc spnego{6, const_cast<char *>("\x2b\x06\x01\x05\x05\x02")};
gss_OID_set_desc spnegoSet{1, &spnego};

void collect(QStringList &messages, OM_uint32 code, int type)
{
    OM_uint32 more = 0;
    do {
        OM_uint32 minor;
        gss_buffer_desc text = GSS_C_EMPTY_BUFFER;
        if (GSS_ERROR(gss_display_status(&minor, code, type, GSS_C_NO_OID, &more, &text)))
            return;
        const QString message = QString::fromLocal8Bit(static_cast<const char *>(text.value), qsizetype(text.length));
        if (!message.isEmpty() && !messages.contains(message))
            messages << message;
        gss_release_buffer(&minor, &text);
    } while (more != 0);
}

QString describe(OM_uint32 major, OM_uint32 minor)
{
    // The mechanism says it best ("No Kerberos credentials available"); the generic text is the fallback.
    QStringList messages;
    if (minor != 0)
        collect(messages, minor, GSS_C_MECH_CODE);
    if (messages.isEmpty())
        collect(messages, major, GSS_C_GSS_CODE);
    return messages.join(QStringLiteral(" "));
}

struct Name {
    gss_name_t handle = GSS_C_NO_NAME;
    Name() = default;
    Name(const Name &) = delete;
    Name &operator=(const Name &) = delete;
    ~Name()
    {
        OM_uint32 minor;
        gss_release_name(&minor, &handle);
    }
    void import(const QByteArray &text, gss_OID type)
    {
        OM_uint32 minor;
        gss_buffer_desc buffer{size_t(text.size()), const_cast<char *>(text.constData())};
        const OM_uint32 major = gss_import_name(&minor, &buffer, type, &handle);
        if (GSS_ERROR(major))
            throw AppError(describe(major, minor));
    }
};
}

bool Kerberos::isAvailable()
{
    return true;
}

QByteArray Kerberos::createToken(const QString &host, const std::shared_ptr<KerberosCredential> &credential)
{
    Name service;
    service.import("HTTP@" + host.toUtf8(), GSS_C_NT_HOSTBASED_SERVICE);

    OM_uint32 minor;
    gss_ctx_id_t context = GSS_C_NO_CONTEXT;
    gss_buffer_desc token = GSS_C_EMPTY_BUFFER;
    const OM_uint32 major = gss_init_sec_context(&minor, credential ? credential->handle : GSS_C_NO_CREDENTIAL, &context, service.handle, &spnego, 0,
                                                 GSS_C_INDEFINITE, GSS_C_NO_CHANNEL_BINDINGS, GSS_C_NO_BUFFER, nullptr, &token, nullptr, nullptr);
    const QByteArray result(static_cast<const char *>(token.value), qsizetype(token.length));
    const QString problem = GSS_ERROR(major) ? describe(major, minor) : QString();
    gss_release_buffer(&minor, &token);
    gss_delete_sec_context(&minor, &context, GSS_C_NO_BUFFER);
    if (GSS_ERROR(major))
        throw AppError(credential ? problem : loc.f("NoTicket.Message", host, problem));
    return result;
}

std::shared_ptr<KerberosCredential> Kerberos::signIn(const QString &principal, const QString &password)
{
    Name user;
    user.import(principal.toUtf8(), GSS_C_NT_USER_NAME);

    QByteArray secret = password.toUtf8();
    gss_buffer_desc buffer{size_t(secret.size()), secret.data()};
    auto credential = std::make_shared<KerberosCredential>();
    OM_uint32 minor;
    const OM_uint32 major = gss_acquire_cred_with_password(&minor, user.handle, &buffer, GSS_C_INDEFINITE, &spnegoSet, GSS_C_INITIATE, &credential->handle,
                                                           nullptr, nullptr);
    secret.fill('\0');
    if (GSS_ERROR(major)) {
        const QString problem = describe(major, minor);
        switch (krb5_error_code(minor)) {
        case KRB5KDC_ERR_PREAUTH_FAILED:
        case KRB5KRB_AP_ERR_BAD_INTEGRITY:
        case KRB5KDC_ERR_KEY_EXP:
        case KRB5KDC_ERR_CLIENT_REVOKED:
        case KRB5KDC_ERR_NAME_EXP:
        case KRB5KDC_ERR_POLICY:
            throw KerberosRefusedError(problem);
        default:
            throw AppError(problem);
        }
    }
    return credential;
}

QString Kerberos::currentPrincipal()
{
    OM_uint32 minor;
    Name name;
    OM_uint32 lifetime = 0;
    if (GSS_ERROR(gss_inquire_cred(&minor, GSS_C_NO_CREDENTIAL, &name.handle, &lifetime, nullptr, nullptr)) || !name.handle || lifetime == 0)
        return {};
    gss_buffer_desc text = GSS_C_EMPTY_BUFFER;
    if (GSS_ERROR(gss_display_name(&minor, name.handle, &text, nullptr)))
        return {};
    const QString result = QString::fromUtf8(static_cast<const char *>(text.value), qsizetype(text.length));
    gss_release_buffer(&minor, &text);
    return result;
}

#else

struct KerberosCredential {
};

bool Kerberos::isAvailable()
{
    return false;
}

QByteArray Kerberos::createToken(const QString &, const std::shared_ptr<KerberosCredential> &)
{
    throw AppError(Loc("LinuxSignIn")("NotBuilt.Message"));
}

std::shared_ptr<KerberosCredential> Kerberos::signIn(const QString &, const QString &)
{
    throw AppError(Loc("LinuxSignIn")("NotBuilt.Message"));
}

QString Kerberos::currentPrincipal()
{
    return {};
}
#endif
