#include <sstream>
#include "ui.h"
#include "sysfont.h"
#include <X11/IntrinsicP.h>
#include <X11/CoreP.h>
#include <X11/Xft/Xft.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <Xm/Scale.h>
#include <Xm/XmAll.h>
#include <Xm/TabStack.h>
#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <langinfo.h>
#include <mutex>
#include <unistd.h>

// ---------------------------------------------------------------- Main loop
namespace {
int gPipe[2];
std::mutex gQueueLock;
std::deque<std::function<void()>> gQueue;

void drainQueue(XtPointer, int *, XtInputId *) {
    char buf[256];
    while (read(gPipe[0], buf, sizeof buf) > 0) {}
    std::deque<std::function<void()>> work;
    { std::lock_guard g(gQueueLock); work.swap(gQueue); }
    for (auto &f : work) f();
}
} // namespace
void postToMain(std::function<void()> fn) {
    { std::lock_guard g(gQueueLock); gQueue.push_back(std::move(fn)); }
    char c = 0;
    if (write(gPipe[1], &c, 1) < 0) {} // a full pipe already wakes the loop
}
void runLater(unsigned long ms, std::function<void()> fn) {
    XtAppAddTimeOut(ui::app, ms, [](XtPointer p, XtIntervalId *) {
        std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(p));
        (*f)();
    }, new std::function<void()>(std::move(fn)));
}
void Detached::promise_type::unhandled_exception() {
    try { throw; }
    catch (const std::exception &e) { fprintf(stderr, "sdsman-motif: %s\n", e.what()); }
}

namespace ui {
XtAppContext app;
Widget top;

// ---------------------------------------------------------------- Fonts and colors
namespace {
std::map<Font, XmFontList> gFonts;
struct FontSpec { std::string family; const char *style; int size; };
SystemFont gFont;
bool gScreenFont = false; // for code: the terminal font of the MaXX desktop
bool gHelvetica = false; // the font is the one of the MaXX desktop
bool gScheme = false; // the desktop has one of the color schemes of MaXX
std::string gChosenFont;
FontSpec fontSpec(Font f) {
    int size = int(gFont.size + 0.5);
    switch (f) {
    case Font::Small: return {gFont.family, "", std::max(7, int(gFont.size * 0.85 + 0.5))};
    case Font::Bold: return {gFont.family, "Bold", size};
    case Font::Heading: return {gFont.family, "Bold", int(gFont.size * 1.2 + 0.5)};
    case Font::Title: return {gFont.family, "Bold", int(gFont.size * 1.6 + 0.5)};
    case Font::Mono: return {gScreenFont ? "X11 Screen" : "Monospace", "", gScreenFont ? int(size * 1.1 + 0.5) : size}; // 11 points are the 15 pixels of the MaXX programs
    case Font::Menu: return {gFont.family, gHelvetica ? "Bold Oblique" : gScheme ? "Bold Italic" : "", size}; // the menus of IRIX
    default: return {gFont.family, "", size};
    }
}
Display *dpy() { return XtDisplay(top); }
Palette gPalette, gSystem;
std::string gMode = "system";
std::map<Widget, Tone> gTones;

XColor colorOf(Pixel p) {
    XColor c{};
    c.pixel = p;
    XQueryColor(dpy(), DefaultColormapOfScreen(XtScreen(top)), &c);
    return c;
}
Pixel allocate(int r, int g, int b) {
    XColor c{};
    c.red = (unsigned short)(r * 257);
    c.green = (unsigned short)(g * 257);
    c.blue = (unsigned short)(b * 257);
    c.flags = DoRed | DoGreen | DoBlue;
    XAllocColor(dpy(), DefaultColormapOfScreen(XtScreen(top)), &c);
    return c.pixel;
}
Pixel blend(Pixel a, Pixel b, double part) {
    XColor x = colorOf(a), y = colorOf(b);
    auto mix = [&](unsigned short p, unsigned short q) { return int((p * (1 - part) + q * part) / 257); };
    return allocate(mix(x.red, y.red), mix(x.green, y.green), mix(x.blue, y.blue));
}
bool isDark(Pixel p) {
    XColor c = colorOf(p);
    return 0.3 * c.red + 0.59 * c.green + 0.11 * c.blue < 0.45 * 65535;
}
void derive(Palette &p) {
    bool dark = isDark(p.surface);
    p.muted = blend(p.text, p.surface, 0.35);
    p.good = dark ? allocate(130, 220, 120) : allocate(0, 90, 0);
    p.warn = dark ? allocate(252, 200, 60) : allocate(120, 60, 0);
    p.bad = dark ? allocate(255, 150, 140) : allocate(160, 10, 10);
    p.accent = dark ? allocate(130, 190, 255) : allocate(0, 50, 140);
    p.selection = isDark(p.window) ? blend(p.window, allocate(90, 140, 220), 0.6) : allocate(30, 70, 130);
    p.line = blend(p.window, p.windowText, 0.25);
}
bool isEntry(Widget w) { return XtIsSubclass(w, xmTextWidgetClass) || XtIsSubclass(w, xmTextFieldWidgetClass) || XtIsSubclass(w, xmListWidgetClass); }
void fontAll(Widget w) {
    if (XtIsSubclass(w, xmLabelWidgetClass) || isEntry(w)) XtVaSetValues(w, XmNfontList, fontList(Font::Body), XmNrenderTable, fontList(Font::Body), nullptr);
    if (XtIsComposite(w)) {
        WidgetList kids; Cardinal n;
        XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
        for (Cardinal i = 0; i < n; ++i) if (XtIsWidget(kids[i])) fontAll(kids[i]);
    }
}
} // namespace

const Palette &palette() { return gPalette; }
Pixel tonePixel(Tone t) {
    switch (t) {
    case Tone::Muted: return gPalette.muted;
    case Tone::Good: return gPalette.good;
    case Tone::Warn: return gPalette.warn;
    case Tone::Bad: return gPalette.bad;
    case Tone::Accent: return gPalette.accent;
    default: return gPalette.text;
    }
}
static std::string resource(const std::string &name);
void setColorMode(const std::string &mode) {
    gMode = mode;
    gPalette = gSystem;
    if (mode == "dark") {
        gPalette.surface = allocate(56, 58, 62);
        gPalette.window = allocate(34, 35, 38);
        gPalette.text = gPalette.windowText = allocate(232, 232, 232);
    } else if (mode == "light") {
        gPalette.surface = allocate(222, 222, 222);
        gPalette.window = allocate(252, 252, 252);
        gPalette.text = gPalette.windowText = allocate(0, 0, 0);
    }
    derive(gPalette);
    gPalette.selection = schemeColor("textSelectedBackground", gPalette.selection);
}
void paint(Widget w) {
    if (!XtIsWidget(w)) return;
    if (gMode != "system" && XmIsPrimitive(w)) {
        XmChangeColor(w, isEntry(w) ? gPalette.window : gPalette.surface);
        XtVaSetValues(w, XmNforeground, isEntry(w) ? gPalette.windowText : gPalette.text, nullptr);
    } else if (gMode != "system" && XmIsManager(w)) {
        XmChangeColor(w, gPalette.surface);
        XtVaSetValues(w, XmNforeground, gPalette.text, nullptr);
    } else if (gMode != "system" && XtIsShell(w)) XtVaSetValues(w, XmNbackground, gPalette.surface, nullptr);
    if (auto t = gTones.find(w); t != gTones.end()) XtVaSetValues(w, XmNforeground, tonePixel(t->second), nullptr);
    if (XtIsComposite(w)) {
        WidgetList kids; Cardinal n;
        XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
        for (Cardinal i = 0; i < n; ++i) paint(kids[i]);
    }
    for (Cardinal i = 0; i < w->core.num_popups; ++i) paint(w->core.popup_list[i]);
}
// The family, when the font that stands for it has the characters of the language; if not, one that has them.
static std::string familyFor(const std::string &family, const std::string &language) {
    auto match = [](const char *name, const char *lang) {
        FcPattern *p = FcPatternCreate();
        FcPatternAddString(p, FC_FAMILY, reinterpret_cast<const FcChar8 *>(name));
        if (lang) FcPatternAddString(p, FC_LANG, reinterpret_cast<const FcChar8 *>(lang));
        FcConfigSubstitute(nullptr, p, FcMatchPattern);
        FcDefaultSubstitute(p);
        FcResult r;
        FcPattern *m = FcFontMatch(nullptr, p, &r);
        FcPatternDestroy(p);
        return m;
    };
    std::string found = family;
    // Without the language, as the widgets ask for it: with it, another font would answer for the family.
    if (FcPattern *m = match(family.c_str(), nullptr)) {
        FcLangSet *langs = nullptr;
        bool covers = FcPatternGetLangSet(m, FC_LANG, 0, &langs) != FcResultMatch || FcLangSetHasLang(langs, reinterpret_cast<const FcChar8 *>(language.c_str())) != FcLangDifferentLang;
        FcPatternDestroy(m);
        if (covers) return family;
    }
    if (FcPattern *m = match("sans-serif", language.c_str())) {
        FcChar8 *name;
        if (FcPatternGetString(m, FC_FAMILY, 0, &name) == FcResultMatch) found = reinterpret_cast<char *>(name);
        FcPatternDestroy(m);
    }
    return found;
}
// The desktop of MaXX has a setting for smooth text. Without it, text has hard edges there, like the
// one of its own programs. Said to fontconfig, so it holds for all that this process draws.
static void followTextSmoothing() {
    static bool done = false;
    std::string smooth = lower(resource("smoothText"));
    if (done || !gScheme || (smooth != "false" && smooth != "off" && smooth != "0" && smooth != "no")) return;
    done = true;
    static const char rules[] = "<?xml version='1.0'?><!DOCTYPE fontconfig SYSTEM 'fonts.dtd'><fontconfig><match target='font'>"
        "<edit name='antialias' mode='assign'><bool>false</bool></edit><edit name='hinting' mode='assign'><bool>true</bool></edit>"
        "<edit name='hintstyle' mode='assign'><const>hintfull</const></edit></match></fontconfig>";
    FcConfigParseAndLoadFromMemory(FcConfigGetCurrent(), reinterpret_cast<const FcChar8 *>(rules), FcFalse);
}
// On MaXX everything is in Helvetica: the bitmaps of X11, as in its own programs. Asked by name,
// fontconfig would answer with a look-alike (it passes over bitmaps), so it gets the files. False
// when they are not on this computer.
static bool useHelvetica() {
    static const bool there = [] {
        static const char rules[] = "<?xml version='1.0'?><!DOCTYPE fontconfig SYSTEM 'fonts.dtd'><fontconfig><selectfont><acceptfont>"
            "<pattern><patelt name='family'><string>Adobe Helvetica</string></patelt></pattern><pattern><patelt name='family'><string>X11 Helvetica</string></patelt></pattern><pattern><patelt name='family'><string>X11 Screen</string></patelt></pattern><pattern><patelt name='family'><string>SGI Screen</string></patelt></pattern><glob>*/helv*.pcf*</glob><glob>*/sgi/Scr*.pcf*</glob></acceptfont></selectfont>"
            // A name of their own: other files, with other widths, may be installed under the usual one.
            "<match target='scan'><test name='file' compare='contains'><string>/helv</string></test><test name='family' compare='eq'><string>Adobe Helvetica</string></test>"
            "<edit name='family' mode='assign'><string>X11 Helvetica</string></edit></match>"
            "<match target='scan'><test name='file' compare='contains'><string>/sgi/Scr</string></test><edit name='family' mode='assign'><string>X11 Screen</string></edit></match>"
            "<match target='scan'><test name='file' compare='contains'><string>/helv</string></test><test name='family' compare='eq'><string>Helvetica</string></test>"
            "<edit name='family' mode='assign'><string>X11 Helvetica</string></edit></match></fontconfig>";
        FcConfigParseAndLoadFromMemory(FcConfigGetCurrent(), reinterpret_cast<const FcChar8 *>(rules), FcFalse);
        bool any = false;
        std::error_code ec;
        for (const char *folder : {"/usr/share/fonts/X11/100dpi", "/usr/share/fonts/X11/75dpi", "/usr/share/X11/fonts/100dpi", "/usr/share/X11/fonts/75dpi", "/usr/share/fonts/100dpi", "/usr/share/fonts/75dpi"})
            for (auto &file : std::filesystem::directory_iterator(folder, ec)) {
                std::string name = file.path().filename().string();
                if (name.starts_with("helv") && name.find("ISO8859") == std::string::npos) any |= FcConfigAppFontAddFile(FcConfigGetCurrent(), reinterpret_cast<const FcChar8 *>(file.path().c_str())) == FcTrue;
            }
        const char *home = getenv("MAXX_HOME");
        for (auto &file : std::filesystem::directory_iterator(std::filesystem::path(home && *home ? home : "/opt/MaXX") / "share/fonts/sgi", ec))
            if (file.path().filename().string().starts_with("Scr")) gScreenFont |= FcConfigAppFontAddFile(FcConfigGetCurrent(), reinterpret_cast<const FcChar8 *>(file.path().c_str())) == FcTrue;
        return any;
    }();
    return there;
}
// A string is drawn with the main font, and the characters it lacks with another one that has the
// most characters: names from the server can be in any script.
static std::string gOtherFamily;
static FcCharSet *gHas = nullptr, *gOtherHas = nullptr, *gCodeHas = nullptr;
static const char otherTag[] = "other";
static FcCharSet *charsOf(const std::string &family) {
    XftFont *f = XftFontOpen(dpy(), DefaultScreen(dpy()), XFT_FAMILY, XftTypeString, family.c_str(), XFT_SIZE, XftTypeDouble, 10.0, nullptr);
    FcCharSet *chars = f && f->charset ? FcCharSetCopy(f->charset) : nullptr;
    if (f) XftFontClose(dpy(), f);
    return chars;
}
struct Run { std::string text; bool other; };
static std::vector<Run> runsOf(const std::string &text) {
    std::vector<Run> runs;
    for (size_t i = 0; i < text.size();) {
        FcChar32 c = 0;
        int n = FcUtf8ToUcs4(reinterpret_cast<const FcChar8 *>(&text[i]), &c, int(text.size() - i));
        if (n <= 0) { n = 1; c = 0; }
        bool other = c > 126 && gHas && gOtherHas && !FcCharSetHasChar(gHas, c) && FcCharSetHasChar(gOtherHas, c);
        if (runs.empty() || runs.back().other != other) runs.push_back({"", other});
        runs.back().text.append(text, i, size_t(n));
        i += size_t(n);
    }
    return runs;
}
void setFonts(const std::string &chosen) {
    followTextSmoothing();
    gChosenFont = chosen;
    gHelvetica = gScheme && useHelvetica();
    if (gHelvetica) { // 10 points are the 14 pixels of the MaXX programs; only the size can be another one
        gFont = {"X11 Helvetica", 10};
        if (SystemFont own; parseFontName(chosen, own)) gFont.size = own.size;
    } else gFont = findSystemFont(dpy(), chosen);
    std::string language = lower(currentLanguage());
    if (!language.starts_with("zh")) language = language.substr(0, language.find('-'));
    if (!language.empty() && (!gHelvetica || language.starts_with("zh"))) gFont.family = familyFor(gFont.family, language);
    if (language.starts_with("zh")) gHelvetica = false;
    for (auto *set : {&gHas, &gOtherHas, &gCodeHas}) if (*set) { FcCharSetDestroy(*set); *set = nullptr; }
    gOtherFamily = familyFor(gFont.family, "zh-cn");
    gHas = charsOf(gFont.family);
    gOtherHas = charsOf(gOtherFamily);
    if (gScreenFont) gCodeHas = charsOf("X11 Screen");
    gFonts.clear(); // the old lists stay with the widgets that use them
}
bool fontsChanged() {
    if (gHelvetica) return false;
    SystemFont now = findSystemFont(dpy(), gChosenFont), used = gFont;
    static SystemFont last = now;
    bool changed = now.family != last.family || int(now.size + 0.5) != int(used.size + 0.5);
    last = now;
    return changed;
}
const std::string &fontFamily() { return gFont.family; }
int scaled(int pixels) { return int(pixels * std::max(1.0, gFont.size / 10)); }
int lineHeight() {
    XftFont *f = XftFontOpen(dpy(), DefaultScreen(dpy()), XFT_FAMILY, XftTypeString, gFont.family.c_str(), XFT_SIZE, XftTypeDouble, double(int(gFont.size + 0.5)), nullptr);
    int height = f ? f->ascent + f->descent : 16;
    if (f) XftFontClose(dpy(), f);
    return height;
}
XmFontList fontList(Font font) {
    auto &f = gFonts[font];
    if (!f) {
        FontSpec s = fontSpec(font);
        Args a;
        a(XmNfontName, s.family.c_str())(XmNfontStyle, s.style)(XmNfontSize, s.size)(XmNfontType, XmFONT_IS_XFT);
        Args b;
        b(XmNfontName, gOtherFamily.c_str())(XmNfontStyle, s.style)(XmNfontSize, s.size)(XmNfontType, XmFONT_IS_XFT);
        XmRendition r[] = {XmRenditionCreate(top, const_cast<char *>(XmFONTLIST_DEFAULT_TAG), a.list.data(), Cardinal(a.list.size())),
                           XmRenditionCreate(top, const_cast<char *>(otherTag), b.list.data(), Cardinal(b.list.size()))};
        f = XmRenderTableAddRenditions(nullptr, r, 2, XmMERGE_REPLACE);
        for (auto &each : r) XmRenditionFree(each);
    }
    return f;
}

static std::string resource(const std::string &name) {
    char *type = nullptr;
    XrmValue value{};
    std::string kind = name;
    kind[0] = char(toupper(kind[0]));
    if (!XrmGetResource(XtScreenDatabase(XtScreen(top)), ("sdsman-motif." + name).c_str(), ("SdsmanMotif." + kind).c_str(), &type, &value) || !value.addr) return {};
    return trim(reinterpret_cast<char *>(value.addr));
}
bool pointerInside(int &x, int &y) {
    Window root, child;
    int wx, wy;
    unsigned mask;
    if (!XtIsRealized(top) || !XQueryPointer(dpy(), XtWindow(top), &root, &child, &x, &y, &wx, &wy, &mask)) return false;
    Dimension w, h;
    XtVaGetValues(top, XmNwidth, &w, XmNheight, &h, nullptr);
    return wx >= 0 && wy >= 0 && wx < w && wy < h;
}
bool onMaxx() { return gScheme; }
Pixel schemeColor(const char *name, Pixel otherwise) {
    XColor c, exact;
    std::string value = gMode == "system" && gScheme ? resource(name) : "";
    return !value.empty() && XAllocNamedColor(dpy(), DefaultColormapOfScreen(XtScreen(top)), value.c_str(), &c, &exact) ? c.pixel : otherwise;
}
void init(int &argc, char **argv) {
    XtSetLanguageProc(nullptr, [](Display *, String, XtPointer) -> String {
        setlocale(LC_ALL, "");
        if (strcmp(nl_langinfo(CODESET), "UTF-8") != 0) setlocale(LC_CTYPE, "C.UTF-8"); // the program works in UTF-8
        setlocale(LC_NUMERIC, "C");
        XSetLocaleModifiers("");
        return setlocale(LC_CTYPE, nullptr);
    }, nullptr);
    if (pipe2(gPipe, O_NONBLOCK | O_CLOEXEC)) { perror("pipe"); exit(1); }
    // Asks the Motif of the MaXX desktop for its own look; any other Motif ignores these.
    static String look[] = {const_cast<char *>("*sgiMode: True"), const_cast<char *>("*useSchemes: all"), const_cast<char *>("*files*ItemsList.listSizePolicy: constant"), const_cast<char *>("*files*DirList.listSizePolicy: constant"), nullptr};
    top = XtVaOpenApplication(&app, const_cast<char *>("SdsmanMotif"), nullptr, 0, &argc, argv, look, sessionShellWidgetClass, nullptr);
    gScheme = !resource("scheme").empty();
    XtAppAddInput(app, gPipe[0], reinterpret_cast<XtPointer>(XtInputReadMask), drainQueue, nullptr);
    // The desktop's own colors, as its resources give them to a form and a list.
    Widget f = XtVaCreateWidget("form", xmFormWidgetClass, top, nullptr), l = XtVaCreateWidget("list", xmListWidgetClass, f, nullptr);
    XtVaGetValues(f, XmNbackground, &gSystem.surface, XmNforeground, &gSystem.text, nullptr);
    XtVaGetValues(l, XmNbackground, &gSystem.window, XmNforeground, &gSystem.windowText, nullptr);
    XtDestroyWidget(f);
}

// ---------------------------------------------------------------- Widgets
std::string plain(const std::string &text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '&' && i + 1 < text.size() && text[i + 1] != ' ') { ++i; }
        out += text[i];
    }
    return out;
}
static XmString compound(const std::string &text) {
    auto runs = runsOf(text);
    if (runs.empty()) runs.push_back({"", false});
    XmString all = nullptr;
    for (auto &run : runs) {
        XmString s = XmStringGenerate(const_cast<char *>(run.text.c_str()), run.other ? nullptr : const_cast<char *>(XmFONTLIST_DEFAULT_TAG), XmCHARSET_TEXT, run.other ? const_cast<char *>(otherTag) : nullptr);
        all = all ? XmStringConcatAndFree(all, s) : s;
    }
    return all;
}
Text::Text(const std::string &text)
    : s(compound(text)) {}
int textWidth(const std::string &text, Font font) { return XmStringWidth(fontList(font), Text(text).s); }
Widget make(WidgetClass kind, Widget parent, Args args, Font font) {
    if (kind != xmFormWidgetClass && kind != xmDrawingAreaWidgetClass && kind != xmSeparatorWidgetClass && kind != xmScrollBarWidgetClass) {
        // Both names: resource files that set fontList would win over the render table.
        args(XmNfontList, fontList(font))(XmNrenderTable, fontList(font));
    }
    return XtCreateManagedWidget(kind->core_class.class_name, kind, parent, args.list.data(), Cardinal(args.list.size()));
}
void on(Widget w, const char *callback, std::function<void(XtPointer)> fn) {
    auto f = new std::function<void(XtPointer)>(std::move(fn));
    XtAddCallback(w, const_cast<char *>(callback), [](Widget, XtPointer p, XtPointer data) {
        auto copy = *static_cast<std::function<void(XtPointer)> *>(p); // it may destroy the widget
        copy(data);
    }, f);
    XtAddCallback(w, XmNdestroyCallback, [](Widget, XtPointer p, XtPointer) { delete static_cast<std::function<void(XtPointer)> *>(p); }, f);
}
// Columns that take the room `wrap` of them take in a font of 10 points
static size_t columns(size_t wrap) { return std::max<size_t>(12, size_t(double(wrap) * 9.5 / std::max(9.5, gFont.size))); }
Widget label(Widget parent, const std::string &text, Font font, Tone tone, size_t wrap) {
    Text s(wrap ? wrapText(text, columns(wrap)) : text);
    Widget w = make(xmLabelWidgetClass, parent, Args()(XmNlabelString, s.s)(XmNalignment, XmALIGNMENT_BEGINNING), font);
    if (tone != Tone::Normal) setTone(w, tone);
    return w;
}
void setLabel(Widget w, const std::string &text, size_t wrap) {
    Text s(wrap ? wrapText(text, columns(wrap)) : text);
    XtVaSetValues(w, XmNlabelString, s.s, nullptr);
}
void setTone(Widget w, Tone tone) {
    if (!gTones.count(w)) XtAddCallback(w, XmNdestroyCallback, [](Widget x, XtPointer, XtPointer) { gTones.erase(x); }, nullptr);
    gTones[w] = tone;
    XtVaSetValues(w, XmNforeground, tonePixel(tone), nullptr);
}
Widget button(Widget parent, const std::string &text, Action fn) {
    Text s(plain(text));
    Widget w = make(xmPushButtonWidgetClass, parent, Args()(XmNlabelString, s.s)(XmNmarginWidth, 6)(XmNmarginHeight, 2));
    if (fn) on(w, XmNactivateCallback, [fn](XtPointer) { fn(); });
    return w;
}
Widget toggle(Widget parent, const std::string &text, bool set, Action changed, bool radio) {
    Text s(plain(text));
    Widget w = make(xmToggleButtonWidgetClass, parent, Args()(XmNlabelString, s.s)(XmNset, set ? XmSET : XmUNSET)(XmNalignment, XmALIGNMENT_BEGINNING)
                    (XmNindicatorType, radio ? XmONE_OF_MANY : XmN_OF_MANY));
    if (changed) on(w, XmNvalueChangedCallback, [changed](XtPointer) { changed(); });
    return w;
}
bool isSet(Widget w) { return XmToggleButtonGetState(w); }
void setToggle(Widget w, bool set) { XmToggleButtonSetState(w, set, False); }
Widget textField(Widget parent, const std::string &value, int columns) {
    return make(xmTextFieldWidgetClass, parent, Args()(XmNvalue, value.c_str())(XmNcolumns, columns));
}
Widget textArea(Widget parent, const std::string &value, int rows, bool editable, bool mono) {
    Args a;
    // The terminal font of MaXX has the letters of Western Europe only.
    bool lacks = false;
    for (size_t i = 0; mono && gScreenFont && gCodeHas && i < value.size();) {
        FcChar32 c = 0;
        int n = FcUtf8ToUcs4(reinterpret_cast<const FcChar8 *>(&value[i]), &c, int(value.size() - i));
        if (n > 0 && c > 126 && !FcCharSetHasChar(gCodeHas, c)) { lacks = true; break; }
        i += size_t(std::max(1, n));
    }
    XmFontList f = fontList(mono && !lacks ? Font::Mono : Font::Body);
    a(XmNfontList, f)(XmNrenderTable, f)(XmNeditMode, XmMULTI_LINE_EDIT)(XmNrows, rows)(XmNcolumns, 40)(XmNvalue, value.c_str())(XmNeditable, editable)
        (XmNcursorPositionVisible, editable)(XmNwordWrap, !mono)(XmNscrollHorizontal, mono);
    Widget w = XmCreateScrolledText(parent, const_cast<char *>("text"), a.list.data(), Cardinal(a.list.size()));
    if (!editable) { // Enter is for the default button of the dialog then
        static XtTranslations keys = XtParseTranslationTable("<Key>Return: activate()\n<Key>KP_Enter: activate()\n<Key>osfActivate: activate()");
        XtOverrideTranslations(w, keys);
    }
    XtManageChild(w);
    return w;
}
std::string textOf(Widget w) {
    char *p = XmTextGetString(w);
    std::string s = p ? p : "";
    XtFree(p);
    return s;
}
void setText(Widget w, const std::string &text) { XmTextSetString(w, const_cast<char *>(text.c_str())); }
void appendText(Widget w, const std::string &text) {
    XmTextInsert(w, XmTextGetLastPosition(w), const_cast<char *>(text.c_str()));
    XmTextShowPosition(w, XmTextGetLastPosition(w));
}
void enable(Widget w, bool enabled) { if (w) XtSetSensitive(w, enabled); }
void show(Widget w, bool shown) { if (shown) XtManageChild(w); else XtUnmanageChild(w); }
void focus(Widget w) { XmProcessTraversal(w, XmTRAVERSE_CURRENT); }
Widget separator(Widget parent) { return make(xmSeparatorWidgetClass, parent); }
Widget frame(Widget parent, const std::string &title, Widget *inside) {
    Widget f = make(xmFrameWidgetClass, parent, Args()(XmNmarginWidth, 8)(XmNmarginHeight, 6));
    Text s(title);
    make(xmLabelWidgetClass, f, Args()(XmNlabelString, s.s)(XmNframeChildType, XmFRAME_TITLE_CHILD)(XmNchildVerticalAlignment, XmALIGNMENT_CENTER), Font::Bold);
    *inside = make(xmFormWidgetClass, f, Args()(XmNframeChildType, XmFRAME_WORKAREA_CHILD));
    return f;
}

Secret::Secret(Widget parent, int columns) : widget(textField(parent, "", columns)) {
    auto chars = characters_;
    on(widget, XmNmodifyVerifyCallback, [chars](XtPointer data) {
        auto v = static_cast<XmTextVerifyCallbackStruct *>(data);
        Strings added;
        if (v->text && v->text->ptr)
            for (int i = 0; i < v->text->length;) {
                int n = 1;
                while (i + n < v->text->length && (v->text->ptr[i + n] & 0xC0) == 0x80) ++n;
                added.emplace_back(v->text->ptr + i, size_t(n));
                i += n;
            }
        size_t from = std::min(size_t(std::max<XmTextPosition>(0, v->startPos)), chars->size()), to = std::clamp(size_t(std::max<XmTextPosition>(0, v->endPos)), from, chars->size());
        chars->erase(chars->begin() + long(from), chars->begin() + long(to));
        chars->insert(chars->begin() + long(from), added.begin(), added.end());
        if (!added.empty()) {
            // Never more bytes than what was typed, so it fits.
            memset(v->text->ptr, '*', added.size());
            v->text->length = int(added.size());
            v->text->ptr[added.size()] = 0;
        }
    });
}
std::string Secret::text() const { return join(*characters_, ""); }
void Secret::clear() {
    setText(widget, "");
    characters_->clear();
}

Combo::Combo(Widget parent, Options options, const std::string &value) : state_(std::make_shared<State>()) {
    widget = make(xmComboBoxWidgetClass, parent, Args()(XmNcomboBoxType, XmDROP_DOWN_COMBO_BOX)(XmNcolumns, 24)
                  (XmNmarginHeight, 1)(XmNmarginWidth, 1)(XmNpositionMode, XmZERO_BASED));
    fontAll(widget);
    // The recessed field with an arrow, but only to choose from: a click anywhere opens the list.
    Widget field;
    XtVaGetValues(widget, XmNtextField, &field, nullptr);
    XtVaSetValues(field, XmNeditable, False, XmNcursorPositionVisible, False, nullptr);
    XtOverrideTranslations(field, XtParseTranslationTable("<Btn1Down>: CBDropDownList()\n<Btn1Motion>:\n<Btn1Up>:\n<Key>space: CBDropDownList()"));
    auto s = state_;
    on(widget, XmNselectionCallback, [s](XtPointer data) {
        auto c = static_cast<XmComboBoxCallbackStruct *>(data);
        if (!s->filling && s->changed && (!c->event || c->event->type != MotionNotify)) s->changed();
    });
    setOptions(std::move(options), value);
}
void Combo::setOptions(Options options, const std::string &value) {
    if (!value.empty() && std::none_of(options.begin(), options.end(), [&](auto &o) { return o.first == value; })) options.emplace_back(value, value);
    state_->filling = true;
    state_->options = std::move(options);
    std::vector<XmString> items;
    for (auto &o : state_->options) items.push_back(compound(o.second.empty() ? " " : o.second));
    XtVaSetValues(widget, XmNitems, items.data(), XmNitemCount, int(items.size()), XmNvisibleItemCount, std::clamp(int(items.size()), 1, 12), nullptr);
    for (auto s : items) XmStringFree(s);
    state_->filling = false;
    setValue(value);
}
std::string Combo::value() const {
    int at = -1;
    XtVaGetValues(widget, XmNselectedPosition, &at, nullptr);
    return at >= 0 && at < int(state_->options.size()) ? state_->options[size_t(at)].first : "";
}
void Combo::setValue(const std::string &value) {
    state_->filling = true;
    int at = 0;
    for (size_t i = 0; i < state_->options.size(); ++i) if (state_->options[i].first == value) at = int(i);
    if (!state_->options.empty()) XtVaSetValues(widget, XmNselectedPosition, at, nullptr);
    state_->filling = false;
}
void Combo::onChange(Action fn) { state_->changed = std::move(fn); }

// The percent-done indicator of the SGI guidelines: a scale that only shows its value. The number is in the text above it.
ProgressBar::ProgressBar(Widget parent) {
    widget = make(xmScaleWidgetClass, parent, Args()(XmNorientation, XmHORIZONTAL)(XmNminimum, 0)(XmNmaximum, 100)(XmNvalue, 0)(XmNeditable, False)(XmNtraversalOn, False)
        (XmNslidingMode, XmTHERMOMETER)(XmNsliderVisual, XmFOREGROUND_COLOR)(XmNshowValue, XmNONE)(XmNscaleHeight, 22)(XmNheight, 22)(XmNhighlightThickness, 0)(XmNforeground, gPalette.selection)(XmNtroughColor, gPalette.window));
}
void ProgressBar::set(int percent) {
    if (percent == *percent_) return;
    *percent_ = percent;
    XmScaleSetValue(widget, std::clamp(percent, 0, 100));
}

// ---------------------------------------------------------------- Layout
Box Box::row(Widget parent, int spacing) { return Box(make(xmFormWidgetClass, parent), false, spacing); }
Box Box::column(Widget parent, int spacing) { return Box(make(xmFormWidgetClass, parent), true, spacing); }
Widget Box::add(Widget w, bool stretch) {
    children_.emplace_back(w, stretch);
    return w;
}
void Box::done() {
    const char *startSide = vertical_ ? XmNtopAttachment : XmNleftAttachment, *startWidget = vertical_ ? XmNtopWidget : XmNleftWidget, *startOffset = vertical_ ? XmNtopOffset : XmNleftOffset;
    const char *endSide = vertical_ ? XmNbottomAttachment : XmNrightAttachment, *endWidget = vertical_ ? XmNbottomWidget : XmNrightWidget, *endOffset = vertical_ ? XmNbottomOffset : XmNrightOffset;
    const char *a = vertical_ ? XmNleftAttachment : XmNtopAttachment, *b = vertical_ ? XmNrightAttachment : XmNbottomAttachment;
    const char *aOffset = vertical_ ? XmNleftOffset : XmNtopOffset, *bOffset = vertical_ ? XmNrightOffset : XmNbottomOffset;
    size_t stretch = children_.size();
    for (size_t i = 0; i < children_.size(); ++i) if (children_[i].second) stretch = i;
    auto attach = [&](size_t i, bool start) {
        bool edge = start ? i == 0 : i + 1 == children_.size();
        Widget w = children_[i].first;
        XtVaSetValues(w, start ? startSide : endSide, edge ? XmATTACH_FORM : XmATTACH_WIDGET, start ? startOffset : endOffset, edge ? margin_ : spacing_, nullptr);
        // A form ties a new child to its start; without this, what hangs on the end would stretch over the rest.
        if (!start) XtVaSetValues(w, startSide, XmATTACH_NONE, nullptr);
        if (!edge) XtVaSetValues(w, start ? startWidget : endWidget, children_[start ? i - 1 : i + 1].first, nullptr);
    };
    // Backwards for the ones after the stretching widget, so nothing is attached in a circle.
    for (size_t i = children_.size(); i-- > stretch;) attach(i, false);
    for (size_t i = 0; i < children_.size() && i <= stretch; ++i) attach(i, true);
    for (auto &c : children_) XtVaSetValues(c.first, a, XmATTACH_FORM, aOffset, margin_, b, XmATTACH_FORM, bOffset, margin_, nullptr);
    if (vertical_ && stretch == children_.size() && !children_.empty()) XtVaSetValues(children_.back().first, endSide, XmATTACH_NONE, nullptr);
}
Widget spacer(Widget parent) { return make(xmLabelWidgetClass, parent, Args()(XmNlabelString, Text(" ").s)); }
Widget buttonRow(Widget parent, const std::vector<std::pair<std::string, Action>> &buttons, std::vector<Widget> *made) {
    Box row = Box::row(parent);
    for (auto &[text, fn] : buttons) {
        Widget b = row.add(button(row.form, text, fn));
        if (made) made->push_back(b);
    }
    row.add(spacer(row.form), true);
    row.done();
    return row.form;
}
Widget scrolledForm(Widget parent, Widget *inside, int width, int height) {
    Args a;
    a(XmNscrollingPolicy, XmAUTOMATIC)(XmNwidth, scaled(width))(XmNheight, scaled(height))(XmNshadowThickness, 0);
    Widget s = XtCreateManagedWidget("scroll", xmScrolledWindowWidgetClass, parent, a.list.data(), Cardinal(a.list.size()));
    Widget form = *inside = make(xmFormWidgetClass, s, Args()(XmNresizePolicy, XmRESIZE_ANY));
    auto fit = [form](Widget clip) {
        Dimension w;
        XtVaGetValues(clip, XmNwidth, &w, nullptr);
        if (w > 40) XtVaSetValues(form, XmNwidth, Dimension(w - 4), nullptr);
    };
    Widget clip = nullptr;
    XtVaGetValues(s, XmNclipWindow, &clip, nullptr);
    if (clip) {
        auto f = new std::function<void()>([fit, clip] { fit(clip); });
        XtAddEventHandler(clip, StructureNotifyMask, False, [](Widget, XtPointer p, XEvent *e, Boolean *) { if (e->type == ConfigureNotify || e->type == MapNotify) (*static_cast<std::function<void()> *>(p))(); }, f);
        XtAddCallback(clip, XmNdestroyCallback, [](Widget, XtPointer p, XtPointer) { delete static_cast<std::function<void()> *>(p); }, f);
    }
    return s;
}
Tabs::Tabs(Widget parent) : widget(make(xmTabStackWidgetClass, parent, Args()(XmNtabSelectColor, gPalette.surface)(XmNuniformTabSize, False)(XmNtabMarginWidth, 2)(XmNtabMarginHeight, 1)(XmNtabLabelSpacing, 0))) {}
Widget Tabs::page(const std::string &title) {
    return make(xmFormWidgetClass, widget, Args()(XmNtabLabelString, Text(plain(title)).s)(XmNmarginWidth, 4)(XmNmarginHeight, 4));
}

// ---------------------------------------------------------------- Fields
Fields::Fields(Widget parent, int split, bool compact) : box_(Box::column(parent, compact ? 0 : 5)), split_(split), compact_(compact) {}
void Fields::line(const std::string &name, Kind kind, const std::string &text, const std::string &hint, const std::function<Widget(Widget, Item &)> &create) {
    Widget row = make(xmFormWidgetClass, box_.form);
    Item item{kind, text, nullptr, nullptr, {}, {}};
    Widget w = create(row, item);
    if (!item.widget) item.widget = w;
    XtVaSetValues(w, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, split_, XmNrightAttachment, XmATTACH_FORM, nullptr);
    if (kind != Kind::Check || !text.empty())
        if (kind != Kind::Check) {
            std::string caption = plain(text), language = currentLanguage();
            if (!caption.empty() && !caption.ends_with(":") && !caption.ends_with("?") && !caption.ends_with("：")) caption += language.starts_with("zh") ? "：" : language.starts_with("fr") ? "\u00a0:" : ":";
            size_t wide = columns(size_t(split_) * 9 / 10), longest = 0;
            std::istringstream words(caption);
            for (std::string w; words >> w;) longest = std::max(longest, size_t(std::count_if(w.begin(), w.end(), [](char c) { return (c & 0xC0) != 0x80; })));
            item.caption = label(row, wrapText(caption, std::max(wide, std::min(longest, wide * 5 / 4))), Font::Bold);
            XtVaSetValues(item.caption, XmNtopAttachment, XmATTACH_FORM, XmNtopOffset, compact_ ? 2 : 5, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, split_, XmNrightOffset, 8, nullptr);
        }
    if (!hint.empty()) {
        Widget h = label(row, hint, Font::Body, Tone::Muted, size_t(100 - split_));
        XtVaSetValues(h, XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, w, XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, split_, nullptr);
    }
    box_.add(row);
    if (!name.empty()) items_[name] = item;
}
Fields &Fields::text(const std::string &name, const std::string &label, const std::string &value, const std::string &hint) {
    line(name, Kind::Text, label, hint, [&](Widget row, Item &) { return textField(row, value); });
    return *this;
}
Fields &Fields::secret(const std::string &name, const std::string &label) {
    line(name, Kind::Secret, label, {}, [&](Widget row, Item &i) { i.secret = std::make_shared<Secret>(row); return i.secret->widget; });
    return *this;
}
Fields &Fields::number(const std::string &name, const std::string &label, const Json &value, const std::string &hint) {
    line(name, Kind::Number, label, hint, [&](Widget row, Item &) { return textField(row, value.text(), 10); });
    return *this;
}
Fields &Fields::multiline(const std::string &name, const std::string &text, const std::string &value, int rows, bool stretch, bool mono, bool editable) {
    if (!text.empty()) box_.add(label(box_.form, plain(text), Font::Body, Tone::Normal, 90));
    Item item{Kind::Multiline, text, textArea(box_.form, value, rows, editable, mono), nullptr, {}, {}};
    box_.add(XtParent(item.widget), stretch);
    items_[name] = item;
    return *this;
}
Fields &Fields::check(const std::string &name, const std::string &label, bool value, const std::string &hint) {
    line(name, Kind::Check, label, hint, [&](Widget row, Item &) { return toggle(row, wrapText(plain(label), size_t(100 - split_)), value); });
    return *this;
}
Fields &Fields::choice(const std::string &name, const std::string &label, Options options, const std::string &value, const std::string &hint) {
    line(name, Kind::Choice, label, hint, [&](Widget row, Item &i) { i.combo = Combo(row, options, value); return i.combo.widget; });
    return *this;
}
Fields &Fields::date(const std::string &name, const std::string &label, const std::string &iso) {
    line(name, Kind::Date, label, tr("Motif", "DateHint"), [&](Widget row, Item &) { return textField(row, formatDate(iso), 18); });
    return *this;
}
Fields &Fields::info(const std::string &label, const std::string &value, Tone tone) {
    line({}, Kind::Text, label, {}, [&](Widget row, Item &) {
        if (value.find('\n') != std::string::npos || value.size() > 200) {
            Widget t = ui::label(row, value, Font::Body, tone, size_t(100 - split_));
            return t;
        }
        Widget t = make(xmTextFieldWidgetClass, row, Args()(XmNvalue, value.c_str())(XmNeditable, False)(XmNcursorPositionVisible, False)(XmNshadowThickness, 0)(XmNbackground, gPalette.surface)(XmNforeground, tonePixel(tone))
                        (XmNmarginHeight, 3)(XmNverifyBell, False));
        return t;
    });
    return *this;
}
Fields &Fields::note(const std::string &text, Tone tone, size_t wrap) {
    box_.add(label(box_.form, text, Font::Body, tone, wrap));
    return *this;
}
Fields &Fields::heading(const std::string &text) {
    box_.add(label(box_.form, plain(text), Font::Heading));
    return *this;
}
Fields &Fields::custom(const std::string &label, const std::function<Widget(Widget)> &create) {
    line({}, Kind::Text, label, {}, [&](Widget row, Item &) { return create(row); });
    return *this;
}
Fields &Fields::wide(Widget w, bool stretch) { box_.add(w, stretch); return *this; }
const Fields::Item &Fields::item(const std::string &name) const { return items_.at(name); }
Widget Fields::input(const std::string &name) const { return item(name).widget; }
bool Fields::checked(const std::string &name) const { return isSet(item(name).widget); }
Json Fields::value(const std::string &name) const {
    const Item &i = item(name);
    switch (i.kind) {
    case Kind::Check: return Json(isSet(i.widget));
    case Kind::Choice: return Json::orNull(i.combo.value());
    case Kind::Secret: return Json::orNull(i.secret->text());
    case Kind::Multiline: { auto t = textOf(i.widget); return trim(t).empty() ? Json() : Json(t); }
    case Kind::Number: {
        auto t = trim(textOf(i.widget));
        if (t.empty()) return {};
        auto n = parseInteger(t);
        if (!n || *n > INT32_MAX || *n < INT32_MIN) throw std::runtime_error(trf("FieldsPanel", "EnterWholeNumber.Message", plain(i.label)));
        return Json(*n);
    }
    case Kind::Date: {
        auto t = trim(textOf(i.widget));
        if (t.empty()) return {};
        auto d = parseLocalDate(t);
        if (!d) throw std::runtime_error(trf("Motif", "BadDate", plain(i.label)));
        return Json(isoUtc(*d));
    }
    default: return Json::orNull(trim(textOf(i.widget)));
    }
}
void Fields::set(const std::string &name, const std::string &value) {
    const Item &i = item(name);
    if (i.kind == Kind::Choice) { Combo c = i.combo; c.setValue(value); }
    else if (i.kind == Kind::Check) setToggle(i.widget, value == "true");
    else setText(i.widget, value);
}
void Fields::setEnabled(const std::string &name, bool enabled) {
    enable(item(name).widget, enabled);
    if (item(name).caption) enable(item(name).caption, enabled);
}
void Fields::setOptions(const std::string &name, Options options, const std::string &value) { Combo c = item(name).combo; c.setOptions(std::move(options), value); }
void Fields::onChange(const std::string &name, Action fn) {
    const Item &i = item(name);
    if (i.kind == Kind::Choice) { Combo c = i.combo; c.onChange(fn); }
    else on(i.widget, XmNvalueChangedCallback, [fn](XtPointer) { fn(); });
}

// ---------------------------------------------------------------- Table
struct Table::State {
    Widget area, vbar, hbar;
    std::vector<Column> columns;
    std::vector<int> widths;
    std::vector<Row> rows; // in the order shown
    std::vector<bool> chosen;
    std::string empty;
    bool multiple, checks;
    int sortColumn = -1;
    bool descending = false;
    int topRow = 0, left = 0, cursor = -1, anchor = -1, dragging = -1, dragStart = 0, dragWidth = 0;
    XftFont *font = nullptr, *bold = nullptr, *other = nullptr;
    XftDraw *draw = nullptr;
    Pixmap buffer = 0;
    int width = 0, height = 0, lastRow = -1;
    Time lastClick = 0;
    GC gc = nullptr;
    bool focused = false, dead = false;

    int line() const { return font->ascent + font->descent + 5; }
    int header() const { return plain ? 0 : line() + 4; } // a table without titles has no header
    bool plain = false;
    int checkWidth() const { return checks ? line() + 4 : 0; }
    int visible() const { return std::max(1, (height - header()) / line()); }
    int total() const { int w = checkWidth(); for (int c : widths) w += c; return w; }
    XftColor color(Pixel p) {
        XColor c = colorOf(p);
        return {p, {c.red, c.green, c.blue, 0xFFFF}};
    }
    int measure(XftFont *f, const std::string &s) {
        int wide = 0;
        for (auto &run : runsOf(s)) {
            XGlyphInfo g;
            XftTextExtentsUtf8(dpy(), run.other ? other : f, reinterpret_cast<const FcChar8 *>(run.text.data()), int(run.text.size()), &g);
            wide += g.xOff;
        }
        return wide;
    }
    void cell(XftFont *f, const std::string &full, int x, int y, int w, bool right, XftColor &c) {
        std::string s = full.substr(0, full.find('\n'));
        int text = measure(f, s);
        if (text > w) {
            while (!s.empty() && measure(f, s + "…") > w) { while (!s.empty() && (s.back() & 0xC0) == 0x80) s.pop_back(); if (!s.empty()) s.pop_back(); }
            s += "…";
        } else if (right) x += w - text;
        for (auto &run : runsOf(s)) {
            XftDrawStringUtf8(draw, &c, run.other ? other : f, x, y + f->ascent + 2, reinterpret_cast<const FcChar8 *>(run.text.data()), int(run.text.size()));
            x += measure(f, run.text);
        }
    }
    void rect(Pixel p, int x, int y, int w, int h) {
        XSetForeground(dpy(), gc, p);
        if (w > 0 && h > 0) XFillRectangle(dpy(), buffer, gc, x, y, unsigned(w), unsigned(h));
    }
    void redraw() {
        if (dead || !XtIsRealized(area)) return;
        Dimension w, h;
        XtVaGetValues(area, XmNwidth, &w, XmNheight, &h, nullptr);
        if (!buffer || w != width || h != height) {
            if (draw) XftDrawDestroy(draw);
            if (buffer) XFreePixmap(dpy(), buffer);
            width = w;
            height = h;
            Screen *screen = XtScreen(area);
            buffer = XCreatePixmap(dpy(), XtWindow(area), w, h, unsigned(DefaultDepthOfScreen(screen)));
            draw = XftDrawCreate(dpy(), buffer, DefaultVisualOfScreen(screen), DefaultColormapOfScreen(screen));
            if (!gc) gc = XCreateGC(dpy(), buffer, 0, nullptr);
            bars();
        }
        const Palette &p = gPalette;
        rect(p.window, 0, 0, width, height);
        int lh = line(), y = header();
        XftColor normal = color(p.windowText), head = color(p.text), inverse = color(isDark(p.selection) ? WhitePixelOfScreen(XtScreen(area)) : BlackPixelOfScreen(XtScreen(area)));
        std::map<Tone, XftColor> tones;
        for (int i = topRow; i < int(rows.size()) && y < height; ++i, y += lh) {
            bool on = chosen[size_t(i)];
            if (on) rect(p.selection, 0, y, width, lh);
            const Row &r = rows[size_t(i)];
            if (!tones.count(r.tone)) {
                // The tones are made for the surface; on another kind of background take the text color.
                bool fits = isDark(p.window) == isDark(p.surface);
                tones[r.tone] = r.tone == Tone::Normal || !fits ? normal : color(tonePixel(r.tone));
            }
            XftColor &c = on ? inverse : tones[r.tone];
            int x = -left;
            if (checks) {
                int size = lh - 8;
                XSetForeground(dpy(), gc, on ? inverse.pixel : p.windowText);
                XDrawRectangle(dpy(), buffer, gc, x + 5, y + 4, unsigned(size), unsigned(size));
                if (r.checked)
                    for (int d = 0; d < 2; ++d) {
                        XDrawLine(dpy(), buffer, gc, x + 7, y + 4 + size / 2 + d, x + 5 + size / 3 + 1, y + 1 + size + d);
                        XDrawLine(dpy(), buffer, gc, x + 5 + size / 3 + 1, y + 1 + size + d, x + 3 + size, y + 6 + d);
                    }
                x += checkWidth();
            }
            for (size_t k = 0; k < widths.size(); ++k) {
                if (k < r.cells.size() && x + widths[k] > 0 && x < width) cell(font, r.cells[k], x + 6, y, widths[k] - 12, columns[k].right, c);
                x += widths[k];
            }
            if (i == cursor && focused) {
                XSetForeground(dpy(), gc, p.muted);
                XSetLineAttributes(dpy(), gc, 1, LineOnOffDash, CapButt, JoinMiter);
                XDrawRectangle(dpy(), buffer, gc, 1, y, unsigned(width - 3), unsigned(lh - 1));
                XSetLineAttributes(dpy(), gc, 0, LineSolid, CapButt, JoinMiter);
            }
        }
        if (rows.empty() && !empty.empty()) {
            int at = header() + lh;
            for (auto &s : splitList(wrapText(empty, size_t(std::max(20, width / 9))), "\n")) { cell(font, s, 12, at, width - 24, false, normal); at += lh; }
        }
        if (plain) { show(); return; }
        // Header, drawn last so that it covers what is under it
        rect(p.surface, 0, 0, width, header());
        int x = -left + checkWidth();
        for (size_t k = 0; k < widths.size(); ++k) {
            std::string title = columns[k].title;
            if (int(k) == sortColumn) title += descending ? " ▼" : " ▲";
            cell(bold, title, x + 6, 2, widths[k] - 12, columns[k].right, head);
            x += widths[k];
            rect(p.line, x - 1, 3, 1, header() - 6);
        }
        rect(p.line, 0, header() - 1, width, 1);
        show();
    }
    void show() { if (buffer) XCopyArea(dpy(), buffer, XtWindow(area), gc, 0, 0, unsigned(width), unsigned(height), 0, 0); }
    void bars() {
        int page = visible(), count = std::max(int(rows.size()), page);
        topRow = std::clamp(topRow, 0, count - page);
        XtVaSetValues(vbar, XmNvalue, 0, XmNsliderSize, 1, XmNmaximum, count, XmNsliderSize, page, XmNvalue, topRow, XmNpageIncrement, std::max(1, page - 1), nullptr);
        int all = std::max(total(), std::max(1, width));
        left = std::clamp(left, 0, all - std::max(1, width));
        XtVaSetValues(hbar, XmNvalue, 0, XmNsliderSize, 1, XmNmaximum, all, XmNsliderSize, std::max(1, width), XmNvalue, left, XmNincrement, 20, XmNpageIncrement, std::max(1, width / 2), nullptr);
    }
    void sort() {
        if (sortColumn < 0) return;
        std::vector<size_t> order(rows.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        auto less = [&](size_t a, size_t b) {
            const Row &x = rows[a], &y = rows[b];
            auto n = x.numbers.find(sortColumn), m = y.numbers.find(sortColumn);
            if (n != x.numbers.end() && m != y.numbers.end()) return n->second < m->second;
            static const std::string none;
            const std::string &s = size_t(sortColumn) < x.cells.size() ? x.cells[size_t(sortColumn)] : none, &t = size_t(sortColumn) < y.cells.size() ? y.cells[size_t(sortColumn)] : none;
            auto p = parseInteger(s), q = parseInteger(t);
            if (p && q) return *p < *q;
            return strcoll(s.c_str(), t.c_str()) < 0;
        };
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return descending ? less(b, a) : less(a, b); });
        std::vector<Row> sorted;
        std::vector<bool> picks;
        int at = -1;
        for (size_t i : order) {
            if (int(i) == cursor) at = int(sorted.size());
            sorted.push_back(std::move(rows[i]));
            picks.push_back(chosen[i]);
        }
        rows = std::move(sorted);
        chosen = std::move(picks);
        cursor = anchor = at;
    }
    void reveal() {
        if (cursor < 0) return;
        if (cursor < topRow) topRow = cursor;
        else if (cursor >= topRow + visible()) topRow = cursor - visible() + 1;
        bars();
    }
};

Table::Table(Widget parent, std::vector<Column> columns, bool multiple, bool checks) : s_(std::make_shared<State>()) {
    auto s = s_;
    s->columns = std::move(columns);
    s->multiple = multiple;
    s->checks = checks;
    s->plain = std::all_of(s->columns.begin(), s->columns.end(), [](auto &c) { return c.title.empty(); });
    FontSpec f = fontSpec(Font::Body);
    auto open = [&f](int weight, const std::string &family) { return XftFontOpen(dpy(), DefaultScreen(dpy()), XFT_FAMILY, XftTypeString, family.c_str(), XFT_SIZE, XftTypeDouble, double(f.size), XFT_WEIGHT, XftTypeInteger, weight, nullptr); };
    s->font = open(FC_WEIGHT_REGULAR, f.family);
    s->other = open(FC_WEIGHT_REGULAR, gOtherFamily);
    s->bold = open(XFT_WEIGHT_BOLD, f.family);
    int em = std::max(6, s->measure(s->font, "0"));
    for (auto &c : s->columns) s->widths.push_back(std::max(c.width * em, s->measure(s->bold, c.title + " ▲")) + 14);
    widget = make(xmFormWidgetClass, parent, Args()(XmNshadowThickness, 2)(XmNshadowType, XmSHADOW_IN));
    s->vbar = make(xmScrollBarWidgetClass, widget, Args()(XmNorientation, XmVERTICAL)(XmNtopAttachment, XmATTACH_FORM)(XmNrightAttachment, XmATTACH_FORM)(XmNbottomAttachment, XmATTACH_FORM)(XmNtraversalOn, False)(XmNtopOffset, 2)(XmNrightOffset, 2)(XmNbottomOffset, 2));
    s->hbar = make(xmScrollBarWidgetClass, widget, Args()(XmNorientation, XmHORIZONTAL)(XmNleftAttachment, XmATTACH_FORM)(XmNbottomAttachment, XmATTACH_FORM)(XmNrightAttachment, XmATTACH_WIDGET)(XmNrightWidget, s->vbar)(XmNtraversalOn, False)(XmNleftOffset, 2)(XmNbottomOffset, 2));
    if (s->plain) { XtUnmanageChild(s->hbar); }
    s->area = make(xmDrawingAreaWidgetClass, widget, Args()(XmNtopAttachment, XmATTACH_FORM)(XmNleftAttachment, XmATTACH_FORM)(XmNrightAttachment, XmATTACH_WIDGET)(XmNrightWidget, s->vbar)(XmNbottomAttachment, XmATTACH_WIDGET)(XmNbottomWidget, s->hbar)
                   (XmNwidth, std::min(900, s->total()))(XmNheight, s->header() + 8 * s->line())(XmNnavigationType, XmTAB_GROUP)(XmNtopOffset, 2)(XmNleftOffset, 2));
    if (s->plain) XtVaSetValues(s->area, XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 2, nullptr);
    on(s->area, XmNdestroyCallback, [s](XtPointer) {
        s->dead = true;
        if (s->draw) XftDrawDestroy(s->draw);
        if (s->buffer) XFreePixmap(dpy(), s->buffer);
        if (s->gc) XFreeGC(dpy(), s->gc);
        XftFontClose(dpy(), s->font);
        XftFontClose(dpy(), s->bold);
        XftFontClose(dpy(), s->other);
    });
    on(s->area, XmNexposeCallback, [s](XtPointer) { if (s->buffer) s->show(); else s->redraw(); });
    on(s->area, XmNresizeCallback, [s](XtPointer) { s->redraw(); });
    auto vertical = [s](XtPointer d) { s->topRow = static_cast<XmScrollBarCallbackStruct *>(d)->value; s->redraw(); };
    auto horizontal = [s](XtPointer d) { s->left = static_cast<XmScrollBarCallbackStruct *>(d)->value; s->redraw(); };
    on(s->vbar, XmNvalueChangedCallback, vertical);
    on(s->vbar, XmNdragCallback, vertical);
    on(s->hbar, XmNvalueChangedCallback, horizontal);
    on(s->hbar, XmNdragCallback, horizontal);
    XtAddEventHandler(s->area, FocusChangeMask, False, [](Widget, XtPointer p, XEvent *e, Boolean *) {
        auto t = static_cast<State *>(p);
        t->focused = e->type == FocusIn;
        t->redraw();
    }, s.get());

    on(s->area, XmNinputCallback, [this, s](XtPointer data) {
        XEvent *e = static_cast<XmDrawingAreaCallbackStruct *>(data)->event;
        int count = int(s->rows.size());
        auto toggleCheck = [&](int i) {
            bool value = !s->rows[size_t(i)].checked;
            for (int k = 0; k < count; ++k) if (k == i || (s->chosen[size_t(i)] && s->chosen[size_t(k)])) s->rows[size_t(k)].checked = value;
            s->redraw();
            if (onCheck) onCheck();
        };
        auto pick = [&](int i, bool range, bool add) {
            if (!s->multiple) range = add = false;
            if (range && s->anchor >= 0) {
                if (!add) std::fill(s->chosen.begin(), s->chosen.end(), false);
                for (int k = std::min(i, s->anchor); k <= std::max(i, s->anchor); ++k) s->chosen[size_t(k)] = true;
            } else {
                bool value = !add || !s->chosen[size_t(i)];
                if (!add) std::fill(s->chosen.begin(), s->chosen.end(), false);
                s->chosen[size_t(i)] = value;
                s->anchor = i;
            }
            s->cursor = i;
            s->reveal();
            s->redraw();
            if (onSelect) onSelect();
        };
        if (e->type == ButtonPress) {
            XButtonEvent &b = e->xbutton;
            if (b.button == 4 || b.button == 5) { s->topRow += b.button == 4 ? -3 : 3; s->bars(); s->redraw(); return; }
            XmProcessTraversal(s->area, XmTRAVERSE_CURRENT);
            if (b.y < s->header()) {
                if (b.button != 1) return;
                int x = -s->left + s->checkWidth();
                for (size_t k = 0; k < s->widths.size(); ++k) {
                    x += s->widths[k];
                    if (abs(b.x - x) < 5) { s->dragging = int(k); s->dragStart = b.x; s->dragWidth = s->widths[k]; return; }
                    if (b.x < x) {
                        s->descending = s->sortColumn == int(k) && !s->descending;
                        s->sortColumn = int(k);
                        s->sort();
                        s->redraw();
                        return;
                    }
                }
                return;
            }
            int i = s->topRow + (b.y - s->header()) / s->line();
            if (i >= count) {
                std::fill(s->chosen.begin(), s->chosen.end(), false);
                s->redraw();
                if (onSelect) onSelect();
                if (b.button == 3 && onMenu) onMenu(e);
                return;
            }
            if (b.button == 3) {
                if (!s->chosen[size_t(i)]) pick(i, false, false);
                if (onMenu) onMenu(e);
            } else if (b.button == 1) {
                if (s->checks && b.x < s->checkWidth() - s->left) { s->cursor = i; toggleCheck(i); return; }
                bool twice = i == s->lastRow && b.time - s->lastClick < Time(XtGetMultiClickTime(dpy())) + 150;
                s->lastClick = twice ? 0 : b.time;
                s->lastRow = i;
                if (twice) { if (s->checks) toggleCheck(i); else if (onActivate) onActivate(); return; }
                pick(i, b.state & ShiftMask, b.state & ControlMask);
            }
        } else if (e->type == ButtonRelease) s->dragging = -1;
        else if (e->type == KeyPress) {
            KeySym key;
            char text[8];
            XLookupString(&e->xkey, text, sizeof text, &key, nullptr);
            bool shift = e->xkey.state & ShiftMask, control = e->xkey.state & ControlMask;
            int to = s->cursor;
            switch (key) {
            case XK_Up: case XK_KP_Up: --to; break;
            case XK_Down: case XK_KP_Down: ++to; break;
            case XK_Prior: case XK_KP_Prior: to -= s->visible(); break;
            case XK_Next: case XK_KP_Next: to += s->visible(); break;
            case XK_Home: case XK_KP_Home: to = 0; break;
            case XK_End: case XK_KP_End: to = count - 1; break;
            case XK_Return: case XK_KP_Enter: if (onActivate && s->cursor >= 0) onActivate(); return;
            case XK_space:
                if (s->cursor >= 0) { if (s->checks) toggleCheck(s->cursor); else pick(s->cursor, false, control); }
                return;
            case XK_a:
                if (control && s->multiple) { std::fill(s->chosen.begin(), s->chosen.end(), true); s->redraw(); if (onSelect) onSelect(); }
                return;
            default: return;
            }
            if (count) pick(std::clamp(to, 0, count - 1), shift, false);
        }
    });
    XtAddEventHandler(s->area, ButtonMotionMask, False, [](Widget, XtPointer p, XEvent *e, Boolean *) {
        auto t = static_cast<State *>(p);
        if (t->dragging < 0) return;
        t->widths[size_t(t->dragging)] = std::max(24, t->dragWidth + e->xmotion.x - t->dragStart);
        t->bars();
        t->redraw();
    }, s.get());
}
Table::~Table() = default;
void Table::setRows(std::vector<Row> rows, const std::string &emptyText) {
    if (s_->dead) return;
    Strings before = selected();
    std::string at = s_->cursor >= 0 ? s_->rows[size_t(s_->cursor)].key : "";
    s_->rows = std::move(rows);
    s_->empty = emptyText;
    s_->chosen.assign(s_->rows.size(), false);
    s_->cursor = s_->anchor = -1;
    for (size_t i = 0; i < s_->rows.size(); ++i) {
        s_->chosen[i] = std::find(before.begin(), before.end(), s_->rows[i].key) != before.end();
        if (!at.empty() && s_->rows[i].key == at) s_->cursor = s_->anchor = int(i);
    }
    s_->sort();
    s_->bars();
    s_->redraw();
    if (onSelect) onSelect();
}
const std::vector<Row> &Table::rows() const { return s_->rows; }
Strings Table::selected() const {
    Strings out;
    for (size_t i = 0; i < s_->rows.size(); ++i) if (s_->chosen[i]) out.push_back(s_->rows[i].key);
    return out;
}
void Table::select(const Strings &keys) {
    for (size_t i = 0; i < s_->rows.size(); ++i) {
        s_->chosen[i] = std::find(keys.begin(), keys.end(), s_->rows[i].key) != keys.end();
        if (s_->chosen[i]) s_->cursor = s_->anchor = int(i);
    }
    s_->reveal();
    s_->redraw();
    if (onSelect) onSelect();
}
Strings Table::checkedKeys() const {
    Strings out;
    for (auto &r : s_->rows) if (r.checked) out.push_back(r.key);
    return out;
}
void Table::checkAll(bool checked) {
    for (auto &r : s_->rows) r.checked = checked;
    s_->redraw();
    if (onCheck) onCheck();
}
void Table::setChecked(const std::string &key, bool checked) {
    for (auto &r : s_->rows) if (r.key == key) r.checked = checked;
    s_->redraw();
}
void Table::setVisibleRows(int rows) { XtVaSetValues(s_->area, XmNheight, Dimension(s_->header() + rows * s_->line()), nullptr); }
void Table::scrollToEnd() {
    s_->topRow = int(s_->rows.size());
    s_->bars();
    s_->redraw();
}

// ---------------------------------------------------------------- Menus
Widget menuBar(Widget parent) {
    Args a;
    Widget w = XmCreateMenuBar(parent, const_cast<char *>("menuBar"), a.list.data(), 0);
    XtManageChild(w);
    return w;
}
namespace {
Args menuText(const Text &s) { return Args()(XmNlabelString, s.s)(XmNfontList, fontList(Font::Menu))(XmNrenderTable, fontList(Font::Menu)); }
} // namespace
Widget pulldown(Widget parent, const std::string &text) {
    Widget pane = XmCreatePulldownMenu(parent, const_cast<char *>("menu"), nullptr, 0);
    Text s(plain(text));
    Args a = menuText(s);
    a(XmNsubMenuId, pane);
    Widget c = XtCreateManagedWidget("cascade", xmCascadeButtonWidgetClass, parent, a.list.data(), Cardinal(a.list.size()));
    if (text == tr("MainForm", "HelpToolStripMenuItem.Text")) XtVaSetValues(parent, XmNmenuHelpWidget, c, nullptr);
    return pane;
}
Widget menuItem(Widget menu, const std::string &text, Action fn, const char *key) {
    Text s(plain(text)), k(key ? key : "");
    Args a = menuText(s);
    std::string translation;
    if (key) {
        translation = key;
        if (auto plus = translation.find('+'); plus != std::string::npos) translation = translation.substr(0, plus) + "<Key>" + lower(translation.substr(plus + 1));
        else translation = "<Key>" + translation;
        a(XmNaccelerator, translation.c_str())(XmNacceleratorText, k.s);
    }
    Widget w = XtCreateManagedWidget("item", xmPushButtonWidgetClass, menu, a.list.data(), Cardinal(a.list.size()));
    on(w, XmNactivateCallback, [fn](XtPointer) { fn(); });
    return w;
}
Widget menuToggle(Widget menu, const std::string &text, bool set, Action fn, bool radio) {
    Text s(plain(text));
    Args a = menuText(s);
    a(XmNset, set ? XmSET : XmUNSET)(XmNindicatorType, radio ? XmONE_OF_MANY : XmN_OF_MANY)(XmNvisibleWhenOff, True);
    Widget w = XtCreateManagedWidget("item", xmToggleButtonWidgetClass, menu, a.list.data(), Cardinal(a.list.size()));
    on(w, XmNvalueChangedCallback, [fn](XtPointer) { fn(); });
    return w;
}
void menuSeparator(Widget menu) { XtCreateManagedWidget("separator", xmSeparatorWidgetClass, menu, nullptr, 0); }
Widget popupMenu(Widget parent) {
    Args a;
    a(XmNpopupEnabled, False);
    return XmCreatePopupMenu(parent, const_cast<char *>("menu"), a.list.data(), Cardinal(a.list.size()));
}
void popup(Widget menu, XEvent *event) {
    paint(menu);
    XmMenuPosition(menu, &event->xbutton);
    XtManageChild(menu);
}

// ---------------------------------------------------------------- Dialogs
namespace {
std::vector<Widget> gDialogs; // open shells, the newest last
Widget dialogParent() { return gDialogs.empty() ? top : gDialogs.back(); }
void onClose(Widget shell, Action fn) {
    Atom del = XInternAtom(XtDisplay(shell), "WM_DELETE_WINDOW", False);
    auto f = new Action(std::move(fn));
    XmAddWMProtocolCallback(shell, del, [](Widget, XtPointer p, XtPointer) { auto copy = *static_cast<Action *>(p); copy(); }, f);
    XtAddCallback(shell, XmNdestroyCallback, [](Widget, XtPointer p, XtPointer) { delete static_cast<Action *>(p); }, f);
}
} // namespace
static Widget gGate = nullptr; // the shell of the one that guards the program
bool Dialog::anyOpen() { return !gDialogs.empty() && gDialogs.back() != gGate; }
void Dialog::guard(bool mayLeave) {
    gGate = XtParent(form);
    gate_ = true;
    mayLeave_ = mayLeave;
}
static bool menuOpen(Widget w) {
    if (XtIsShell(w) && XtIsSubclass(w, xmMenuShellWidgetClass) && XtIsRealized(w)) {
        XWindowAttributes a;
        if (XGetWindowAttributes(dpy(), XtWindow(w), &a) && a.map_state == IsViewable) return true;
    }
    if (!XtIsWidget(w)) return false;
    for (Cardinal i = 0; i < w->core.num_popups; ++i) if (menuOpen(w->core.popup_list[i])) return true;
    if (!XtIsComposite(w)) return false;
    WidgetList kids;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
    for (Cardinal i = 0; i < n; ++i) if (menuOpen(kids[i])) return true;
    return false;
}
bool cancelsDialog(XEvent &e) {
    if (e.type != KeyPress || gDialogs.empty() || XLookupKeysym(&e.xkey, 0) != XK_Escape) return false;
    Widget w = XtWindowToWidget(e.xkey.display, e.xkey.window);
    while (w && !XtIsShell(w)) w = XtParent(w);
    if (w != gDialogs.back() || menuOpen(w)) return false; // an open list or menu closes first
    if (w == gGate) return true;
    WidgetList kids;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
    Widget cancel = nullptr;
    if (n) XtVaGetValues(kids[0], XmNcancelButton, &cancel, nullptr);
    if (cancel && XmIsGadget(cancel)) return false; // the file selection box does it itself
    if (cancel && XtIsSensitive(cancel)) XtCallActionProc(cancel, "ArmAndActivate", &e, nullptr, 0);
    return true;
}
static std::string titleOf(const std::string &purpose, Kind kind) {
    static const char *const types[] = {"", "TypeError", "TypeWarning", "TypeQuestion", "TypeInformation", "TypeWorking", "TypeFileSelection"};
    return tr("Motif", "Title") + " : " + (kind == Kind::Prompt ? plain(purpose) : tr("Motif", types[int(kind)]));
}
// The symbol that Motif, or MaXX, has for such a message. The box that owns it is never shown.
static Widget symbol(Widget parent, Kind kind) {
    unsigned char type = kind == Kind::Error ? XmDIALOG_ERROR : kind == Kind::Warning ? XmDIALOG_WARNING : kind == Kind::Question ? XmDIALOG_QUESTION : kind == Kind::Working ? XmDIALOG_WORKING : XmDIALOG_INFORMATION;
    Args a;
    a(XmNdialogType, type);
    Widget box = XmCreateMessageBox(parent, const_cast<char *>("symbols"), a.list.data(), Cardinal(a.list.size()));
    Pixmap picture = None;
    XtVaGetValues(box, XmNsymbolPixmap, &picture, nullptr);
    Widget w = label(parent, " ");
    if (picture != None && picture != XmUNSPECIFIED_PIXMAP) XtVaSetValues(w, XmNlabelType, XmPIXMAP, XmNlabelPixmap, picture, nullptr);
    return w;
}
Dialog::Dialog(const std::string &purpose, bool resizable, Kind kind) {
    std::string title = titleOf(purpose, kind);
    Args a;
    a(XmNautoUnmanage, False)(XmNdialogStyle, XmDIALOG_FULL_APPLICATION_MODAL)(XmNnoResize, !resizable)(XmNresizePolicy, XmRESIZE_GROW)(XmNdeleteResponse, XmDO_NOTHING)
        (XmNtitle, title.c_str())(XmNtitleEncoding, None)(XmNmarginWidth, 12)(XmNmarginHeight, 10);
    form = XmCreateFormDialog(dialogParent(), const_cast<char *>("dialog"), a.list.data(), Cardinal(a.list.size()));
    Widget shell = XtParent(form);
    XtVaSetValues(shell, XmNtitle, title.c_str(), XmNdeleteResponse, XmDO_NOTHING, nullptr);
    gDialogs.push_back(shell);
    auto gone = gone_;
    on(form, XmNdestroyCallback, [gone, shell](XtPointer) { *gone = true; std::erase(gDialogs, shell); });
    onClose(shell, [this] { if (!busy_ && mayLeave_ && (!mayClose || mayClose())) close(false); });
    body = Box::column(form, 8);
    inside_ = body.form;
    if (kind != Kind::Prompt && kind != Kind::FileSelection) {
        row_ = Box::row(body.form, 14);
        symbol_ = row_.add(symbol(row_.form, kind));
        body = Box::column(row_.form, 8);
        row_.add(body.form, true);
    }
    if (kind == Kind::Working) { // the window that has to wait shows it
        busyParent_ = gDialogs.size() > 1 ? gDialogs[gDialogs.size() - 2] : top;
        if (XtIsRealized(busyParent_)) XDefineCursor(dpy(), XtWindow(busyParent_), XCreateFontCursor(dpy(), XC_watch));
    }
    status_ = label(form, " ", Font::Body, Tone::Muted);
}
Dialog::~Dialog() {
    if (gate_) gGate = nullptr;
    if (busyParent_ && !*gone_ && XtIsRealized(busyParent_)) XUndefineCursor(dpy(), XtWindow(busyParent_));
    if (!*gone_) {
        std::erase(gDialogs, XtParent(form));
        *gone_ = true;
        XtDestroyWidget(XtParent(form));
    }
}
void Dialog::buttons(const std::string &okText, const std::string &cancelText) {
    okText_ = okText;
    cancelText_ = cancelText;
}
Widget Dialog::extraButton(const std::string &text, Action fn) {
    if (!footer_.form) footer_ = Box::row(form);
    Widget b = button(footer_.form, text, std::move(fn));
    extra_.push_back(b);
    return b;
}
Widget Dialog::applyButton(const std::string &text, Action fn) {
    if (!footer_.form) footer_ = Box::row(form);
    Widget b = button(footer_.form, text, std::move(fn));
    apply_.push_back(b);
    return b;
}
void Dialog::setTitle(const std::string &title) { XtVaSetValues(XtParent(form), XmNtitle, titleOf(title, Kind::Prompt).c_str(), nullptr); }
Widget Dialog::backButton(const std::string &text, Action fn) {
    if (!footer_.form) footer_ = Box::row(form);
    Widget b = button(footer_.form, text, std::move(fn));
    back_.push_back(b);
    return b;
}
static void eachField(Widget w, const std::function<void(Widget)> &fn) {
    if ((XtIsSubclass(w, xmTextFieldWidgetClass) || XtIsSubclass(w, xmTextWidgetClass))) {
        if (XmTextGetEditable(w)) fn(w);
        return;
    }
    if (!XtIsComposite(w)) return;
    WidgetList kids;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
    for (Cardinal i = 0; i < n; ++i) if (XtIsWidget(kids[i])) eachField(kids[i], fn);
}
static int inputs(Widget form) {
    int n = 0;
    eachField(form, [&](Widget) { ++n; });
    return n;
}
void Dialog::finish() {
    if (finished_) return;
    finished_ = true;
    body.done();
    if (row_.form) {
        row_.done();
        XtVaSetValues(symbol_, XmNbottomAttachment, XmATTACH_NONE, nullptr);
        Box outer(inside_);
        outer.add(row_.form, true);
        outer.done();
    }
    if (!footer_.form) footer_ = Box::row(form);
    std::vector<Widget> all;
    Widget byDefault = nullptr;
    // The order of the guidelines: OK, Apply, others, Cancel. A wizard has Back before Next.
    for (Widget w : back_) all.push_back(footer_.add(w));
    if (!okText_.empty()) {
        ok = footer_.add(button(footer_.form, okText_, [this] { press(); }));
        all.push_back(ok);
        // Enter ends the input of a field. With more than one of them it does not press OK too, except
        // to sign in and to go on in a wizard.
        if (gate_ || !back_.empty() || inputs(inside_) < 2) byDefault = ok;
        XtVaSetValues(form, XmNdefaultButton, byDefault, nullptr);
    }
    for (auto *some : {&apply_, &extra_}) for (Widget w : *some) all.push_back(footer_.add(w));
    if (cancelText_.empty() && ok && !accept) XtVaSetValues(form, XmNcancelButton, ok, nullptr); // Escape closes what only informs
    if (!cancelText_.empty()) {
        cancel = footer_.add(button(footer_.form, cancelText_, [this] { if (!mayClose || mayClose()) close(false); }));
        XtVaSetValues(form, XmNcancelButton, cancel, nullptr);
        all.push_back(cancel);
    }
    // In the middle and of one size; each with the room for the mark of the default button.
    Dimension widest = Dimension(std::max(scaled(76), textWidth(tr("JobPropertiesDialog", "btnClose.Text")) + 24)); // Cancel may become Close
    for (Widget w : all) {
        XtVaSetValues(w, XmNdefaultButtonShadowThickness, 1, nullptr);
        XtWidgetGeometry g{};
        XtQueryGeometry(w, nullptr, &g);
        widest = std::max(widest, g.width);
    }
    if (!ok) XtVaGetValues(form, XmNdefaultButton, &byDefault, nullptr); // one of the buttons of a question
    if (byDefault) XtVaSetValues(byDefault, XmNshowAsDefault, 1, nullptr);
    else if (ok) { // then Enter is for the button that has the focus
        static XtTranslations keys = XtParseTranslationTable("<Key>Return: ArmAndActivate()\n<Key>KP_Enter: ArmAndActivate()\n<Key>osfActivate: ArmAndActivate()");
        for (Widget w : all) XtOverrideTranslations(w, keys);
    }
    for (Widget w : all) XtVaSetValues(w, XmNrecomputeSize, False, XmNwidth, widest, nullptr);
    footer_.done();
    XtWidgetGeometry row{};
    XtQueryGeometry(footer_.form, nullptr, &row);
    XtVaSetValues(footer_.form, XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, 50, XmNleftOffset, -int(row.width) / 2, XmNrightAttachment, XmATTACH_NONE, XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 10, nullptr);
    XtVaSetValues(status_, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, footer_.form, XmNleftOffset, 12, XmNrightOffset, 12, XmNbottomOffset, 4, nullptr);
    XtVaSetValues(inside_, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, status_, XmNtopOffset, 10, XmNleftOffset, 12, XmNrightOffset, 12, XmNbottomOffset, 6, nullptr);
    if (width) XtVaSetValues(form, XmNwidth, Dimension(scaled(width)), nullptr);
    if (height) XtVaSetValues(form, XmNheight, Dimension(height), nullptr);
}
// How much more room a form needs than it has.
static void lack(Widget form, Dimension haveWidth, Dimension haveHeight, int &width, int &height) {
    XtWidgetGeometry g{};
    XtQueryGeometry(form, nullptr, &g);
    if (g.request_mode & CWWidth) width = std::max(width, int(g.width) - int(haveWidth));
    if (g.request_mode & CWHeight) height = std::max(height, int(g.height) - int(haveHeight));
}
static void lackOfPages(Widget w, int &width, int &height, bool &any) {
    if (!XtIsComposite(w)) return;
    WidgetList kids;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
    if (XtIsSubclass(w, xmTabStackWidgetClass)) {
        any = true;
        Dimension haveWidth = 0, haveHeight = 0; // the page in front has the room of all of them
        for (Cardinal i = 0; i < n; ++i) if (XtIsSubclass(kids[i], xmFormWidgetClass)) { haveWidth = std::max(haveWidth, kids[i]->core.width); haveHeight = std::max(haveHeight, kids[i]->core.height); }
        Widget front = XmTabStackGetSelectedTab(w);
        if (front) { haveWidth = front->core.width; haveHeight = front->core.height; }
        int strip = 0; // the tabs next to each other
        for (Cardinal i = 0; i < n; ++i) if (XtIsSubclass(kids[i], xmFormWidgetClass) && XtIsManaged(kids[i])) {
            XmString title = nullptr;
            XtVaGetValues(kids[i], XmNtabLabelString, &title, nullptr);
            if (title) { strip += int(XmStringWidth(fontList(Font::Body), title)) + 26; XmStringFree(title); }
        }
        width = std::max(width, strip + 16 - int(w->core.width));
        for (Cardinal i = 0; i < n; ++i) if (XtIsSubclass(kids[i], xmFormWidgetClass) && XtIsManaged(kids[i])) lack(kids[i], haveWidth, haveHeight, width, height);
        return;
    }
    for (Cardinal i = 0; i < n; ++i) if (XtIsManaged(kids[i])) lackOfPages(kids[i], width, height, any);
}
void Dialog::show() {
    finish();
    paint(XtParent(form));
    XtManageChild(form);
    // `width` and `height` are the least: what is in it may need more, on any of its pages.
    int moreWidth = 0, moreHeight = 0;
    bool pages = false;
    lackOfPages(inside_, moreWidth, moreHeight, pages);
    if (!pages) lack(inside_, inside_->core.width, inside_->core.height, moreWidth, moreHeight);
    if (moreWidth > 0 || moreHeight > 0) {
        Screen *screen = XtScreen(form);
        Dimension w, h;
        XtVaGetValues(form, XmNwidth, &w, XmNheight, &h, nullptr);
        XtVaSetValues(form, XmNwidth, Dimension(std::min(w + std::max(0, moreWidth), std::max(int(w), WidthOfScreen(screen) - 40))), XmNheight, Dimension(std::min(h + std::max(0, moreHeight), std::max(int(h), HeightOfScreen(screen) - 60))), nullptr);
    }
    if (Dimension w, h; true) { // smaller, something would not fit
        XtVaGetValues(XtParent(form), XmNwidth, &w, XmNheight, &h, nullptr);
        Boolean fixed = False;
        XtVaGetValues(form, XmNnoResize, &fixed, nullptr);
        if (!fixed) XtVaSetValues(XtParent(form), XmNminWidth, int(w), XmNminHeight, int(h), nullptr);
    }
    // To the field that is most likely the first to be filled in.
    if (!gate_ && back_.empty()) runLater(60, [this, gone = gone_] {
        if (*gone) return;
        Widget now = XmGetFocusWidget(form), first = nullptr;
        if (now && (XtIsSubclass(now, xmTextFieldWidgetClass) || XtIsSubclass(now, xmTextWidgetClass))) return;
        eachField(inside_, [&](Widget w) { if (!first && XtIsSensitive(w) && XmGetVisibility(w) != XmVISIBILITY_FULLY_OBSCURED && XmIsTraversable(w)) first = w; });
        if (first) focus(first);
        else if (now && XtIsSubclass(now, xmDrawingAreaWidgetClass) == False && XtParent(now) && XtIsSubclass(XtParent(now), xmTabStackWidgetClass) && (ok || cancel)) focus(ok ? ok : cancel);
    });
}
Task<bool> Dialog::run() {
    show();
    bool result = co_await answer_;
    if (!*gone_) XtUnmanageChild(form);
    co_return result;
}
void Dialog::close(bool result) { answer_.set(result); }
void Dialog::press() {
    if (busy_ || !ok || !XtIsSensitive(ok)) return;
    if (!accept) { close(true); return; }
    // The dialog lives in the coroutine that waits for run(), which cannot end before close().
    start([this]() -> Task<> {
        std::string problem;
        setBusy(true);
        bool good = false;
        try { good = co_await accept(); }
        catch (const Cancelled &) {}
        catch (const std::exception &e) { problem = describeError(e); }
        if (*gone_) co_return;
        setBusy(false);
        if (good) close(true);
        else if (!problem.empty() && gate_) setStatus(problem, Tone::Bad);
        else if (!problem.empty()) co_await showError(problem);
    });
}
// All but the rows of tabs and their pages: a tab would keep the grey label of a page that was insensitive.
static bool hasTabs(Widget w) {
    if (XtIsSubclass(w, xmTabStackWidgetClass)) return true;
    if (!XtIsComposite(w)) return false;
    WidgetList kids;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
    return std::any_of(kids, kids + n, [](Widget k) { return XtIsWidget(k) && hasTabs(k); });
}
static void enableContents(Widget w, bool on, bool page = false) {
    if (!page && !hasTabs(w)) { enable(w, on); return; }
    WidgetList kids;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, nullptr);
    bool tabs = XtIsSubclass(w, xmTabStackWidgetClass);
    for (Cardinal i = 0; i < n; ++i) if (XtIsWidget(kids[i]) && (!tabs || XtIsSubclass(kids[i], xmFormWidgetClass))) enableContents(kids[i], on, tabs);
}
void Dialog::setBusy(bool busy, const std::string &text) {
    if (*gone_) return;
    busy_ = busy;
    enableContents(inside_, !busy);
    if (footer_.form) enable(footer_.form, !busy);
    if (!text.empty() || !busy) setStatus(text);
    if (XtIsRealized(XtParent(form))) {
        static Cursor watch = XCreateFontCursor(dpy(), XC_watch);
        if (busy) XDefineCursor(dpy(), XtWindow(XtParent(form)), watch);
        else XUndefineCursor(dpy(), XtWindow(XtParent(form)));
    }
}
void Dialog::setStatus(const std::string &text, Tone tone) {
    if (*gone_) return;
    auto wanted = [this] { XtWidgetGeometry g{}; XtQueryGeometry(status_, nullptr, &g); return int(g.height); };
    int before = wanted();
    setLabel(status_, text.empty() ? " " : text, gate_ ? 80 : 100);
    if (int more = wanted() - before; more && finished_ && XtIsRealized(form)) { // or it would cover what is above
        Dimension h;
        XtVaGetValues(form, XmNheight, &h, nullptr);
        XtVaSetValues(form, XmNheight, Dimension(h + more), nullptr);
    }
    setTone(status_, tone);
}

Task<int> ask(Kind kind, std::string text, Strings buttons, int byDefault) {
    Dialog d("", false, kind);
    int answer = int(buttons.size()) - 1;
    if (text.size() > 1500) {
        Widget t = textArea(d.body.form, text, 18, false, false);
        d.body.add(XtParent(t), true);
        d.width = 700;
    } else d.body.add(label(d.body.form, text, Font::Body, Tone::Normal, 78));
    for (int i = 0; i < int(buttons.size()); ++i) {
        Widget b = d.extraButton(buttons[size_t(i)], [&d, &answer, i] { answer = i; d.close(true); });
        if (i == byDefault) XtVaSetValues(d.form, XmNdefaultButton, b, XmNinitialFocus, XtParent(b), nullptr);
        if (i == byDefault) XtVaSetValues(XtParent(b), XmNinitialFocus, b, nullptr);
        if (i == int(buttons.size()) - 1) XtVaSetValues(d.form, XmNcancelButton, b, nullptr);
    }
    co_await d.run();
    co_return answer;
}
Task<bool> confirm(std::string text, std::string action, Kind kind) {
    Strings buttons{plain(action), plain(tr("MessageBox", "Cancel.Button"))};
    co_return co_await ask(kind, text, buttons) == 0;
}
Task<> inform(std::string text, Kind kind) {
    Strings buttons{tr("MessageBox", "OK.Button")};
    co_await ask(kind, text, buttons);
}
Task<> showError(std::string text) { co_await inform(text, Kind::Error); }
Task<> showText(std::string caption, std::string text) {
    Dialog d("", true, Kind::Information);
    d.body.add(label(d.body.form, caption, Font::Bold));
    Widget t = textArea(d.body.form, text, 26, false);
    d.body.add(XtParent(t), true);
    d.extraButton(tr("Motif", "Copy"), [t] {
        XmTextSetSelection(t, 0, XmTextGetLastPosition(t), XtLastTimestampProcessed(dpy()));
        XmTextCopy(t, XtLastTimestampProcessed(dpy()));
    });
    d.buttons(tr("MessageBox", "OK.Button"), "");
    d.width = 780;
    d.height = 560;
    co_await d.run();
}
} // namespace ui
