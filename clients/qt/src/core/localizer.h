// The texts of the program, from the language files of the original SDS Manager.
//
// language/<code>.ini are the files of SDS Manager for Windows, unchanged. language/extra/<code>.ini
// have the texts that only this program needs, or that name something else on Linux; they win.
#pragma once

#include <QString>
#include <QVariant>

struct LanguageInfo {
    QString code;
    QString name;
};

namespace Localizer
{
QList<LanguageInfo> languages();
/// Uses a language; an empty code follows the desktop.
void setLanguage(const QString &code);
bool contains(const QString &section, const QString &key);
QString text(const QString &section, const QString &key);
/// String.Format of .NET, as far as the language files use it.
QString format(const QString &pattern, const QVariantList &arguments);
}

/// Texts of one section.
class Loc
{
public:
    explicit constexpr Loc(const char *section)
        : m_section(section)
    {
    }
    QString operator()(const QString &key) const { return Localizer::text(QLatin1String(m_section), key); }
    QString operator()(const char *key) const { return (*this)(QString::fromLatin1(key)); }

    template<class... Args>
    QString f(const QString &key, const Args &...args) const
    {
        return Localizer::format((*this)(key), QVariantList{QVariant::fromValue(args)...});
    }
    template<class... Args>
    QString f(const char *key, const Args &...args) const
    {
        return f(QString::fromLatin1(key), args...);
    }

private:
    const char *m_section;
};
