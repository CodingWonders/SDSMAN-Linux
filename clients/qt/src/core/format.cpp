#include "format.h"

#include "error.h"
#include "localizer.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>

using namespace Qt::StringLiterals;

QString describeError(const std::exception &error)
{
    const auto *appError = dynamic_cast<const AppError *>(&error);
    if (!appError)
        return QString::fromUtf8(error.what());
    QStringList lines{appError->message()};
    if (const auto *apiError = dynamic_cast<const ApiError *>(&error)) {
        const Json errors = obj(apiError->problem(), "errors");
        for (auto it = errors.begin(); it != errors.end(); ++it) {
            const QStringList messages = toStrings(it.value());
            for (const QString &message : messages)
                lines << (it.key().isEmpty() ? message : it.key() + ": "_L1 + message);
        }
    }
    return lines.join(u'\n');
}

QString formatBytes(qint64 bytes)
{
    static const QStringList units{u"B"_s, u"KB"_s, u"MB"_s, u"GB"_s, u"TB"_s};
    double value = double(bytes);
    int unit = 0;
    while (value >= 1024 && unit < units.size() - 1) {
        value /= 1024;
        ++unit;
    }
    return (unit == 0 ? QString::number(bytes) : QLocale().toString(value, 'f', 1)) + u' ' + describe("Unit", units.at(unit));
}

QString formatDuration(qint64 seconds)
{
    seconds = std::max<qint64>(0, seconds);
    if (seconds < 60)
        return u"%1 s"_s.arg(seconds);
    const qint64 minutes = (seconds + 30) / 60;
    if (minutes < 60)
        return u"%1 min"_s.arg(minutes);
    return u"%1 h %2 min"_s.arg(minutes / 60).arg(minutes % 60);
}

QString formatDate(const QDateTime &time)
{
    return time.isValid() ? QLocale().toString(time.toLocalTime(), QLocale::ShortFormat) : QString();
}

QString formatLongDate(const QDateTime &time)
{
    return time.isValid() ? QLocale().toString(time.toLocalTime(), u"dddd, d MMMM yyyy "_s + QLocale().timeFormat(QLocale::ShortFormat)) : QString();
}

QString describe(const char *kind, const QString &value)
{
    const QString key = QLatin1String(kind) + u'.' + value;
    if (value.isEmpty() || !Localizer::contains(u"Values"_s, key))
        return value;
    return Localizer::text(u"Values"_s, key);
}

Choices describeAll(const char *kind, const QStringList &values)
{
    Choices choices;
    for (const QString &value : values)
        choices.append({value, describe(kind, value)});
    return choices;
}

QString describeJobProgress(const Json &job)
{
    static constexpr Loc texts("JobProgress");
    if (str(job, "status") == "Queued"_L1)
        return texts("Waiting.Label");
    const qint64 progress = num(job, "progress");
    const QString percent = QString::number(progress) + u'%';
    const QDateTime started = when(job, "startedUtc");
    if (isFinished(job) || !started.isValid())
        return percent;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    QStringList parts{percent, texts.f("Elapsed.Label", formatDuration(started.secsTo(now)))};
    // The progress was right when it was saved, not now.
    QDateTime saved = when(job, "progressUtc");
    if (!saved.isValid())
        saved = now;
    const double worked = double(started.msecsTo(saved)) / 1000;
    if (progress >= 2 && progress < 100 && worked >= 10) {
        const double left = worked * double(100 - progress) / double(progress) - double(saved.msecsTo(now)) / 1000;
        parts << (left < 5 ? texts("AlmostDone.Label") : texts.f("Left.Label", formatDuration(qint64(left))));
    }
    return parts.join(", "_L1);
}

QString describeJob(const Json &job)
{
    const QString error = str(job, "error");
    return error.isEmpty() ? str(job, "description") : str(job, "description") + " - "_L1 + error;
}

QString describeDriverFilters(const JsonList &filters)
{
    if (filters.isEmpty())
        return Loc("DriverGroupsPage")("None.Label");
    QStringList parts;
    for (const Json &filter : filters)
        parts << u"%1 %2: %3"_s.arg(describe("FilterType", str(filter, "type")), describe("FilterPolicy", str(filter, "policy")), strs(filter, "values").join(", "_L1));
    return parts.join("; "_L1);
}

QStringList splitList(const QString &text)
{
    static const QRegularExpression separator(u"[,;]"_s);
    QStringList items;
    const QStringList parts = text.split(separator);
    for (const QString &part : parts) {
        if (!part.trimmed().isEmpty())
            items << part.trimmed();
    }
    return items;
}

QString normalizeMac(const QString &text)
{
    QString digits = text.trimmed().toUpper();
    static const QRegularExpression separators(u"[:\\-. ]"_s);
    static const QRegularExpression valid(u"^[0-9A-F]{12}$"_s);
    digits.remove(separators);
    return valid.match(digits).hasMatch() ? digits : QString();
}
