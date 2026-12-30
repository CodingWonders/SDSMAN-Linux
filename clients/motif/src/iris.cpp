#include "iris.h"
#include <Xm/XmAll.h>
#include <X11/Xatom.h>
#include <algorithm>
#include <dlfcn.h>
#include <filesystem>

namespace ui {
struct Pocket {
    Widget holder = nullptr;
    std::function<void(std::string)> dropped;
    void *vue = nullptr;
    bool started = false;
    std::string shown;
    std::function<void(std::string)> picked;
};
namespace {
constexpr int pocketWidth = 60, pocketHeight = 48; // the size of its icons
std::vector<PocketPtr> gPockets;

// The drag that is over one of the windows. The file managers of MaXX, GNOME and KDE all speak XDND.
struct Drag { Window source = None, target = None; Atom type = None; PocketPtr pocket; } gDrag;

Display *dpy() { return XtDisplay(top); }
Atom atom(const char *name) { return XInternAtom(dpy(), name, False); }

// Only with the Motif of MaXX in this process: its other libraries are made for that one.
bool maxxMotif() {
    static bool is = onMaxx() && dlsym(RTLD_DEFAULT, "SGImode");
    return is;
}
struct Module {
    void *(*pocket)(Widget) = nullptr;
    void *(*finder)(Widget, void (*)(void *, const char *), void *) = nullptr;
    void (*start)(void *) = nullptr;
    Widget (*widget)(void *) = nullptr;
    Widget (*text)(void *) = nullptr;
    void (*file)(void *, const char *) = nullptr;
    void (*highlight)(void *, int, Pixel) = nullptr;
    void (*remove)(void *) = nullptr;
};
const Module *module() {
    static const Module *loaded = []() -> const Module * {
        if (!maxxMotif()) return nullptr;
        void *library = nullptr;
        for (const char *file : {SDSMAN_MODULE_BUILD, SDSMAN_MODULE_DIR "/sdsman-maxx.so"}) if (!library && *file) library = dlopen(file, RTLD_NOW | RTLD_LOCAL);
        if (!library) return nullptr;
        static Module m;
        auto find = [&](auto &function, const char *name) { function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name)); return function != nullptr; };
        bool good = find(m.pocket, "sdsman_pocket_create") && find(m.finder, "sdsman_finder_create") && find(m.start, "sdsman_part_start") && find(m.widget, "sdsman_part_widget") &&
                    find(m.text, "sdsman_finder_text") && find(m.file, "sdsman_part_file") && find(m.highlight, "sdsman_part_highlight") && find(m.remove, "sdsman_part_delete");
        return good ? &m : nullptr;
    }();
    return loaded;
}
void hover(const PocketPtr &p) {
    if (gDrag.pocket == p) return;
    auto old = std::exchange(gDrag.pocket, p);
    if (old && old->vue) module()->highlight(old->vue, 0, 0);
    if (p) module()->highlight(p->vue, 1, palette().selection);
}
PocketPtr pocketAt(Window shell, int rootX, int rootY) {
    for (auto &p : gPockets) {
        Widget w = p->holder, up = w;
        if (!XtIsRealized(w) || !XtIsSensitive(w)) continue;
        bool shown = true;
        while (!XtIsShell(up)) { shown = shown && XtIsManaged(up); up = XtParent(up); }
        if (!shown || XtWindow(up) != shell) continue;
        int x, y;
        Window child;
        Dimension width, height;
        XtVaGetValues(w, XmNwidth, &width, XmNheight, &height, nullptr);
        if (XTranslateCoordinates(dpy(), DefaultRootWindow(dpy()), XtWindow(w), rootX, rootY, &x, &y, &child) && x >= 0 && y >= 0 && x < width && y < height) return p;
    }
    return nullptr;
}
void answer(const char *type, long first, long action) {
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.display = dpy();
    e.xclient.window = gDrag.source;
    e.xclient.message_type = atom(type);
    e.xclient.format = 32;
    e.xclient.data.l[0] = long(gDrag.target);
    e.xclient.data.l[1] = first;
    std::string kind = type;
    e.xclient.data.l[kind == "XdndStatus" ? 4 : 2] = action;
    XSendEvent(dpy(), gDrag.source, False, NoEventMask, &e);
    XFlush(dpy());
}
// The first file of a list of addresses; "" when there is none on this computer.
std::string firstFile(const std::string &list) {
    size_t at = 0;
    while (at < list.size()) {
        size_t end = std::min(list.find_first_of("\r\n", at), list.size());
        std::string line = trim(list.substr(at, end - at));
        at = end + 1;
        if (line.starts_with("/")) return line;
        if (!line.starts_with("file:")) continue;
        line.erase(0, 5);
        if (line.starts_with("//")) line.erase(0, std::min(line.find('/', 2), line.size()));
        std::string path;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '%' && i + 2 < line.size() && isxdigit((unsigned char)line[i + 1]) && isxdigit((unsigned char)line[i + 2])) { path += char(std::stoi(line.substr(i + 1, 2), nullptr, 16)); i += 2; }
            else path += line[i];
        }
        return path;
    }
    return {};
}
Atom chooseType(const std::vector<Atom> &offered) {
    for (const char *name : {"text/uri-list", "UTF8_STRING", "text/plain"})
        if (std::find(offered.begin(), offered.end(), atom(name)) != offered.end()) return atom(name);
    return None;
}
std::string takeProperty(Window window, Atom property) {
    Atom type;
    int format;
    unsigned long count, more;
    unsigned char *data = nullptr;
    std::string text;
    if (XGetWindowProperty(dpy(), window, property, 0, 1 << 18, True, AnyPropertyType, &type, &format, &count, &more, &data) == 0 && data && format == 8) text.assign(reinterpret_cast<char *>(data), count);
    if (data) XFree(data);
    return text;
}
} // namespace

bool handleDrop(XEvent &e) {
    if (gPockets.empty() && !gDrag.source) return false;
    if (e.type == SelectionNotify && e.xselection.selection == atom("XdndSelection") && gDrag.source) {
        std::string path = e.xselection.property ? firstFile(takeProperty(e.xselection.requestor, e.xselection.property)) : "";
        auto pocket = gDrag.pocket;
        std::error_code ec;
        bool good = pocket && pocket->vue && std::filesystem::is_regular_file(path, ec);
        answer("XdndFinished", good, good ? long(atom("XdndActionCopy")) : None);
        hover(nullptr);
        gDrag = {};
        if (good) pocket->dropped(path);
        else XBell(dpy(), 0);
        return true;
    }
    if (e.type != ClientMessage) return false;
    const auto &m = e.xclient;
    if (m.message_type == atom("XdndEnter")) {
        hover(nullptr);
        gDrag = {Window(m.data.l[0]), m.window, None, nullptr};
        std::vector<Atom> types;
        if (m.data.l[1] & 1) {
            Atom type;
            int format;
            unsigned long count, more;
            unsigned char *data = nullptr;
            if (XGetWindowProperty(dpy(), gDrag.source, atom("XdndTypeList"), 0, 1024, False, XA_ATOM, &type, &format, &count, &more, &data) == 0 && data && format == 32)
                types.assign(reinterpret_cast<Atom *>(data), reinterpret_cast<Atom *>(data) + count);
            if (data) XFree(data);
        } else for (int i = 2; i < 5; ++i) if (m.data.l[i]) types.push_back(Atom(m.data.l[i]));
        gDrag.type = chooseType(types);
        return true;
    }
    if (!gDrag.source || Window(m.data.l[0]) != gDrag.source) return false;
    if (m.message_type == atom("XdndPosition")) {
        hover(gDrag.type ? pocketAt(gDrag.target, int(m.data.l[2] >> 16) & 0xFFFF, int(m.data.l[2]) & 0xFFFF) : nullptr);
        answer("XdndStatus", gDrag.pocket ? 1 : 0, gDrag.pocket ? long(atom("XdndActionCopy")) : None);
        return true;
    }
    if (m.message_type == atom("XdndLeave")) { hover(nullptr); gDrag = {}; return true; }
    if (m.message_type == atom("XdndDrop")) {
        if (gDrag.pocket) XConvertSelection(dpy(), atom("XdndSelection"), gDrag.type, atom("SDSMAN_DROP"), gDrag.target, Time(m.data.l[2]));
        else { answer("XdndFinished", 0, None); gDrag = {}; }
        return true;
    }
    return false;
}

static void listenForDrops(Widget parent);
static bool adopt(const PocketPtr &p, void *vue) { // what the module made in p->holder
    if (!vue) { XtDestroyWidget(p->holder); return false; }
    p->vue = vue;
    XtVaSetValues(module()->widget(vue), XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
    gPockets.push_back(p);
    XtAddEventHandler(p->holder, StructureNotifyMask, False, [](Widget, XtPointer d, XEvent *e, Boolean *) {
        auto pocket = static_cast<Pocket *>(d);
        if (e->type != MapNotify || !pocket->vue || std::exchange(pocket->started, true)) return;
        module()->start(pocket->vue);
        if (!pocket->shown.empty()) module()->file(pocket->vue, pocket->shown.c_str());
    }, p.get());
    on(p->holder, XmNdestroyCallback, [p](XtPointer) {
        if (gDrag.pocket == p) gDrag.pocket = nullptr;
        std::erase(gPockets, p);
        // Now: its widgets are on their way out, but still there for it to look at.
        if (void *vue = std::exchange(p->vue, nullptr)) module()->remove(vue);
    });
    listenForDrops(p->holder);
    return true;
}
PocketPtr dropPocket(Widget parent, std::function<void(std::string)> dropped) {
    if (!module()) return nullptr;
    auto p = std::make_shared<Pocket>();
    p->holder = make(xmFormWidgetClass, parent, Args()(XmNwidth, pocketWidth)(XmNheight, pocketHeight)(XmNresizePolicy, XmRESIZE_NONE));
    p->dropped = std::move(dropped);
    return adopt(p, module()->pocket(p->holder)) ? p : nullptr;
}
static void listenForDrops(Widget parent) {
    // Tells the ones that drag that this window listens, as soon as it is there.
    Widget shell = parent;
    while (!XtIsShell(shell)) shell = XtParent(shell);
    auto listen = [](Widget s) {
        Atom version = 5;
        XChangeProperty(XtDisplay(s), XtWindow(s), XInternAtom(XtDisplay(s), "XdndAware", False), XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char *>(&version), 1);
    };
    if (XtIsRealized(shell)) listen(shell);
    else XtAddEventHandler(shell, StructureNotifyMask, False, [](Widget s, XtPointer f, XEvent *e, Boolean *) { if (e->type == MapNotify) reinterpret_cast<void (*)(Widget)>(f)(s); }, reinterpret_cast<XtPointer>(+listen));
}
Widget pocketWidget(const PocketPtr &p) { return p->holder; }
void showInPocket(const PocketPtr &p, const std::string &path) {
    if (!p || !p->vue || p->shown == path) return;
    p->shown = path;
    if (p->started) module()->file(p->vue, path.c_str());
}
Widget besidePocket(Widget parent, const std::function<Widget(Widget)> &create) {
    if (!module()) return create(parent);
    Widget cell = make(xmFormWidgetClass, parent), w = create(cell);
    XtWidgetGeometry wanted;
    XtQueryGeometry(w, nullptr, &wanted);
    XtVaSetValues(w, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNtopOffset, std::max(0, (pocketHeight - int(wanted.height)) / 2), nullptr);
    return cell;
}
FileFinder fileFinder(Widget parent, std::function<void(std::string)> went) {
    FileFinder f;
    if (module()) {
        auto p = std::make_shared<Pocket>();
        p->holder = make(xmFormWidgetClass, parent, Args()(XmNresizePolicy, XmRESIZE_NONE)(XmNheight, lineHeight() + 38));
        // Not from within its own callback.
        auto show = [p, went](std::string path) {
            runLater(0, [p, path, went] {
                if (!p->vue) return;
                showInPocket(p, path);
                std::error_code ec;
                if (went && std::filesystem::is_directory(path, ec)) went(path);
            });
        };
        p->picked = p->dropped = show;
        void *vue = module()->finder(p->holder, [](void *d, const char *path) { static_cast<Pocket *>(d)->picked(path); }, p.get());
        if (adopt(p, vue)) {
            Widget text = f.field = module()->text(vue);
            XtVaSetValues(text, XmNfontList, fontList(Font::Body), XmNrenderTable, fontList(Font::Body), nullptr);
            // A name that is typed or set gets its icon as soon as there is such a file.
            on(text, XmNvalueChangedCallback, [p, text](XtPointer) {
                std::string path = trim(textOf(text));
                std::error_code ec;
                if (path != p->shown && std::filesystem::is_regular_file(path, ec)) runLater(0, [p, path, text] { if (p->vue && trim(textOf(text)) == path) showInPocket(p, path); });
            });
            on(p->holder, XmNdestroyCallback, [p](XtPointer) { p->picked = p->dropped = [](std::string) {}; });
            f.row = p->holder;
            f.show = [p, text](const std::string &path) {
                if (p->vue) showInPocket(p, path);
                if (textOf(text) != path) setText(text, path);
            };
            return f;
        }
    }
    f.row = f.field = textField(parent);
    f.show = [w = f.field](const std::string &path) { setText(w, path); };
    return f;
}
Widget fileRow(Widget parent, Widget *field, const std::string &buttonText, Action open) {
    Box row = Box::row(parent);
    FileFinder f = fileFinder(row.form);
    *field = f.field;
    Action browse = [field = f.field, open] { browseFrom(trim(textOf(field))); open(); };
    row.add(f.row, true);
    row.add(f.row == f.field ? button(row.form, buttonText, browse) : besidePocket(row.form, [&](Widget w) { return button(w, buttonText, browse); }));
    row.done();
    return row.form;
}

// ---------------------------------------------------------------- Thumbwheel
Widget wheel(Widget parent, int minimum, int maximum, int value, std::function<void(int)> changed) {
    // Its library is only found where the MaXX libraries are in use, so the client does not need it.
    static WidgetClass *kind = [] {
        void *library = maxxMotif() ? dlopen("libSgm.so.1", RTLD_LAZY | RTLD_LOCAL) : nullptr;
        return library ? static_cast<WidgetClass *>(dlsym(library, "sgThumbWheelWidgetClass")) : nullptr;
    }();
    Widget w;
    if (kind) {
        struct Struct { int reason; XEvent *event; int value; }; // SgThumbWheelCallbackStruct
        w = make(*kind, parent, Args()(XmNorientation, XmHORIZONTAL)(XmNminimum, minimum)(XmNmaximum, maximum)(XmNvalue, value)("homePosition", value)("angleRange", 270)("showHomeButton", True)(XmNheight, scaled(24)));
        auto tell = [changed](XtPointer d) { changed(static_cast<Struct *>(d)->value); };
        on(w, XmNdragCallback, tell);
        on(w, XmNvalueChangedCallback, tell);
    } else {
        w = make(xmScaleWidgetClass, parent, Args()(XmNorientation, XmHORIZONTAL)(XmNminimum, minimum)(XmNmaximum, maximum)(XmNvalue, value));
        auto tell = [changed](XtPointer d) { changed(static_cast<XmScaleCallbackStruct *>(d)->value); };
        on(w, XmNdragCallback, tell);
        on(w, XmNvalueChangedCallback, tell);
    }
    return w;
}
} // namespace ui
