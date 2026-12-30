#include "preferences.h"

#include "json.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
QString filePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/sdsman-qt/preferences.json"_L1;
}
}

void Preferences::load()
{
    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    const Json o = QJsonDocument::fromJson(file.readAll()).object();
    serverAddress = str(o, "serverAddress");
    useHttps = field(o, "useHttps").toBool(true);
    signInMode = field(o, "signInMode").toString(signInMode);
    userName = str(o, "userName");
    otherUserName = str(o, "otherUserName");
    rememberPassword = flag(o, "rememberPassword");
    colorMode = field(o, "colorMode").toString(colorMode);
    language = str(o, "language");
    idleLockMinutes = std::max(0, field(o, "idleLockMinutes").toInt(idleLockMinutes));
    trustedCertificates = strs(o, "trustedCertificates");
    windowGeometry = QByteArray::fromBase64(str(o, "windowGeometry").toLatin1());
    windowState = QByteArray::fromBase64(str(o, "windowState").toLatin1());
    splitterState = QByteArray::fromBase64(str(o, "splitterState").toLatin1());
}

void Preferences::save() const
{
    const Json o{
        {u"serverAddress"_s, serverAddress},
        {u"useHttps"_s, useHttps},
        {u"signInMode"_s, signInMode},
        {u"userName"_s, userName},
        {u"otherUserName"_s, otherUserName},
        {u"rememberPassword"_s, rememberPassword},
        {u"colorMode"_s, colorMode},
        {u"language"_s, language},
        {u"idleLockMinutes"_s, idleLockMinutes},
        {u"trustedCertificates"_s, QJsonArray::fromStringList(trustedCertificates)},
        {u"windowGeometry"_s, QString::fromLatin1(windowGeometry.toBase64())},
        {u"windowState"_s, QString::fromLatin1(windowState.toBase64())},
        {u"splitterState"_s, QString::fromLatin1(splitterState.toBase64())},
    };
    const QString path = filePath();
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(o).toJson()) < 0 || !file.commit())
        qWarning("Could not write %s: %s", qUtf8Printable(path), qUtf8Printable(file.errorString()));
}
