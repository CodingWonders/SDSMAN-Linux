// Short names for reading the JSON objects of the SDS API.
#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QTimeZone>

using Json = QJsonObject;
using JsonList = QList<QJsonObject>;

inline QJsonValue field(const Json &o, const char *key)
{
    return o.value(QLatin1StringView(key));
}

inline bool has(const Json &o, const char *key)
{
    const QJsonValue v = field(o, key);
    return !v.isUndefined() && !v.isNull();
}

/// Text of a field. Numbers are written out, a missing field is empty.
inline QString str(const Json &o, const char *key)
{
    const QJsonValue v = field(o, key);
    return v.isDouble() ? QString::number(v.toInteger()) : v.toString();
}

inline qint64 num(const Json &o, const char *key)
{
    return field(o, key).toInteger();
}

inline bool flag(const Json &o, const char *key)
{
    return field(o, key).toBool();
}

inline Json obj(const Json &o, const char *key)
{
    return field(o, key).toObject();
}

inline QStringList toStrings(const QJsonValue &value)
{
    QStringList result;
    const QJsonArray array = value.toArray();
    for (const QJsonValue &v : array)
        result << v.toString();
    return result;
}

inline QStringList strs(const Json &o, const char *key)
{
    return toStrings(field(o, key));
}

inline JsonList toList(const QJsonValue &value)
{
    JsonList result;
    const QJsonArray array = value.toArray();
    for (const QJsonValue &v : array)
        result << v.toObject();
    return result;
}

inline JsonList list(const Json &o, const char *key)
{
    return toList(field(o, key));
}

/// Time of a field. The server writes UTC, also when it leaves the zone out.
inline QDateTime parseTime(const QString &text)
{
    QDateTime time = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (time.isValid() && time.timeSpec() == Qt::LocalTime)
        time.setTimeZone(QTimeZone::UTC);
    // DateTime.MinValue of the server means "no date".
    return time.isValid() && time.date().year() > 1 ? time : QDateTime();
}

inline QDateTime when(const Json &o, const char *key)
{
    return parseTime(field(o, key).toString());
}

/// Trimmed text for a request; null when it is empty.
inline QJsonValue orNull(const QString &text)
{
    const QString trimmed = text.trimmed();
    return trimmed.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(trimmed);
}

inline bool sameText(const QString &a, const QString &b)
{
    return a.compare(b, Qt::CaseInsensitive) == 0;
}

inline bool isFinished(const Json &job)
{
    const QString status = str(job, "status");
    return status == QLatin1String("Succeeded") || status == QLatin1String("Failed");
}

inline bool succeeded(const Json &job)
{
    return str(job, "status") == QLatin1String("Succeeded");
}

/// The result of a job, which the server sends as JSON text inside the JSON.
inline QJsonValue jobResult(const Json &job)
{
    const QJsonDocument document = QJsonDocument::fromJson(str(job, "resultJson").toUtf8());
    if (document.isArray())
        return document.array();
    return document.isObject() ? QJsonValue(document.object()) : QJsonValue();
}
