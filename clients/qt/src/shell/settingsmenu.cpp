#include "settingsmenu.h"

#include "core/localizer.h"
#include "ui/theme.h"

#include <QActionGroup>
#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QTimer>
#include <QTranslator>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("MainForm");

QActionGroup *addChoices(QMenu *menu, const QList<QPair<QString, QString>> &choices, const QString &current, std::function<void(const QString &)> chosen)
{
    auto *group = new QActionGroup(menu);
    for (const auto &[value, text] : choices) {
        QAction *action = menu->addAction(text);
        action->setCheckable(true);
        action->setChecked(value == current);
        group->addAction(action);
        QObject::connect(action, &QAction::triggered, menu, [chosen, value] { chosen(value); });
    }
    return group;
}
}

void SettingsMenu::applyLanguage(const Preferences &preferences)
{
    static QTranslator *translator = nullptr;
    Localizer::setLanguage(preferences.language);
    delete translator; // also uninstalls it
    translator = new QTranslator(QCoreApplication::instance());
    const QLocale locale = preferences.language.isEmpty() ? QLocale::system() : QLocale(preferences.language);
    if (translator->load(locale, u"qtbase"_s, u"_"_s, QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(translator);
}

void SettingsMenu::addTo(QMenu *menu, Preferences &preferences, std::function<void()> languageChanged)
{
    const QString system = loc("UseSystemSettingToolStripMenuItem.Text");
    QMenu *colors = menu->addMenu(Theme::icon(u"preferences-desktop-color color-management"_s), loc("ColorModeToolStripMenuItem.Text"));
    addChoices(colors, {{u"System"_s, system}, {u"Light"_s, loc("LightToolStripMenuItem.Text")}, {u"Dark"_s, loc("DarkToolStripMenuItem.Text")}}, preferences.colorMode, [&preferences](const QString &mode) {
        preferences.colorMode = mode;
        preferences.save();
        Theme::applyColorMode(mode);
    });
    QMenu *languages = menu->addMenu(Theme::icon(u"preferences-desktop-locale"_s), loc("LanguageToolStripMenuItem.Text"));
    QList<QPair<QString, QString>> choices{{QString(), system}};
    const QList<LanguageInfo> known = Localizer::languages();
    for (const LanguageInfo &language : known)
        choices.append({language.code, language.name});
    addChoices(languages, choices, preferences.language, [&preferences, languageChanged = std::move(languageChanged)](const QString &code) {
        if (code == preferences.language)
            return;
        preferences.language = code;
        preferences.save();
        applyLanguage(preferences);
        // The menu that sent this goes away.
        QTimer::singleShot(0, QCoreApplication::instance(), languageChanged);
    });
}

void SettingsMenu::addMnemonics(const QList<QAction *> &actions)
{
    QString used;
    for (QAction *action : actions) {
        const QString text = action->text();
        if (action->isSeparator() || text.contains(u'&'))
            continue;
        for (qsizetype i = 0; i < text.size(); ++i) {
            const QChar letter = text.at(i).toLower();
            if (letter.unicode() < 128 && letter.isLetter() && !used.contains(letter)) {
                used += letter;
                action->setText(text.first(i) + u'&' + text.sliced(i));
                break;
            }
        }
        if (action->menu())
            addMnemonics(action->menu()->actions());
    }
}
