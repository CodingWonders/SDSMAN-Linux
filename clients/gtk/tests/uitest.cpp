// SPDX-License-Identifier: GPL-3.0-or-later
// Uses the real window against the mock server, the way a person would, and takes pictures.
//
//   sdsman-gtk-uitest SCENARIO OUTPUT PORT [HTTPS-PORT]      (tests/run.sh starts it)
#include "gss.hpp"
#include "window.hpp"
#include <cstdio>
#include <filesystem>
#include <glib/gstdio.h>
#include <iostream>

using namespace sds;

namespace {

GtkWidget *window;
std::string output;
int port, https_port, pictures, problems;

void expect(bool good, const std::string &what) {
    if (good) return;
    problems++;
    std::cout << "FAILED: " << what << std::endl;
}

// ---- Looking ----

GtkWidget *top() {
    AdwDialog *d = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    return d ? GTK_WIDGET(d) : window;
}
bool in_dialog() { return top() != window; }

GtkWidget *find(GtkWidget *w, const std::function<bool(GtkWidget *)> &is) {
    if (!gtk_widget_get_mapped(w)) return nullptr;
    if (is(w)) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c))
        if (GtkWidget *r = find(c, is)) return r;
    return nullptr;
}
std::string plain(const char *s) { return s ? s : ""; }
std::string text_of(GtkWidget *w) {
    if (ADW_IS_PREFERENCES_ROW(w)) return plain(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(w)));
    if (GTK_IS_CHECK_BUTTON(w)) return plain(gtk_check_button_get_label(GTK_CHECK_BUTTON(w)));
    if (!GTK_IS_BUTTON(w)) return "";
    GtkWidget *c = gtk_button_get_child(GTK_BUTTON(w));
    if (c && ADW_IS_BUTTON_CONTENT(c)) return plain(adw_button_content_get_label(ADW_BUTTON_CONTENT(c)));
    if (std::string l = plain(gtk_button_get_label(GTK_BUTTON(w))); !l.empty()) return l;
    return plain(gtk_widget_get_tooltip_text(w));
}
void collect(GtkWidget *w, std::string &into) {
    if (!gtk_widget_get_mapped(w)) return;
    if (GTK_IS_LABEL(w)) into += plain(gtk_label_get_text(GTK_LABEL(w))) + "\n";
    if (GTK_IS_TEXT_VIEW(w)) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
        GtkTextIter from, to;
        gtk_text_buffer_get_bounds(b, &from, &to);
        char *t = gtk_text_buffer_get_text(b, &from, &to, FALSE);
        into += plain(t) + "\n";
        g_free(t);
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) collect(c, into);
}
std::string all_text() {
    std::string s;
    collect(top(), s);
    return s;
}
bool shows(const std::string &text) { return all_text().find(text) != std::string::npos; }
GtkColumnView *grid() { return reinterpret_cast<GtkColumnView *>(find(top(), [](GtkWidget *w) { return bool(GTK_IS_COLUMN_VIEW(w)); })); }
int rows() { return grid() ? int(g_list_model_get_n_items(G_LIST_MODEL(gtk_column_view_get_model(grid())))) : 0; }

bool listed(const std::string &text) { // in the list, whether it is scrolled there or not
    bool found = false;
    for (int i = 0; i < rows(); i++) {
        gpointer o = g_list_model_get_item(G_LIST_MODEL(gtk_column_view_get_model(grid())), guint(i));
        found = found || row_json(o).dump().find(text) != std::string::npos;
        g_object_unref(o);
    }
    return found;
}

Task<> settle(int ms = 350) { co_await sleep_ms(guint(ms)); }
Task<bool> until(std::function<bool()> there, std::string what, int ms = 12000) {
    for (int t = 0; t < ms; t += 50) {
        if (there()) co_return true;
        co_await sleep_ms(50);
    }
    // The rest makes no sense without it.
    throw std::runtime_error("waiting for " + what);
}

// Measures of a picture of the window, for texts that are cut and widgets outside of it.
Task<> shot(std::string name) {
    co_await settle();
    GdkPaintable *p = gtk_widget_paintable_new(window);
    double w = gdk_paintable_get_intrinsic_width(p), h = gdk_paintable_get_intrinsic_height(p);
    GtkSnapshot *s = gtk_snapshot_new();
    gdk_paintable_snapshot(p, s, w, h);
    g_object_unref(p);
    GskRenderNode *node = gtk_snapshot_free_to_node(s);
    char file[32];
    g_snprintf(file, sizeof file, "/%03d-", ++pictures);
    if (!node) { expect(false, "picture " + name); co_return; }
    graphene_rect_t area = GRAPHENE_RECT_INIT(0, 0, float(w), float(h));
    GdkTexture *t = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, &area);
    gdk_texture_save_to_png(t, (output + file + name + ".png").c_str());
    g_object_unref(t);
    gsk_render_node_unref(node);
}

// ---- Doing ----

Task<> click(std::string text) {
    GtkWidget *found = nullptr;
    auto is = [&](GtkWidget *w) { return GTK_IS_BUTTON(w) && gtk_widget_is_sensitive(w) && text_of(w) == text; };
    co_await until([&] { return (found = find(top(), is)) != nullptr; }, "button " + text);
    if (found) g_signal_emit_by_name(found, "clicked");
    co_await settle();
}
bool enabled(const std::string &text) { // a button that can be pressed
    return find(top(), [&](GtkWidget *w) { return GTK_IS_BUTTON(w) && gtk_widget_is_sensitive(w) && text_of(w) == text; }) != nullptr;
}
GtkWidget *row(const std::string &title) {
    return find(top(), [&](GtkWidget *w) { return ADW_IS_PREFERENCES_ROW(w) && text_of(w).starts_with(title); });
}
void type(const std::string &title, const std::string &text) {
    GtkWidget *r = row(title);
    if (!r || !GTK_IS_EDITABLE(r)) { expect(false, "field " + title); return; }
    gtk_editable_set_text(GTK_EDITABLE(r), text.c_str());
}
void turn(const std::string &title, bool on) {
    GtkWidget *r = row(title);
    if (r && ADW_IS_SWITCH_ROW(r)) adw_switch_row_set_active(ADW_SWITCH_ROW(r), on);
    else if (r && ADW_IS_ACTION_ROW(r) && adw_action_row_get_activatable_widget(ADW_ACTION_ROW(r))) gtk_widget_activate(adw_action_row_get_activatable_widget(ADW_ACTION_ROW(r)));
    else expect(false, "switch " + title);
}
void choose(const std::string &title, guint n) {
    GtkWidget *r = row(title);
    if (r && ADW_IS_COMBO_ROW(r)) adw_combo_row_set_selected(ADW_COMBO_ROW(r), n);
    else expect(false, "list " + title);
}
// The rows that have one of these texts.
Task<> select(std::vector<std::string> texts) {
    GtkSelectionModel *m = nullptr;
    int found = 0;
    co_await until([&] {
        if (!grid()) return false;
        m = gtk_column_view_get_model(grid());
        gtk_selection_model_unselect_all(m);
        found = 0;
        for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(m)); i++) {
            gpointer o = g_list_model_get_item(G_LIST_MODEL(m), i);
            std::string all = row_json(o).dump();
            for (auto &t : texts) if (all.find("\"" + t + "\"") != std::string::npos) { gtk_selection_model_select_item(m, i, FALSE); found++; break; }
            g_object_unref(o);
        }
        return found > 0;
    }, "row " + texts[0]);
    co_await settle(150);
}
bool activate(GtkWidget *w, const std::string &name) {
    if (!gtk_widget_get_mapped(w)) return false;
    if (gtk_widget_activate_action(w, name.c_str(), nullptr)) return true;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) if (activate(c, name)) return true;
    return false;
}
Task<> act(std::string id) {
    bool ok = co_await until([&] { return activate(window, "page." + id); }, "action " + id, 4000);
    (void)ok;
    co_await settle();
}
Task<> go(std::string key) {
    GtkWidget *r = nullptr;
    co_await until([&] {
        r = find(window, [&](GtkWidget *w) { return GTK_IS_LIST_BOX_ROW(w) && key == plain(static_cast<const char *>(g_object_get_data(G_OBJECT(w), "key"))); });
        return r != nullptr;
    }, "page " + key);
    if (r) gtk_list_box_select_row(GTK_LIST_BOX(gtk_widget_get_parent(r)), GTK_LIST_BOX_ROW(r));
    co_await settle(600);
}
Task<> escape() {
    if (AdwDialog *d = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window))) adw_dialog_close(d);
    co_await settle();
}
Task<> gone(std::string what) { co_await until([] { return !in_dialog(); }, "the end of " + what); }

Task<> sign_in_as(std::string user, std::string password) {
    type("Server", "localhost");
    turn("Use HTTPS", false);
    type("Port", std::to_string(port));
    type("User name", user);
    type("Password", password);
    co_await click("Sign in");
}
Task<> start(std::string who) {
    co_await sign_in_as(who, who);
    co_await until([] { return shows("Needs attention"); }, "the overview");
    co_await settle(700);
}
Task<> look(std::string name, std::string which, std::string id) {
    if (!which.empty()) co_await select({which});
    co_await act(id);
    if (!co_await until(in_dialog, "dialog " + name, 5000)) co_return;
    co_await settle(400);
    co_await shot(name);
    // Its tabs, too.
    if (GtkWidget *w = find(top(), [](GtkWidget *w) { return bool(ADW_IS_VIEW_STACK(w)); })) {
        auto *pages = G_LIST_MODEL(adw_view_stack_get_pages(ADW_VIEW_STACK(w)));
        for (guint i = 1; i < g_list_model_get_n_items(pages); i++) {
            gtk_selection_model_select_item(GTK_SELECTION_MODEL(pages), i, TRUE);
            co_await shot(name + "-" + std::to_string(i + 1));
        }
        g_object_unref(pages);
    }
    co_await escape();
    co_await gone(name);
}
Task<> http_get(std::string path) { // of the mock server itself
    auto s = Ref<SoupSession>::take(soup_session_new());
    auto m = Ref<SoupMessage>::take(soup_message_new("GET", ("http://localhost:" + std::to_string(port) + path).c_str()));
    auto r = co_await gio([&](GAsyncReadyCallback cb, gpointer d) { soup_session_send_async(s.get(), m.get(), 0, nullptr, cb, d); });
    if (GInputStream *i = soup_session_send_finish(s.get(), r.get(), nullptr)) g_object_unref(i);
}

const std::vector<std::string> keys = {"Overview", "Settings", "Jobs", "Multicast", "ImageGroups", "ImageGroup:Windows 11", "DriverPackages", "DriverGroups", "DriverGroup:Latitude 7440", "Computers", "Pending", "ClientLogs"};
std::string file_name(std::string key) { return replace_all(replace_all(key, ":", "-"), " ", ""); }

#include "scenarios.inc"

} // namespace

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    g_unsetenv("GTK_THEME");
    std::string name = argv[1];
    output = argv[2];
    port = atoi(argv[3]);
    https_port = argc > 4 ? atoi(argv[4]) : 0;
    prefs().load();
    // The language comes from the environment, for the tour in others.
    prefs().language = g_getenv("SDSMAN_LANGUAGE") ? g_getenv("SDSMAN_LANGUAGE") : "en-US";
    prefs().color_mode = g_getenv("SDSMAN_COLORS") ? g_getenv("SDSMAN_COLORS") : "light";
    loc::init(prefs().language);
    AdwApplication *app = adw_application_new("net.codingwonders.SdsManager", G_APPLICATION_NON_UNIQUE);
    static std::function<Task<>()> scenario;
    for (auto &[n, f] : scenarios) if (n == name) scenario = f;
    if (!scenario) return 2;
    g_signal_connect(app, "activate", G_CALLBACK(+[](GApplication *app, gpointer) {
        window = (new Window(GTK_APPLICATION(app)))->root;
        gtk_window_present(GTK_WINDOW(window));
        spawn([app = Ref<GApplication>::keep(app)]() -> Task<> {
            co_await settle(500);
            std::string problem;
            try { co_await scenario(); }
            catch (const std::exception &e) { problem = e.what(); }
            if (!problem.empty()) {
                expect(false, problem);
                co_await shot("failed");
            }
            std::cout << problems << " problems, " << pictures << " pictures" << std::endl;
            while (in_dialog()) { adw_dialog_force_close(ADW_DIALOG(top())); co_await settle(); }
            gtk_window_close(GTK_WINDOW(window));
            co_await settle(1000);
            if (in_dialog()) std::cout << "FAILED: a question when closing: " << all_text() << std::endl;
        });
    }), nullptr);
    g_application_run(G_APPLICATION(app), 0, nullptr);
    g_object_unref(app);
    return problems ? 1 : 0;
}
