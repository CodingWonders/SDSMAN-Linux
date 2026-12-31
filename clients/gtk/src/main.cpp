// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.hpp"

int main(int argc, char **argv) {
    // Some desktops set a theme for GTK 3 here. With it libadwaita leaves its own style out, and dialogs are cut off.
    g_unsetenv("GTK_THEME");
    AdwApplication *app = adw_application_new("net.codingwonders.SdsManager", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "startup", G_CALLBACK(+[](GApplication *, gpointer) {
        g_set_application_name("SDS Manager");
        sds::prefs().load();
        sds::loc::init(sds::prefs().language);
    }), nullptr);
    g_signal_connect(app, "activate", G_CALLBACK(+[](GApplication *app, gpointer) {
        GtkWindow *w = gtk_application_get_active_window(GTK_APPLICATION(app));
        if (!w) w = GTK_WINDOW((new sds::Window(GTK_APPLICATION(app)))->root);
        gtk_window_present(w);
    }), nullptr);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
