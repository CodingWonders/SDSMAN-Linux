#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QString>

class QWidget;

namespace Theme
{
/// Follows the desktop, or forces a light or a dark palette ("System", "Light" or "Dark").
void applyColorMode(const QString &mode);
/// Takes the dark or light variant of the icons, after the colors changed.
void matchIcons();
bool isDark();
QColor good();
QColor warn();
QColor bad();
QColor muted();
/// `amount` of a color on the window background.
QColor tint(const QColor &color, qreal amount);
/// Colors the text of a widget; an invalid color stands for the normal one. When it is one of the colors above,
/// the widget keeps it in step when the program changes between light and dark.
void setTextColor(QWidget *widget, const QColor &color, QPalette::ColorRole role = QPalette::WindowText);
QFont mono();
QFont scaled(qreal factor, bool bold = true);
/// Icon of the desktop theme; the first of the names that exists.
QIcon icon(const QString &names);
}
