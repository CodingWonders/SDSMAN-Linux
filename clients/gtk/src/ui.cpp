// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.hpp"

namespace sds {

void Part::failed(const std::exception &e) {
    spawn([keep = Ref<GtkWidget>::keep(root), text = describe_error(e)] { return tell(keep.get(), "", text); });
}

// ---- Widgets ----

GtkWidget *label(const std::string &text, const char *css, bool wrap) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_wrap(GTK_LABEL(l), wrap);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    if (css)
        for (auto &c : split(css, " ")) gtk_widget_add_css_class(l, c.c_str());
    return l;
}
void selectable(GtkWidget *l) {
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    // GTK selects everything when the keyboard focus arrives, which looks like a mistake.
    on(l, "notify::has-focus", [l] { if (gtk_widget_has_focus(l)) on_main([k = Ref<GtkWidget>::keep(l)] { gtk_label_select_region(GTK_LABEL(k.get()), 0, 0); }); });
}
GtkWidget *button(const std::string &text, const char *icon, std::function<void()> clicked) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *c = adw_button_content_new();
    adw_button_content_set_label(ADW_BUTTON_CONTENT(c), text.c_str());
    adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(c), icon);
    adw_button_content_set_can_shrink(ADW_BUTTON_CONTENT(c), TRUE);
    gtk_button_set_child(GTK_BUTTON(b), c);
    on(b, "clicked", std::move(clicked));
    return b;
}
GtkWidget *icon_button(const char *icon, const std::string &tooltip, std::function<void()> clicked) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    set_tooltip(b, tooltip);
    on(b, "clicked", std::move(clicked));
    return b;
}
GtkWidget *text_button(const std::string &text, std::function<void()> clicked, const char *css) {
    GtkWidget *b = gtk_button_new_with_label(text.c_str());
    if (css)
        for (auto &c : split(css, " ")) gtk_widget_add_css_class(b, c.c_str());
    on(b, "clicked", std::move(clicked));
    return b;
}
static GtkWidget *box(GtkOrientation o, int spacing, std::initializer_list<GtkWidget *> children) {
    GtkWidget *b = gtk_box_new(o, spacing);
    for (auto *c : children) gtk_box_append(GTK_BOX(b), c);
    return b;
}
GtkWidget *vbox(int spacing, std::initializer_list<GtkWidget *> children) { return box(GTK_ORIENTATION_VERTICAL, spacing, children); }
GtkWidget *hbox(int spacing, std::initializer_list<GtkWidget *> children) { return box(GTK_ORIENTATION_HORIZONTAL, spacing, children); }
GtkWidget *scrolled(GtkWidget *child) {
    GtkWidget *s = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(s), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), child);
    gtk_widget_set_vexpand(s, TRUE);
    return s;
}
GtkWidget *clamped(GtkWidget *child, int width) {
    GtkWidget *c = adw_clamp_new();
    adw_clamp_set_maximum_size(ADW_CLAMP(c), width);
    adw_clamp_set_child(ADW_CLAMP(c), child);
    return c;
}
void margins(GtkWidget *w, int n) {
    gtk_widget_set_margin_top(w, n);
    gtk_widget_set_margin_bottom(w, n);
    gtk_widget_set_margin_start(w, n);
    gtk_widget_set_margin_end(w, n);
}
void set_tooltip(GtkWidget *w, const std::string &text) {
    gtk_widget_set_tooltip_text(w, text.empty() ? nullptr : text.c_str());
    if (!text.empty()) gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, text.c_str(), -1);
}

GtkWidget *group(const std::string &title, const std::string &description, std::initializer_list<GtkWidget *> rows) {
    GtkWidget *g = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(g), escape(title).c_str());
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(g), escape(description).c_str());
    for (auto *r : rows) add(g, r);
    return g;
}
void add(GtkWidget *g, GtkWidget *row) { adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), row); }
GtkWidget *pref_page(std::initializer_list<GtkWidget *> groups) {
    GtkWidget *b = vbox(24);
    margins(b, 18);
    for (auto *g : groups) gtk_box_append(GTK_BOX(b), g);
    return scrolled(clamped(b));
}

static void row_title(GtkWidget *row, const std::string &title, const std::string &subtitle = "") {
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title.c_str());
    if (ADW_IS_ACTION_ROW(row)) {
        adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 0);
        adw_action_row_set_subtitle_lines(ADW_ACTION_ROW(row), 0);
        if (!subtitle.empty()) adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle.c_str());
    }
}

void Entry::error(bool on) const {
    if (on) gtk_widget_add_css_class(row, "error");
    else gtk_widget_remove_css_class(row, "error");
}
static Entry finish_entry(GtkWidget *row, const std::string &title) {
    row_title(row, title);
    on(row, "changed", [row] { gtk_widget_remove_css_class(row, "error"); });
    Entry e;
    e.row = row;
    return e;
}
Entry entry(const std::string &title, const std::string &value) {
    Entry e = finish_entry(adw_entry_row_new(), title);
    e.set(value);
    return e;
}
Entry password(const std::string &title) { return finish_entry(adw_password_entry_row_new(), title); }

Switch switch_row(const std::string &title, const std::string &subtitle, bool active) {
    Switch s;
    s.row = adw_switch_row_new();
    row_title(s.row, title, subtitle);
    s.set(active);
    return s;
}

static guint selected(GtkWidget *w) { return ADW_IS_COMBO_ROW(w) ? adw_combo_row_get_selected(ADW_COMBO_ROW(w)) : gtk_drop_down_get_selected(GTK_DROP_DOWN(w)); }
std::string Combo::value() const { guint i = selected(row); return i < choices->size() ? (*choices)[i].value : ""; }
std::string Combo::text() const { guint i = selected(row); return i < choices->size() ? (*choices)[i].text : ""; }
void Combo::fill(std::vector<Choice> c) const {
    std::string old = value();
    *choices = std::move(c);
    GtkStringList *l = gtk_string_list_new(nullptr);
    guint keep = 0;
    for (guint i = 0; i < choices->size(); i++) {
        gtk_string_list_append(l, (*choices)[i].text.c_str());
        if ((*choices)[i].value == old) keep = i;
    }
    if (ADW_IS_COMBO_ROW(row)) {
        // Long texts go under the title, where they are not cut. Set before the model, or the first one is not shown.
        if (std::ranges::any_of(*choices, [](auto &i) { return g_utf8_strlen(i.text.c_str(), -1) > 22; })) adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(row), TRUE);
        adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(l));
        adw_combo_row_set_selected(ADW_COMBO_ROW(row), keep);
    } else {
        gtk_drop_down_set_model(GTK_DROP_DOWN(row), G_LIST_MODEL(l));
        gtk_drop_down_set_selected(GTK_DROP_DOWN(row), keep);
    }
    g_object_unref(l);
}
void Combo::set(const std::string &v) const {
    guint i = 0;
    while (i < choices->size() && (*choices)[i].value != v) i++;
    if (i == choices->size()) {
        auto more = *choices;
        more.push_back({v, v});
        fill(std::move(more));
    }
    if (ADW_IS_COMBO_ROW(row)) adw_combo_row_set_selected(ADW_COMBO_ROW(row), i);
    else gtk_drop_down_set_selected(GTK_DROP_DOWN(row), i);
}
static void searchable(GtkWidget *w, size_t n) {
    if (n < 12) return;
    GtkExpression *e = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, nullptr, "string");
    if (ADW_IS_COMBO_ROW(w)) {
        adw_combo_row_set_expression(ADW_COMBO_ROW(w), e);
        adw_combo_row_set_enable_search(ADW_COMBO_ROW(w), TRUE);
    } else {
        gtk_drop_down_set_expression(GTK_DROP_DOWN(w), e);
        gtk_drop_down_set_enable_search(GTK_DROP_DOWN(w), TRUE);
    }
    gtk_expression_unref(e);
}
Combo combo(const std::string &title, std::vector<Choice> choices, const std::string &value) {
    Combo c;
    c.row = adw_combo_row_new();
    row_title(c.row, title);
    searchable(c.row, choices.size());
    c.fill(std::move(choices));
    if (!value.empty()) c.set(value);
    return c;
}
Combo dropdown(std::vector<Choice> choices, const std::string &value) {
    Combo c;
    c.row = gtk_drop_down_new(nullptr, nullptr);
    gtk_widget_set_valign(c.row, GTK_ALIGN_CENTER);
    searchable(c.row, choices.size());
    c.fill(std::move(choices));
    if (!value.empty()) c.set(value);
    return c;
}
std::vector<Choice> value_choices(const std::string &kind, const std::vector<std::string> &values, std::optional<std::string> empty) {
    std::vector<Choice> r;
    if (empty) r.push_back({"", *empty});
    for (auto &v : values) r.push_back({v, value_text(kind, v)});
    return r;
}

Check check_row(const std::string &title, const std::string &subtitle, bool active, const Check *radio_of) {
    Check c;
    c.row = adw_action_row_new();
    row_title(c.row, title, subtitle);
    c.check = gtk_check_button_new();
    gtk_widget_set_valign(c.check, GTK_ALIGN_CENTER);
    if (radio_of) gtk_check_button_set_group(GTK_CHECK_BUTTON(c.check), GTK_CHECK_BUTTON(radio_of->check));
    adw_action_row_add_prefix(ADW_ACTION_ROW(c.row), c.check);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(c.row), c.check);
    c.set(active);
    return c;
}

GtkWidget *info_row(const std::string &title, const std::string &value) {
    GtkWidget *r = adw_action_row_new();
    row_title(r, title);
    gtk_widget_add_css_class(r, "property");
    adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(r), TRUE);
    set_info(r, value);
    return r;
}
void set_info(GtkWidget *row, const std::string &value) {
    const char *old = adw_action_row_get_subtitle(ADW_ACTION_ROW(row));
    std::string text = value.empty() ? "–" : value;
    if (!old || text != old) adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text.c_str());
}

// ---- Questions ----

GtkWindow *window_of(GtkWidget *w) {
    GtkRoot *r = w ? gtk_widget_get_root(w) : nullptr;
    if (r && GTK_IS_WINDOW(r)) return GTK_WINDOW(r);
    GApplication *a = g_application_get_default();
    return a ? gtk_application_get_active_window(GTK_APPLICATION(a)) : nullptr;
}
// Where to present a dialog: the widget itself may have left the window meanwhile.
static GtkWidget *shown(GtkWidget *w) { return w && gtk_widget_get_root(w) ? w : GTK_WIDGET(window_of(w)); }

Task<bool> ask(GtkWidget *parent, std::string title, std::string text, std::string action, bool destructive, GtkWidget *extra) {
    AdwAlertDialog *d = ADW_ALERT_DIALOG(adw_alert_dialog_new(title.empty() ? nullptr : title.c_str(), text.c_str()));
    if (extra) adw_alert_dialog_set_extra_child(d, extra);
    if (!action.empty()) {
        adw_alert_dialog_add_response(d, "cancel", L("MessageBox", "Cancel.Button").c_str());
        adw_alert_dialog_add_response(d, "ok", action.c_str());
        adw_alert_dialog_set_response_appearance(d, "ok", destructive ? ADW_RESPONSE_DESTRUCTIVE : ADW_RESPONSE_SUGGESTED);
        adw_alert_dialog_set_default_response(d, destructive ? "cancel" : "ok");
    } else {
        adw_alert_dialog_add_response(d, "cancel", L("MessageBox", "OK.Button").c_str());
        adw_alert_dialog_set_default_response(d, "cancel");
    }
    adw_alert_dialog_set_close_response(d, "cancel");
    Deferred<bool> done;
    on(d, "response", [done](const GValue *v, GValue *) { done.set(g_strcmp0(g_value_get_string(v), "ok") == 0); });
    adw_dialog_present(ADW_DIALOG(d), shown(parent));
    co_return co_await done;
}
Task<> tell(GtkWidget *parent, std::string title, std::string text) { (void)co_await ask(parent, std::move(title), std::move(text), ""); }

static GtkWidget *mono_view(const std::string &text) {
    GtkWidget *v = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(v), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(v), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v), 12);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(v), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(v), 12);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(v), 12);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(v)), text.c_str(), int(text.size()));
    return v;
}
void show_text(GtkWidget *parent, const std::string &title, const std::string &text) {
    AdwDialog *d = adw_dialog_new();
    adw_dialog_set_title(d, title.c_str());
    adw_dialog_set_content_width(d, 640);
    adw_dialog_set_content_height(d, 520);
    GtkWidget *v = adw_toolbar_view_new(), *h = adw_header_bar_new();
    adw_header_bar_pack_start(ADW_HEADER_BAR(h), icon_button("edit-copy-symbolic", T("TextViewerDialog", "btnCopy.Text"), [d, text] { copy_text(GTK_WIDGET(d), text); }));
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(v), h);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(v), scrolled(mono_view(text)));
    adw_dialog_set_child(d, v);
    adw_dialog_present(d, shown(parent));
}
void toast(GtkWidget *near, const std::string &text) {
    GtkWidget *o = near ? gtk_widget_get_ancestor(near, ADW_TYPE_TOAST_OVERLAY) : nullptr;
    if (!o) return;
    AdwToast *t = adw_toast_new("");
    adw_toast_set_use_markup(t, FALSE);
    adw_toast_set_title(t, text.c_str());
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(o), t);
}
void copy_text(GtkWidget *w, const std::string &text) { gdk_clipboard_set_text(gtk_widget_get_clipboard(w), text.c_str()); }
void open_uri(GtkWidget *w, const std::string &uri) {
    GtkUriLauncher *l = gtk_uri_launcher_new(uri.c_str());
    spawn([l = Ref<GtkUriLauncher>::take(l), keep = Ref<GtkWidget>::keep(w), uri]() -> Task<> {
        auto r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { gtk_uri_launcher_launch(l.get(), window_of(keep.get()), nullptr, cb, d); });
        GError *e = nullptr;
        if (!gtk_uri_launcher_launch_finish(l.get(), r.get(), &e) && !g_error_matches(e, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
            co_await tell(keep.get(), "", T("AboutDialog", "CouldNotOpen.Label", {uri, take_error(e)}));
        g_clear_error(&e);
    });
}

std::vector<Filter> filters(const std::string &text) {
    std::vector<Filter> r;
    auto parts = split(text, "|");
    for (size_t i = 0; i + 1 < parts.size(); i += 2) {
        Filter f{parts[i], {}};
        for (auto &p : split(parts[i + 1], ";"))
            if (p.starts_with("*.") && p != "*.*") f.suffixes.push_back(p.substr(2));
        r.push_back(f);
    }
    return r;
}
static int file_dialogs = 0;
bool file_dialog_open() { return file_dialogs > 0; }
std::function<std::string(bool)> file_answer;
static Task<std::string> choose(GtkWidget *parent, std::string title, std::string name, std::vector<Filter> f, bool save) {
    if (file_answer) co_return file_answer(save);
    auto d = Ref<GtkFileDialog>::take(gtk_file_dialog_new());
    gtk_file_dialog_set_title(d.get(), title.c_str());
    GListStore *l = g_list_store_new(GTK_TYPE_FILE_FILTER);
    for (auto &i : f) {
        GtkFileFilter *x = gtk_file_filter_new();
        gtk_file_filter_set_name(x, i.name.c_str());
        for (auto &s : i.suffixes) gtk_file_filter_add_suffix(x, s.c_str());
        if (i.suffixes.empty()) gtk_file_filter_add_pattern(x, "*");
        g_list_store_append(l, x);
        g_object_unref(x);
    }
    gtk_file_dialog_set_filters(d.get(), G_LIST_MODEL(l));
    g_object_unref(l);
    if (save) gtk_file_dialog_set_initial_name(d.get(), name.c_str());
    file_dialogs++;
    auto r = co_await gio([&](GAsyncReadyCallback cb, gpointer p) {
        if (save) gtk_file_dialog_save(d.get(), window_of(parent), nullptr, cb, p);
        else gtk_file_dialog_open(d.get(), window_of(parent), nullptr, cb, p);
    });
    file_dialogs--;
    GError *e = nullptr;
    auto file = Ref<GFile>::take(save ? gtk_file_dialog_save_finish(d.get(), r.get(), &e) : gtk_file_dialog_open_finish(d.get(), r.get(), &e));
    if (!file) {
        bool quiet = g_error_matches(e, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) || g_error_matches(e, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED);
        std::string m = take_error(e);
        if (!quiet) throw std::runtime_error(m);
        co_return "";
    }
    char *p = g_file_get_path(file.get());
    std::string path = p ? p : "";
    g_free(p);
    co_return path;
}
Task<std::string> open_file(GtkWidget *parent, std::string title, std::vector<Filter> f) { return choose(parent, std::move(title), "", std::move(f), false); }
Task<std::string> save_file(GtkWidget *parent, std::string title, std::string name, std::vector<Filter> f) { return choose(parent, std::move(title), std::move(name), std::move(f), true); }

void accept_files(GtkWidget *w, std::vector<std::string> suffixes, std::function<void(std::string)> dropped) {
    GtkDropTarget *t = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    on(t, "drop", [suffixes, dropped](const GValue *v, GValue *result) {
        auto *files = static_cast<GSList *>(g_value_get_boxed(static_cast<const GValue *>(g_value_get_boxed(v))));
        gboolean ok = FALSE;
        if (files && !files->next) {
            char *p = g_file_get_path(G_FILE(files->data));
            std::string path = p ? p : "";
            g_free(p);
            for (auto &s : suffixes)
                if (lower(path).ends_with("." + s)) ok = TRUE;
            if (ok) on_main([dropped, path] { dropped(path); });
        }
        if (result) g_value_set_boolean(result, ok);
    });
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(t));
}

// ---- Dialogs ----

Dialog::Dialog(const std::string &title, const std::string &action, int width, int height) {
    dialog = adw_dialog_new();
    adw_dialog_set_content_width(dialog, width);
    if (height > 0) adw_dialog_set_content_height(dialog, height);
    view = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    header = adw_header_bar_new();
    title_widget = adw_window_title_new("", "");
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), title_widget);
    adw_header_bar_set_show_start_title_buttons(ADW_HEADER_BAR(header), FALSE);
    adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(header), FALSE);
    cancel_button = text_button(T("MessageBox", action.empty() ? "OK.Button" : "Cancel.Button"), [this] { adw_dialog_close(dialog); });
    if (action.empty()) gtk_button_set_label(GTK_BUTTON(cancel_button), T("JobPropertiesDialog", "btnClose.Text").c_str());
    ok_button = text_button(action, [this] { press(); }, "suggested-action");
    spinner_ = adw_spinner_new();
    gtk_widget_set_visible(spinner_, FALSE);
    if (action.empty()) {
        adw_header_bar_pack_end(ADW_HEADER_BAR(header), cancel_button);
        g_object_ref_sink(ok_button); // not shown, but there for the code that uses it
        g_object_set_data_full(G_OBJECT(dialog), "sds-unused", ok_button, g_object_unref);
    } else {
        adw_header_bar_pack_start(ADW_HEADER_BAR(header), cancel_button);
        adw_header_bar_pack_end(ADW_HEADER_BAR(header), ok_button);
        adw_dialog_set_default_widget(dialog, ok_button);
    }
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), spinner_);
    adw_toolbar_view_add_top_bar(view, header);
    error_label_ = label("", "error");
    selectable(error_label_);
    gtk_widget_set_margin_start(error_label_, 18);
    gtk_widget_set_margin_end(error_label_, 18);
    gtk_widget_set_margin_top(error_label_, 6);
    gtk_widget_set_margin_bottom(error_label_, 6);
    error_ = gtk_revealer_new();
    gtk_revealer_set_child(GTK_REVEALER(error_), error_label_);
    adw_toolbar_view_add_top_bar(view, error_);
    body_ = adw_toast_overlay_new();
    adw_toolbar_view_set_content(view, body_);
    adw_dialog_set_child(dialog, GTK_WIDGET(view));
    set_title(title);
    own(GTK_WIDGET(dialog));
    on(dialog, "closed", [this] { done_.set(accepted); dismissed(); });
    adw_dialog_set_can_close(dialog, FALSE);
    on(dialog, "close-attempt", [this] { if (may_close()) adw_dialog_force_close(dialog); });
}

void Dialog::content(GtkWidget *w) { adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(body_), w); }
void Dialog::set_title(const std::string &title, const std::string &subtitle) {
    adw_dialog_set_title(dialog, title.c_str());
    adw_window_title_set_title(ADW_WINDOW_TITLE(title_widget), title.c_str());
    adw_window_title_set_subtitle(ADW_WINDOW_TITLE(title_widget), subtitle.c_str());
}
void Dialog::show_error(const std::string &text) {
    if (!text.empty()) gtk_label_set_text(GTK_LABEL(error_label_), text.c_str());
    gtk_revealer_set_reveal_child(GTK_REVEALER(error_), !text.empty());
}
void Dialog::set_busy(bool on) {
    busy_ = on;
    gtk_widget_set_visible(spinner_, on);
    gtk_widget_set_sensitive(ok_button, !on);
    gtk_widget_set_sensitive(body_, !on);
}
void Dialog::close(bool accept) {
    accepted = accept;
    adw_dialog_force_close(dialog);
}
void Dialog::press() {
    if (busy_ || !gtk_widget_get_sensitive(ok_button)) return;
    show_error("");
    set_busy(true);
    launch([this]() -> Task<> {
        try {
            co_await accept();
        } catch (...) {
            set_busy(false);
            throw;
        }
        if (busy_) set_busy(false); // a wizard's next page may have disabled the button since
    });
}
Task<bool> Dialog::run(GtkWidget *parent) {
    auto keep = Ref<GtkWidget>::keep(root);
    adw_dialog_present(dialog, shown(parent));
    opened();
    co_return co_await done_;
}

TabDialog::TabDialog(const std::string &title, const std::string &action, int width, int height) : Dialog(title, action, width, height) {
    tabs = ADW_VIEW_STACK(adw_view_stack_new());
    GtkWidget *s = adw_view_switcher_new();
    adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(s), tabs);
    adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(s), ADW_VIEW_SWITCHER_POLICY_WIDE);
    gtk_widget_set_halign(s, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_bottom(s, 6);
    adw_toolbar_view_add_top_bar(view, s);
    content(GTK_WIDGET(tabs));
}
void TabDialog::tab(const std::string &title, const char *icon, GtkWidget *w) { adw_view_stack_add_titled_with_icon(tabs, w, nullptr, title.c_str(), icon); }
void TabDialog::json_tab(const std::string &section, const Json &value) {
    std::string text = value.dump(true);
    GtkWidget *copy = button(T(section, "btnCopyJson.Text"), "edit-copy-symbolic", [this, text] { copy_text(root, text); });
    gtk_widget_set_halign(copy, GTK_ALIGN_END);
    GtkWidget *s = scrolled(mono_view(text));
    gtk_widget_add_css_class(s, "card");
    GtkWidget *b = vbox(12, {s, copy});
    margins(b, 18);
    tab(T(section, "tpAllSettings.Text"), "text-x-generic-symbolic", b);
}

// ---- Wizards ----

Wizard::Wizard(const std::string &section, int width, int height)
    : Dialog(T(section, "Form.Text"), L(section, "btnNext.Text"), width, height), section_(section) {
    back_button = text_button(L(section, "btnBack.Text"), [this] { previous(); });
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), back_button);
    heading_ = label("", "title-2");
    intro_ = label("", "dim-label");
    GtkWidget *top = vbox(6, {heading_, intro_});
    margins(top, 18);
    gtk_widget_set_margin_bottom(top, 0);
    stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_vhomogeneous(GTK_STACK(stack_), FALSE);
    gtk_widget_set_vexpand(stack_, TRUE);
    content(vbox(0, {clamped(top), stack_}));
}
GtkWidget *Wizard::step(const std::string &title, const std::string &description, GtkWidget *w, const std::string &next) {
    steps.push_back({title, description, w, next});
    gtk_stack_add_named(GTK_STACK(stack_), w, std::to_string(steps.size() - 1).c_str());
    return w;
}
void Wizard::welcome() {
    step(T(section_, "lblWelcomeTitle.Text"), "", loc::has(section_, "lblWelcome.Text") ? pref_page({label(T(section_, "lblWelcome.Text")), label(T(section_, "lblWelcomeNext.Text"), "dim-label")}) : pref_page({label(T(section_, "lblWelcomeNext.Text"), "dim-label")}));
}
void Wizard::go(size_t n) {
    at = n;
    auto &s = steps[n];
    gtk_label_set_text(GTK_LABEL(heading_), s.title.c_str());
    gtk_label_set_text(GTK_LABEL(intro_), s.description.c_str());
    gtk_widget_set_visible(intro_, !s.description.empty());
    gtk_stack_set_visible_child(GTK_STACK(stack_), s.widget);
    gtk_widget_set_visible(back_button, can_go_back(n));
    set_next(s.next.empty() ? L(section_, "btnNext.Text") : s.next);
    show_error("");
    entered(n);
    // The first field, or Next where there is none.
    if (!gtk_widget_child_focus(s.widget, GTK_DIR_TAB_FORWARD)) gtk_widget_grab_focus(ok_button);
}
void Wizard::set_next(const std::string &text, bool sensitive) {
    gtk_button_set_label(GTK_BUTTON(ok_button), text.c_str());
    gtk_widget_set_sensitive(ok_button, sensitive && !busy());
}
void Wizard::previous() { if (!busy() && can_go_back(at)) go(before(at)); }
Task<> Wizard::accept() {
    size_t next = co_await leave(at);
    set_busy(false);
    if (accepted) co_return;
    if (next < steps.size()) go(next);
    else close(true);
}

GtkWidget *bullet_list(const std::vector<std::string> &lines) {
    GtkWidget *b = vbox(8);
    for (auto &l : lines) {
        GtkWidget *w = label(l);
        selectable(w);
        gtk_widget_set_can_focus(w, FALSE);
        gtk_box_append(GTK_BOX(b), w);
    }
    return b;
}

// ---- Transfers ----

namespace {
class TransferDialog : public Dialog {
    GtkWidget *bar_ = gtk_progress_bar_new();
    std::function<Task<>(Progress, Cancel)> work_;
    Cancel cancel_ = new_cancel();
    bool running_ = true;

public:
    std::exception_ptr error;
    TransferDialog(const std::string &title, const std::string &text, std::function<Task<>(Progress, Cancel)> work)
        : Dialog(title, "", 420), work_(std::move(work)) {
        gtk_button_set_label(GTK_BUTTON(cancel_button), T("TransferProgressDialog", "btnCancel.Text").c_str());
        gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(bar_), TRUE);
        GtkWidget *b = vbox(12, {label(text), bar_});
        margins(b, 18);
        content(b);
    }
    void opened() override {
        launch([this]() -> Task<> {
            try {
                co_await work_([this](int p) { gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), p / 100.0); }, cancel_);
            } catch (...) { error = std::current_exception(); }
            running_ = false;
            close(!error);
        });
    }
    bool may_close() override {
        if (running_) g_cancellable_cancel(cancel_.get());
        return !running_;
    }
};
} // namespace

Task<> transfer(GtkWidget *parent, std::string title, std::string text, std::function<Task<>(Progress, Cancel)> work) {
    auto d = make<TransferDialog>(title, text, std::move(work));
    (void)co_await d->run(parent);
    if (d->error) std::rethrow_exception(d->error);
}

} // namespace sds
