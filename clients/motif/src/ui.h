// Thin layer over Motif: fonts, colors, layout boxes, fields, tables and dialogs.
#pragma once
#include "json.h"
#include "task.h"
#include "util.h"
#include <Xm/Xm.h>
#include <Xm/ToggleB.h>
#include <functional>
#include <map>
#include <memory>

std::string describeError(const std::exception &e);

namespace ui {

extern XtAppContext app;
extern Widget top;
using Action = std::function<void()>;

void init(int &argc, char **argv);
void setFonts(const std::string &chosen); // the font of the desktop, or the chosen one; for widgets made from now on
bool fontsChanged();                      // since the last call, after a change of the desktop's settings
const std::string &fontFamily();
bool cancelsDialog(XEvent &event);         // Escape, which the tabs of a dialog would keep to themselves
int lineHeight();                         // of normal text
int scaled(int pixels);                   // larger with a larger font

// --- Colors. "system" keeps those of the desktop's X resources.
enum class Tone { Normal, Muted, Good, Warn, Bad, Accent };
struct Palette { Pixel surface, text, window, windowText, muted, good, warn, bad, accent, selection, line; };
const Palette &palette();
Pixel tonePixel(Tone tone);
bool pointerInside(int &x, int &y); // the pointer is over a window of the program
bool onMaxx(); // the desktop has a MaXX color scheme
Pixel schemeColor(const char *name, Pixel otherwise); // of that scheme
void setColorMode(const std::string &mode);
void paint(Widget tree); // applies the color mode to widgets that were just made

// --- Widgets
enum class Font { Body, Small, Bold, Heading, Title, Mono, Menu };
XmFontList fontList(Font font);
struct Args {
    std::vector<Arg> list;
    template <class V> Args &operator()(const char *name, V value) {
        Arg a;
        XtSetArg(a, const_cast<char *>(name), value);
        list.push_back(a);
        return *this;
    }
};
struct Text { // an XmString that frees itself
    XmString s;
    explicit Text(const std::string &text);
    ~Text() { XmStringFree(s); }
    Text(const Text &) = delete;
    operator XmString() const { return s; }
};
std::string plain(const std::string &text); // without the & that marks a mnemonic
Widget make(WidgetClass kind, Widget parent, Args args = {}, Font font = Font::Body);
void on(Widget w, const char *callback, std::function<void(XtPointer)> fn);
int textWidth(const std::string &text, Font font = Font::Body); // the widest line
Widget label(Widget parent, const std::string &text, Font font = Font::Body, Tone tone = Tone::Normal, size_t wrap = 0);
void setLabel(Widget w, const std::string &text, size_t wrap = 0);
void setTone(Widget w, Tone tone);
Widget button(Widget parent, const std::string &text, Action fn);
Widget toggle(Widget parent, const std::string &text, bool set, Action changed = {}, bool radio = false);
bool isSet(Widget toggle);
void setToggle(Widget toggle, bool set);
Widget textField(Widget parent, const std::string &value = {}, int columns = 30);
Widget textArea(Widget parent, const std::string &value, int rows, bool editable, bool mono = true); // attach XtParent()
std::string textOf(Widget w);
void setText(Widget w, const std::string &text);
void appendText(Widget area, const std::string &text); // at the end, and shows it
void enable(Widget w, bool enabled);
void show(Widget w, bool shown);
void focus(Widget w);
Widget separator(Widget parent);
Widget frame(Widget parent, const std::string &title, Widget *inside); // titled group; inside is a form

// Password entry: shows asterisks, keeps the text out of the widget.
class Secret {
public:
    explicit Secret(Widget parent, int columns = 30);
    Widget widget;
    std::string text() const;
    void clear();
private:
    std::shared_ptr<Strings> characters_ = std::make_shared<Strings>();
};

class Combo {
public:
    Combo() = default;
    Combo(Widget parent, Options options, const std::string &value);
    Widget widget = nullptr;
    std::string value() const;
    void setValue(const std::string &value);
    void setOptions(Options options, const std::string &value);
    void onChange(Action fn);
private:
    struct State { Options options; bool filling = false; Action changed; };
    std::shared_ptr<State> state_;
};

class ProgressBar {
public:
    explicit ProgressBar(Widget parent);
    Widget widget;
    void set(int percent); // < 0: no known progress
private:
    std::shared_ptr<int> percent_ = std::make_shared<int>(-1);
};

// Stacks widgets in a form. One of them may take the space that is left.
class Box {
public:
    Box() = default;
    explicit Box(Widget form, bool vertical = true, int spacing = 6, int margin = 0) : form(form), vertical_(vertical), spacing_(spacing), margin_(margin) {}
    static Box row(Widget parent, int spacing = 6);
    static Box column(Widget parent, int spacing = 6);
    Widget form = nullptr;
    Widget add(Widget w, bool stretch = false); // returns w
    void done(); // attaches everything
private:
    bool vertical_ = true;
    int spacing_ = 6, margin_ = 0;
    std::vector<std::pair<Widget, bool>> children_;
};
Widget spacer(Widget parent);
Widget buttonRow(Widget parent, const std::vector<std::pair<std::string, Action>> &buttons, std::vector<Widget> *made = nullptr);
// A scrolled form as wide as its window.
Widget scrolledForm(Widget parent, Widget *inside, int width, int height);
class Tabs {
public:
    explicit Tabs(Widget parent);
    Widget widget;
    Widget page(const std::string &title); // a form
};

// --- Forms made of named fields
class Fields {
public:
    explicit Fields(Widget parent, int split = 36, bool compact = false);
    Widget form() const { return box_.form; }
    Fields &text(const std::string &name, const std::string &label, const std::string &value = {}, const std::string &hint = {});
    Fields &secret(const std::string &name, const std::string &label);
    Fields &number(const std::string &name, const std::string &label, const Json &value = {}, const std::string &hint = {});
    Fields &multiline(const std::string &name, const std::string &label, const std::string &value, int rows = 5, bool stretch = false, bool mono = true, bool editable = true);
    Fields &check(const std::string &name, const std::string &label, bool value, const std::string &hint = {});
    Fields &choice(const std::string &name, const std::string &label, Options options, const std::string &value = {}, const std::string &hint = {});
    Fields &date(const std::string &name, const std::string &label, const std::string &iso = {});
    Fields &info(const std::string &label, const std::string &value, Tone tone = Tone::Normal); // text that can be selected
    Fields &note(const std::string &text, Tone tone = Tone::Muted, size_t wrap = 80);
    Fields &heading(const std::string &text);
    Fields &custom(const std::string &label, const std::function<Widget(Widget)> &create);
    Fields &wide(Widget w, bool stretch = false);
    void done() { box_.done(); }

    Json value(const std::string &name) const; // null when empty; throws when it is not valid
    std::string str(const std::string &name) const { return value(name).text(); }
    bool checked(const std::string &name) const;
    void set(const std::string &name, const std::string &value);
    void setEnabled(const std::string &name, bool enabled);
    void setOptions(const std::string &name, Options options, const std::string &value);
    void onChange(const std::string &name, Action fn);
    Widget input(const std::string &name) const;
    void each(const std::function<void(const std::string &, Json)> &fn) const { for (auto &[name, i] : items_) fn(name, value(name)); }
private:
    enum class Kind { Text, Secret, Number, Multiline, Check, Choice, Date };
    struct Item { Kind kind; std::string label; Widget widget, caption; Combo combo; std::shared_ptr<ui::Secret> secret; };
    const Item &item(const std::string &name) const;
    void line(const std::string &name, Kind kind, const std::string &label, const std::string &hint, const std::function<Widget(Widget, Item &)> &create);
    Box box_;
    int split_;
    bool compact_;
    std::map<std::string, Item> items_;
};

// --- Table with sorting, selection and optional check boxes
struct Column {
    std::string title;
    int width;          // in characters
    bool right = false;
};
struct Row {
    std::string key;
    Strings cells;
    Tone tone = Tone::Normal;
    bool checked = false;
    std::map<int, double> numbers = {}; // sorts a column by number
};
class Table {
public:
    Table(Widget parent, std::vector<Column> columns, bool multiple = false, bool checks = false);
    ~Table();
    Table(const Table &) = delete;
    Widget widget;                       // attach this one
    Action onSelect, onActivate, onCheck;
    std::function<void(XEvent *)> onMenu;
    void setRows(std::vector<Row> rows, const std::string &emptyText = {});
    const std::vector<Row> &rows() const;
    Strings selected() const;            // keys
    std::string current() const { auto s = selected(); return s.size() == 1 ? s[0] : ""; }
    void select(const Strings &keys);
    Strings checkedKeys() const;
    void checkAll(bool checked);
    void setChecked(const std::string &key, bool checked);
    void setVisibleRows(int rows);
    void scrollToEnd();
private:
    struct State;
    std::shared_ptr<State> s_;
};

// --- Menus
Widget menuBar(Widget parent);
Widget pulldown(Widget parent, const std::string &text); // returns the menu pane
Widget menuItem(Widget menu, const std::string &text, Action fn, const char *key = nullptr); // key: "F5", "Ctrl+Q"
Widget menuToggle(Widget menu, const std::string &text, bool set, Action fn, bool radio = true);
void menuSeparator(Widget menu);
Widget popupMenu(Widget parent);
void popup(Widget menu, XEvent *event);

// --- Dialogs
// The types of the SGI guidelines. A prompt has its purpose in the title bar, the others their type.
enum class Kind { Prompt, Error, Warning, Question, Information, Working, FileSelection };
class Dialog {
public:
    // With a symbol at the left for all but prompts and the choice of a file.
    explicit Dialog(const std::string &title, bool resizable = false, Kind kind = Kind::Prompt);
    ~Dialog();
    Dialog(const Dialog &) = delete;
    Widget form;
    Box body;                                  // fill it before run()
    Widget ok = nullptr, cancel = nullptr;
    void buttons(const std::string &ok, const std::string &cancel); // empty text: no such button
    Widget applyButton(const std::string &text, Action fn);         // after OK
    Widget extraButton(const std::string &text, Action fn);         // before Cancel
    Widget backButton(const std::string &text, Action fn);          // before OK
    std::function<Task<bool>()> accept;        // OK: true closes the dialog
    std::function<bool()> mayClose;            // Cancel and the window's close button
    Task<bool> run();                          // true after accept
    void show();                               // for a dialog that closes by itself
    void close(bool result);
    void setTitle(const std::string &title);
    void press();                              // OK
    void setBusy(bool busy, const std::string &text = {});
    void setStatus(const std::string &text, Tone tone = Tone::Muted);
    std::shared_ptr<bool> gone() const { return gone_; } // outlives the dialog; true after it ended
    int width = 0, height = 0;
    // For sign-in and lock: it may stay open while the program goes on, its problems show in it, and
    // Escape does not close it.
    void guard(bool mayLeave);
    static bool anyOpen(); // not counting such a one
private:
    void finish();
    Box footer_, row_;
    Widget status_, inside_, symbol_ = nullptr, busyParent_ = nullptr;
    std::vector<Widget> extra_, back_, apply_;
    std::string okText_, cancelText_;
    bool finished_ = false, busy_ = false, gate_ = false, mayLeave_ = true;
    std::shared_ptr<bool> gone_ = std::make_shared<bool>(false);
    Answer<bool> answer_;
};
// One button for each text; gives its index, or the last one for Escape.
Task<int> ask(Kind kind, std::string text, Strings buttons, int byDefault = 0);
Task<bool> confirm(std::string text, std::string action, Kind kind = Kind::Warning); // `action`: what its button does
Task<> inform(std::string text, Kind kind = Kind::Information);
Task<> showError(std::string text);
Task<> showText(std::string caption, std::string text);
// Patterns such as "*.wim". Empty answer: cancelled.
void browseFrom(const std::string &path); // the folder where openFile() starts, or the one of a file
Task<std::string> openFile(std::string purpose, std::string pattern = "*"); // empty when cancelled
Task<std::string> saveFile(std::string purpose, std::string name, std::string pattern = "*");

// Runs UI work; an error that nobody handled is shown in a message.
template <class F> void start(F f) {
    spawn([f]() -> Task<> {
        std::string problem;
        try { co_await f(); }
        catch (const Cancelled &) {}
        catch (const std::exception &e) { problem = describeError(e); if (problem.empty()) problem = "?"; }
        if (!problem.empty()) co_await showError(problem);
    });
}
} // namespace ui
