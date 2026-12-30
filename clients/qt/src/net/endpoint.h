#pragma once

#include <QString>

/// Address of an SDS server.
struct Endpoint {
    static constexpr quint16 DefaultHttpPort = 8350;
    static constexpr quint16 DefaultHttpsPort = 8352;
    static constexpr quint16 ConsolePort = 8351;

    QString host;
    bool https = true;
    quint16 port = DefaultHttpsPort;

    /// Reads what the user typed: a name, an address, "name:port" or a whole URL. Throws AppError.
    static Endpoint parse(const QString &text, bool https);

    /// Host with the brackets an IPv6 address needs in a URL.
    QString urlHost() const;
    QString url(const QString &path = {}) const;
};
