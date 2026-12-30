#include "localizer.h"

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QLocale>

using namespace Qt::StringLiterals;

namespace
{
using Texts = QHash<QString, QString>;

const QStringList codes{u"en-US"_s, u"de-DE"_s, u"es-ES"_s, u"fr-FR"_s, u"hu-HU"_s, u"it-IT"_s, u"pt-PT"_s, u"tr-TR"_s, u"zh-CN"_s};

Texts fallback;
Texts current;

QString decode(QString value)
{
    value.replace("{quot;}"_L1, "\""_L1);
    value.replace("{crlf;}"_L1, "\n"_L1);
    value.replace("{space;}"_L1, " "_L1);
    value.replace("{tab;}"_L1, "\t"_L1);
    return value;
}

void read(const QString &path, Texts &texts)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning("The language file %s cannot be read", qUtf8Printable(path));
        return;
    }
    QString section;
    const QString content = QString::fromUtf8(file.readAll());
    for (QStringView line : QStringView(content).split(u'\n')) {
        if (line.startsWith(QChar::ByteOrderMark))
            line = line.mid(1);
        while (line.endsWith(u'\r'))
            line.chop(1);
        if (line.startsWith(u'[') && line.endsWith(u']')) {
            section = line.sliced(1, line.size() - 2).toString() + u'/';
            continue;
        }
        const qsizetype equals = line.indexOf(u'=');
        if (equals > 0 && !line.startsWith(u';'))
            texts.insert(section + line.first(equals).toString(), decode(line.sliced(equals + 1).toString()));
    }
}

Texts load(const QString &code)
{
    Texts texts;
    read(u":/language/"_s + code + u".ini"_s, texts);
    read(u":/language/extra/"_s + code + u".ini"_s, texts);
    return texts;
}

QString pickForDesktop()
{
    const QStringList wanted = QLocale::system().uiLanguages();
    for (const QString &language : wanted) {
        for (const QString &code : codes) {
            if (code.compare(language, Qt::CaseInsensitive) == 0)
                return code;
        }
        const QString prefix = language.section(u'-', 0, 0) + u'-';
        for (const QString &code : codes) {
            if (code.startsWith(prefix, Qt::CaseInsensitive))
                return code;
        }
    }
    return codes.first();
}

QString find(const QString &section, const QString &key)
{
    const QString name = section + u'/' + key;
    auto found = current.constFind(name);
    if (found != current.constEnd())
        return *found;
    found = fallback.constFind(name);
    return found == fallback.constEnd() ? QString() : *found;
}

QString formatArgument(const QVariant &value, const QString &spec)
{
    const QLocale locale;
    if (value.metaType().id() == QMetaType::QDateTime) {
        const QDateTime time = value.toDateTime();
        if (spec.isEmpty() || spec == "d"_L1)
            return locale.toString(time.date(), QLocale::ShortFormat);
        return time.toString(spec);
    }
    if (spec == "N0"_L1)
        return locale.toString(value.toLongLong());
    return value.toString();
}
}

QList<LanguageInfo> Localizer::languages()
{
    static const QList<LanguageInfo> found = [] {
        QList<LanguageInfo> result;
        for (const QString &code : codes) {
            Texts texts;
            read(u":/language/"_s + code + u".ini"_s, texts);
            result.append({code, texts.value(u"LanguageFileInformation/LanguageName"_s, code)});
        }
        return result;
    }();
    return found;
}

void Localizer::setLanguage(const QString &code)
{
    if (fallback.isEmpty())
        fallback = load(codes.first());
    const QString chosen = codes.contains(code) ? code : pickForDesktop();
    current = chosen == codes.first() ? fallback : load(chosen);
}

bool Localizer::contains(const QString &section, const QString &key)
{
    return !find(section, key).isNull();
}

QString Localizer::text(const QString &section, const QString &key)
{
    QString value = find(section, key);
    if (value.isNull()) {
        qWarning("Missing text: [%s] %s", qUtf8Printable(section), qUtf8Printable(key));
        return key;
    }
    return value.replace("{lbrace;}"_L1, "{"_L1).replace("{rbrace;}"_L1, "}"_L1);
}

QString Localizer::format(const QString &pattern, const QVariantList &arguments)
{
    QString result;
    for (qsizetype i = 0; i < pattern.size(); ++i) {
        const QChar c = pattern.at(i);
        const qsizetype end = c == u'{' ? pattern.indexOf(u'}', i) : -1;
        if (end < 0) {
            result += c;
            continue;
        }
        const QString token = pattern.sliced(i + 1, end - i - 1);
        const qsizetype colon = token.indexOf(u':');
        bool isNumber = false;
        const int index = QStringView(token).first(colon < 0 ? token.size() : colon).toInt(&isNumber);
        if (!isNumber || index >= arguments.size()) {
            result += c;
            continue;
        }
        result += formatArgument(arguments.at(index), colon < 0 ? QString() : token.sliced(colon + 1));
        i = end;
    }
    return result;
}
