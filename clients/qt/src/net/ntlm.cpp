#include "ntlm.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QtEndian>

namespace
{
constexpr quint32 Unicode = 0x00000001;
constexpr quint32 RequestTarget = 0x00000004;
constexpr quint32 Ntlm = 0x00000200;
constexpr quint32 AlwaysSign = 0x00008000;
constexpr quint32 ExtendedSessionSecurity = 0x00080000;
constexpr quint32 TargetInfo = 0x00800000;
constexpr quint32 Key128 = 0x20000000;
constexpr quint32 Key56 = 0x80000000;
constexpr quint32 Wanted = Unicode | RequestTarget | Ntlm | AlwaysSign | ExtendedSessionSecurity | TargetInfo | Key128 | Key56;

constexpr quint16 AvEnd = 0;
constexpr quint16 AvFlags = 6;
constexpr quint16 AvTimestamp = 7;
constexpr quint32 AvFlagHasMic = 2;

const QByteArray Signature("NTLMSSP\0", 8);

template<class T>
void put(QByteArray &out, T value)
{
    const T little = qToLittleEndian(value);
    out.append(reinterpret_cast<const char *>(&little), sizeof little);
}

template<class T>
T get(const QByteArray &in, qsizetype at)
{
    if (at + qsizetype(sizeof(T)) > in.size())
        return 0;
    T value = 0;
    for (qsizetype i = 0; i < qsizetype(sizeof(T)); ++i)
        value = T(value | T(T(uchar(in.at(at + i))) << (8 * i)));
    return value;
}

QByteArray utf16(const QString &text)
{
    QByteArray out;
    for (const QChar c : text)
        put<quint16>(out, c.unicode());
    return out;
}

QByteArray hmacMd5(const QByteArray &key, const QByteArray &message)
{
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Md5);
}

quint64 fileTimeNow()
{
    constexpr qint64 secondsFrom1601To1970 = 11644473600;
    return quint64(QDateTime::currentMSecsSinceEpoch() + secondsFrom1601To1970 * 1000) * 10000;
}
}

NtlmClient::NtlmClient(const QString &userName, const QString &password)
    : m_user(userName.trimmed())
{
    if (const qsizetype slash = m_user.indexOf(u'\\'); slash >= 0) {
        m_domain = m_user.first(slash);
        m_user = m_user.sliced(slash + 1);
        // ".\user" is a local account of the server.
        if (m_domain == QLatin1String("."))
            m_domain.clear();
    }
    m_key = responseKey(m_user, m_domain, password);
}

QByteArray NtlmClient::responseKey(const QString &user, const QString &domain, const QString &password)
{
    const QByteArray hash = QCryptographicHash::hash(utf16(password), QCryptographicHash::Md4);
    return hmacMd5(hash, utf16(user.toUpper() + domain));
}

QByteArray NtlmClient::negotiate()
{
    m_negotiate = Signature;
    put<quint32>(m_negotiate, 1);
    put<quint32>(m_negotiate, Wanted);
    m_negotiate.append(16, '\0'); // no domain, no workstation
    return m_negotiate;
}

QByteArray NtlmClient::authenticate(const QByteArray &challenge) const
{
    if (challenge.size() < 48 || !challenge.startsWith(Signature) || get<quint32>(challenge, 8) != 2)
        return {};
    const quint32 flags = get<quint32>(challenge, 20) & Wanted;
    const QByteArray serverChallenge = challenge.sliced(24, 8);
    const QByteArray info = challenge.mid(get<quint32>(challenge, 44), get<quint16>(challenge, 40));

    // Copy what the server says about itself, saying that a message integrity code follows.
    QByteArray targetInfo;
    quint64 timestamp = 0;
    quint32 avFlags = 0;
    for (qsizetype at = 0; at + 4 <= info.size();) {
        const quint16 id = get<quint16>(info, at);
        const quint16 length = get<quint16>(info, at + 2);
        if (id == AvEnd || at + 4 + length > info.size())
            break;
        if (id == AvTimestamp)
            timestamp = get<quint64>(info, at + 4);
        if (id == AvFlags)
            avFlags = get<quint32>(info, at + 4);
        else
            targetInfo += info.sliced(at, 4 + length);
        at += 4 + length;
    }
    const bool withMic = timestamp != 0;
    if (withMic)
        avFlags |= AvFlagHasMic;
    if (avFlags != 0) {
        put<quint16>(targetInfo, AvFlags);
        put<quint16>(targetInfo, 4);
        put<quint32>(targetInfo, avFlags);
    }
    put<quint32>(targetInfo, AvEnd);

    QByteArray clientChallenge;
    put<quint64>(clientChallenge, QRandomGenerator::system()->generate64());

    QByteArray blob;
    put<quint32>(blob, 0x00000101);
    put<quint32>(blob, 0);
    put<quint64>(blob, withMic ? timestamp : fileTimeNow());
    blob += clientChallenge;
    put<quint32>(blob, 0);
    blob += targetInfo;
    put<quint32>(blob, 0);

    const QByteArray proof = hmacMd5(m_key, serverChallenge + blob);
    const QByteArray sessionKey = hmacMd5(m_key, proof);
    const QByteArray ntResponse = proof + blob;
    const QByteArray lmResponse = withMic ? QByteArray(24, '\0') : hmacMd5(m_key, serverChallenge + clientChallenge) + clientChallenge;

    constexpr qsizetype micAt = 72;
    constexpr qsizetype headerSize = micAt + 16;
    QByteArray message = Signature;
    QByteArray payload;
    put<quint32>(message, 3);
    const auto addField = [&message, &payload](const QByteArray &value) {
        put<quint16>(message, quint16(value.size()));
        put<quint16>(message, quint16(value.size()));
        put<quint32>(message, quint32(headerSize + payload.size()));
        payload += value;
    };
    addField(lmResponse);
    addField(ntResponse);
    addField(utf16(m_domain));
    addField(utf16(m_user));
    addField({}); // workstation
    addField({}); // session key: no key exchange
    put<quint32>(message, flags);
    message.append(8, '\0'); // version
    message.append(16, '\0'); // message integrity code
    message += payload;
    if (withMic)
        message.replace(micAt, 16, hmacMd5(sessionKey, m_negotiate + challenge + message));
    return message;
}
