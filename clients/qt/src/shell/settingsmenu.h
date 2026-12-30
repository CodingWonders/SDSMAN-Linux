// The settings of the program, in menus that the sign-in dialog and the main window share.
#pragma once

#include "core/preferences.h"

#include <QMenu>

#include <functional>

namespace SettingsMenu
{
/// Loads the language of the preferences, also for the texts of Qt itself.
void applyLanguage(const Preferences &preferences);
/// Adds the menus for the colors and the language. `languageChanged` runs after the menu has closed.
void addTo(QMenu *menu, Preferences &preferences, std::function<void()> languageChanged);
/// Gives the entries of a menu, or of a menu bar, letters to reach them with Alt.
void addMnemonics(const QList<QAction *> &actions);
}
