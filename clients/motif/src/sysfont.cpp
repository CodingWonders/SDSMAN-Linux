#include "sysfont.h"
#include "util.h"
#include <X11/Xatom.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sstream>

static Window gOwner = None;
static Atom gProperty = None, gManager = None;

bool parseFontName(const std::string &text, SystemFont &font) {
    std::string name = trim(text);
    double size = 0;
    if (size_t space = name.find_last_of(" ,"); space != std::string::npos) {
        char *end = nullptr;
        double n = strtod(name.c_str() + space + 1, &end);
        if (end != name.c_str() + space + 1 && !*end && n > 0) { size = n; name = trim(name.substr(0, space)); }
    }
    // The client picks its own weights.
    static const char *const styles[] = {"regular", "normal", "book", "medium", "bold", "semi-bold", "semibold", "light", "thin", "heavy", "black", "italic", "oblique", "roman"};
    while (!name.empty()) {
        if (name.back() == ',') { name = trim(name.substr(0, name.size() - 1)); continue; }
        size_t space = name.rfind(' ');
        if (space == std::string::npos) break;
        std::string last = lower(name.substr(space + 1));
        if (std::none_of(std::begin(styles), std::end(styles), [&](auto s) { return last == s; })) break;
        name = trim(name.substr(0, space));
    }
    if (size_t comma = name.find(','); comma != std::string::npos) name = trim(name.substr(0, comma)); // the first of several
    if (name.empty()) return false;
    font.family = name;
    font.size = size > 0 ? std::clamp(size, 6.0, 32.0) : 10;
    return true;
}

// The string setting `wanted` of an XSETTINGS property; "" when it is not there.
static std::string settingIn(const unsigned char *data, size_t length, const std::string &wanted) {
    if (length < 12) return {};
    bool big = data[0] == MSBFirst;
    size_t at = 8;
    auto number = [&](size_t bytes) -> uint32_t {
        if (bytes > length - at) { at = length; return 0; }
        uint32_t v = 0;
        for (size_t i = 0; i < bytes; ++i) v |= uint32_t(data[at + i]) << 8 * (big ? bytes - 1 - i : i);
        at += bytes;
        return v;
    };
    auto text = [&](size_t bytes) -> std::string {
        if (bytes > length - at) { at = length; return {}; }
        std::string s(reinterpret_cast<const char *>(data + at), bytes);
        at = std::min(length, at + (bytes + 3) / 4 * 4);
        return s;
    };
    for (uint32_t left = number(4); left > 0 && at < length; --left) {
        uint32_t type = number(1);
        number(1);
        std::string name = text(number(2));
        number(4);
        if (type == 0) number(4);
        else if (type == 1) { std::string value = text(number(4)); if (name == wanted) return value; }
        else if (type == 2) { number(4); number(4); }
        else break;
    }
    return {};
}
static std::string fromXSettings(Display *d) {
    int screen = DefaultScreen(d);
    Window root = RootWindow(d, screen);
    if (!gProperty) {
        gProperty = XInternAtom(d, "_XSETTINGS_SETTINGS", False);
        gManager = XInternAtom(d, "MANAGER", False);
        XWindowAttributes a;
        if (XGetWindowAttributes(d, root, &a)) XSelectInput(d, root, a.your_event_mask | StructureNotifyMask);
    }
    std::string value;
    XGrabServer(d); // so that the owner cannot go away in between
    gOwner = XGetSelectionOwner(d, XInternAtom(d, ("_XSETTINGS_S" + std::to_string(screen)).c_str(), False));
    if (gOwner) {
        XSelectInput(d, gOwner, StructureNotifyMask | PropertyChangeMask);
        Atom type;
        int format;
        unsigned long count, more;
        unsigned char *data = nullptr;
        if (XGetWindowProperty(d, gOwner, gProperty, 0, 1 << 18, False, gProperty, &type, &format, &count, &more, &data) == 0 && data && format == 8) value = settingIn(data, count, "Gtk/FontName");
        if (data) XFree(data);
    }
    XUngrabServer(d);
    XFlush(d);
    return value;
}
bool isSettingsEvent(const XEvent &e) {
    if (gOwner && e.type == PropertyNotify && e.xproperty.window == gOwner) return e.xproperty.atom == gProperty;
    if (gOwner && e.type == DestroyNotify && e.xdestroywindow.window == gOwner) { gOwner = None; return true; }
    return gManager && e.type == ClientMessage && e.xclient.message_type == gManager;
}

static bool fromGnome(SystemFont &font) {
    if (findProgram("gsettings").empty()) return false;
    auto get = [](const char *key) {
        auto r = runProgram({"gsettings", "get", "org.gnome.desktop.interface", key});
        std::string s = r.status == 0 ? trim(r.output) : "";
        return s.size() > 1 && s.front() == '\'' ? s.substr(1, s.size() - 2) : s;
    };
    if (!parseFontName(get("font-name"), font)) return false;
    double scale = strtod(get("text-scaling-factor").c_str(), nullptr);
    if (scale >= 0.5 && scale <= 3) font.size = std::clamp(font.size * scale, 6.0, 32.0);
    return true;
}
static bool fromKde(SystemFont &font) {
    const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    std::string text, file = (config && *config ? std::string(config) : std::string(home ? home : "") + "/.config") + "/kdeglobals";
    try { text = readFile(file); } catch (const std::exception &) { return false; }
    std::istringstream lines(text);
    std::string line, section;
    while (std::getline(lines, line)) {
        if (line.starts_with("[")) section = trim(line);
        else if (section == "[General]" && line.starts_with("font=")) { // Family,points,...
            size_t a = line.find(',');
            if (a == std::string::npos) return false;
            return parseFontName(line.substr(5, a - 5) + " " + line.substr(a + 1, line.find(',', a + 1) - a - 1), font);
        }
    }
    return false;
}
SystemFont findSystemFont(Display *d, const std::string &chosen) {
    SystemFont font;
    std::string live = fromXSettings(d); // always, to hear of changes
    if (parseFontName(chosen, font) || parseFontName(live, font)) return font;
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    bool kde = desktop && strstr(desktop, "KDE");
    if (kde ? fromKde(font) || fromGnome(font) : fromGnome(font) || fromKde(font)) return font;
    return {};
}
