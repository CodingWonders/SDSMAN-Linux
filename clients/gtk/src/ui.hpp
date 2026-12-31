// SPDX-License-Identifier: GPL-3.0-or-later
// GTK helpers: signals with lambdas, coroutines tied to widgets, rows, dialogs.
#pragma once
#include "api.hpp"
#include "loc.hpp"
#include "util.hpp"
#include <adwaita.h>

namespace sds {

// Connects a lambda. It takes nothing, or the signal's values without the instance:
// (const GValue *values, GValue *result).
template <class F> gulong on(gpointer object, const char *signal, F f, bool after = false) {
    GClosure *c = g_closure_new_simple(sizeof(GClosure), new F(std::move(f)));
    g_closure_add_finalize_notifier(c, c->data, [](gpointer p, GClosure *) { delete static_cast<F *>(p); });
    g_closure_set_marshal(c, [](GClosure *c, GValue *result, guint, const GValue *values, gpointer, gpointer) {
        auto &f = *static_cast<F *>(c->data);
        if constexpr (std::is_invocable_v<F &>) { (void)result; (void)values; f(); }
        else f(values + 1, result);
    });
    return g_signal_connect_closure(object, signal, c, after);
}

// A piece of UI: a C++ object that its root widget owns. Coroutines started with launch() keep
// the root, and so the object, until they end.
class Part {
public:
    virtual ~Part() = default;
    GtkWidget *root = nullptr;

protected:
    void own(GtkWidget *w) {
        root = w;
        g_object_set_data_full(G_OBJECT(w), "sds-part", this, [](gpointer p) { delete static_cast<Part *>(p); });
    }
    // f: a function that returns Task<>. Its errors go to failed().
    template <class F> void launch(F f) {
        spawn([keep = Ref<GtkWidget>::keep(root), this, f = std::move(f)]() mutable -> Task<> {
            try { co_await f(); }
            catch (const Cancelled &) {}
            catch (const std::exception &e) { failed(e); }
        });
    }
    virtual void failed(const std::exception &e);
};

// A part that code holds on to while its dialog runs.
template <class P> struct Held {
    Ref<GtkWidget> keep;
    P *part;
    explicit Held(P *p) : keep(Ref<GtkWidget>::sink(p->root)), part(p) {}
    P *operator->() const { return part; }
};
template <class P, class... A> Held<P> make(A &&...args) { return Held<P>(new P(std::forward<A>(args)...)); }

// ---- Widgets ----

GtkWidget *label(const std::string &text, const char *css = nullptr, bool wrap = true); // at the start
void selectable(GtkWidget *label); // its text can be copied
GtkWidget *button(const std::string &text, const char *icon, std::function<void()> clicked);
GtkWidget *icon_button(const char *icon, const std::string &tooltip, std::function<void()> clicked);
GtkWidget *text_button(const std::string &text, std::function<void()> clicked, const char *css = nullptr);
GtkWidget *vbox(int spacing, std::initializer_list<GtkWidget *> children = {});
GtkWidget *hbox(int spacing, std::initializer_list<GtkWidget *> children = {});
GtkWidget *scrolled(GtkWidget *child);
GtkWidget *clamped(GtkWidget *child, int width = 640);
void margins(GtkWidget *w, int all);
void set_tooltip(GtkWidget *w, const std::string &text);
GtkWidget *group(const std::string &title = "", const std::string &description = "", std::initializer_list<GtkWidget *> rows = {});
void add(GtkWidget *group, GtkWidget *row);
GtkWidget *pref_page(std::initializer_list<GtkWidget *> groups);

struct Entry {
    GtkWidget *row = nullptr;
    std::string text() const { return gtk_editable_get_text(GTK_EDITABLE(row)); }
    std::string trimmed() const { return trim(text()); }
    void set(const std::string &s) const { gtk_editable_set_text(GTK_EDITABLE(row), s.c_str()); }
    void error(bool on) const; // red, until the text changes
};
Entry entry(const std::string &title, const std::string &value = "");
Entry password(const std::string &title);

struct Switch {
    GtkWidget *row = nullptr;
    bool active() const { return adw_switch_row_get_active(ADW_SWITCH_ROW(row)); }
    void set(bool on) const { adw_switch_row_set_active(ADW_SWITCH_ROW(row), on); }
};
Switch switch_row(const std::string &title, const std::string &subtitle = "", bool active = false);

struct Choice { std::string value, text; };
struct Combo {
    GtkWidget *row = nullptr;
    std::shared_ptr<std::vector<Choice>> choices = std::make_shared<std::vector<Choice>>();
    std::string value() const;
    std::string text() const;
    void set(const std::string &value) const; // adds one that is not in the list
    void fill(std::vector<Choice> c) const;
    void changed(std::function<void()> f) const { on(row, "notify::selected", std::move(f)); }
};
Combo combo(const std::string &title, std::vector<Choice> choices, const std::string &value = "");
// The same as a plain drop-down, for bars and lists.
Combo dropdown(std::vector<Choice> choices, const std::string &value = "");
std::vector<Choice> value_choices(const std::string &kind, const std::vector<std::string> &values, std::optional<std::string> empty = {});

struct Check {
    GtkWidget *row = nullptr, *check = nullptr;
    bool active() const { return gtk_check_button_get_active(GTK_CHECK_BUTTON(check)); }
    void set(bool on) const { gtk_check_button_set_active(GTK_CHECK_BUTTON(check), on); }
    void changed(std::function<void()> f) const { on(check, "toggled", std::move(f)); }
};
Check check_row(const std::string &title, const std::string &subtitle = "", bool active = false, const Check *radio_of = nullptr);

// Name and value, which can be selected and copied.
GtkWidget *info_row(const std::string &title, const std::string &value);
void set_info(GtkWidget *row, const std::string &value);

// ---- Questions ----

GtkWindow *window_of(GtkWidget *w);
Task<bool> ask(GtkWidget *parent, std::string title, std::string text, std::string action, bool destructive = false, GtkWidget *extra = nullptr);
Task<> tell(GtkWidget *parent, std::string title, std::string text);
void show_text(GtkWidget *parent, const std::string &title, const std::string &text);
void toast(GtkWidget *near, const std::string &text);
void copy_text(GtkWidget *w, const std::string &text);
void open_uri(GtkWidget *w, const std::string &uri);

struct Filter { std::string name; std::vector<std::string> suffixes; }; // no suffix: every file
// Turns "Name (*.a)|*.a|All|*.*" of the language files into filters.
std::vector<Filter> filters(const std::string &text);
Task<std::string> open_file(GtkWidget *parent, std::string title, std::vector<Filter> f); // empty: cancelled
Task<std::string> save_file(GtkWidget *parent, std::string title, std::string name, std::vector<Filter> f);
bool file_dialog_open();
extern std::function<std::string(bool save)> file_answer; // for tests: instead of the file dialog

// Lets files with these suffixes be dropped on a widget.
void accept_files(GtkWidget *w, std::vector<std::string> suffixes, std::function<void(std::string)> dropped);

// ---- Dialogs ----

// A dialog with Cancel and one other button. accept() does the work; it throws to show an error
// and keep the dialog open.
class Dialog : public Part {
public:
    Dialog(const std::string &title, const std::string &action, int width = 520, int height = -1);
    Task<bool> run(GtkWidget *parent); // true: accepted
    bool accepted = false;

protected:
    AdwDialog *dialog;
    AdwToolbarView *view;
    GtkWidget *header, *title_widget, *cancel_button, *ok_button;
    void content(GtkWidget *w);
    void set_title(const std::string &title, const std::string &subtitle = "");
    void show_error(const std::string &text); // empty: hides it
    void set_busy(bool on);
    bool busy() const { return busy_; }
    void close(bool accept);
    void press(); // the action button
    virtual Task<> accept() { co_return; }
    virtual void opened() {}
    virtual void dismissed() {}      // after it closed
    virtual bool may_close() { return !busy_; }
    void failed(const std::exception &e) override { show_error(describe_error(e)); }

private:
    GtkWidget *error_, *error_label_, *spinner_, *body_;
    Deferred<bool> done_;
    bool busy_ = false;
};

// A Dialog with tabs.
class TabDialog : public Dialog {
public:
    TabDialog(const std::string &title, const std::string &action, int width = 660, int height = 640);

protected:
    AdwViewStack *tabs;
    void tab(const std::string &title, const char *icon, GtkWidget *w);
    // The page of the original with every field: the object as JSON, to read and copy.
    void json_tab(const std::string &section, const Json &value);
};

// Steps with Back and Next.
class Wizard : public Dialog {
public:
    Wizard(const std::string &section, int width = 640, int height = 620);

protected:
    struct Step { std::string title, description; GtkWidget *widget; std::string next; };
    const std::string section_;
    std::vector<Step> steps;
    size_t at = 0;
    GtkWidget *back_button;
    GtkWidget *step(const std::string &title, const std::string &description, GtkWidget *w, const std::string &next = "");
    void welcome(); // the first page, from lblWelcomeTitle, lblWelcome
    void go(size_t n);
    // Checks a page before Next leaves it: throws, or gives the next page.
    virtual Task<size_t> leave(size_t n) { co_return n + 1; }
    virtual size_t before(size_t n) { return n - 1; }
    virtual void entered(size_t) {}
    virtual bool can_go_back(size_t n) { return n > 0; }
    Task<> accept() override;
    void opened() override { go(0); }
    void set_next(const std::string &text, bool sensitive = true);

private:
    GtkWidget *stack_, *heading_, *intro_;
    void previous();
};

// A list of short lines, for reviews and results.
GtkWidget *bullet_list(const std::vector<std::string> &lines);

// Runs work that reports a percentage, in a dialog that can cancel it.
Task<> transfer(GtkWidget *parent, std::string title, std::string text, std::function<Task<>(Progress, Cancel)> work);

} // namespace sds
