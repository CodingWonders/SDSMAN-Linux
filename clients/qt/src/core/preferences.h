// What the program remembers between runs. Never a password: see secretstore.h.
#pragma once

#include <QString>
#include <QStringList>

struct Preferences {
    QString serverAddress;
    bool useHttps = true;
    QString signInMode = QStringLiteral("Password"); ///< Password, Ticket or Account
    QString userName;
    QString otherUserName;
    bool rememberPassword = false;
    QString colorMode = QStringLiteral("System"); ///< System, Light or Dark
    QString language; ///< empty for the language of the desktop
    int idleLockMinutes = 10; ///< 0 to never lock; only in the file, not in the menus
    QStringList trustedCertificates;
    QByteArray windowGeometry;
    QByteArray windowState;
    QByteArray splitterState;

    void load();
    void save() const;
};
