#include "endpoint.h"

#include "core/error.h"
#include "core/localizer.h"

#include <QHostAddress>
#include <QUrl>

using namespace Qt::StringLiterals;

Endpoint Endpoint::parse(const QString &text, bool https)
{
    static constexpr Loc loc("SdsServerEndpoint");
    const QString typed = text.trimmed();
    if (typed.isEmpty())
        throw AppError(loc("EnterAddressSDSServer.Message"));

    Endpoint endpoint;
    endpoint.https = https;
    endpoint.port = https ? DefaultHttpsPort : DefaultHttpPort;

    QHostAddress address;
    if (address.setAddress(typed)) {
        endpoint.host = typed;
        return endpoint;
    }
    const QUrl url(typed.contains("://"_L1) ? typed : "sds://"_L1 + typed, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || typed.contains(u' '))
        throw AppError(loc.f("NotValidServerNameAddress.Message", typed));
    endpoint.host = url.host(QUrl::FullyEncoded);
    if (url.port() > 0)
        endpoint.port = quint16(url.port());
    return endpoint;
}

QString Endpoint::urlHost() const
{
    return host.contains(u':') ? u'[' + host + u']' : host;
}

QString Endpoint::url(const QString &path) const
{
    return u"%1://%2:%3/%4"_s.arg(https ? "https"_L1 : "http"_L1, urlHost(), QString::number(port), path);
}
