// The font of the desktop.
#pragma once
#include <X11/Xlib.h>
#include <string>

struct SystemFont { std::string family = "Sans"; double size = 10; };
// "Adwaita Sans Bold 11" and the like; false when there is no family in it.
bool parseFontName(const std::string &text, SystemFont &font);
// The first that is set: `chosen`, XSETTINGS, the settings of GNOME or KDE, plain Sans.
SystemFont findSystemFont(Display *display, const std::string &chosen);
// Whether an event says that the settings of the desktop changed.
bool isSettingsEvent(const XEvent &event);
