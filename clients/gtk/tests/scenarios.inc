// The scenarios of uitest.cpp.

std::string make_file(const std::string &name, const std::string &text) {
    write_file(output + "/" + name, text);
    return output + "/" + name;
}
Task<> signin_scenario() {
    co_await shot("signin");
    co_await click("Sign in");
    expect(shows("server"), "a message about the empty address");
    co_await sign_in_as("admin", "wrong");
    co_await until([] { return shows("Wrong user name or password"); }, "the message about the password");
    co_await shot("wrong-password");
    co_await sign_in_as("nobody", "nobody");
    co_await until([] { return shows("nobody"); }, "the message about the role");
    co_await settle(500);
    co_await shot("no-role");
    choose("Sign in", 1);
    co_await click("Sign in");
    co_await until([] { return shows("Kerberos ticket for localhost"); }, "the message about the ticket");
    co_await shot("no-ticket");
    choose("Sign in", 0);
    port += 1000; // nothing listens there
    co_await sign_in_as("admin", "admin");
    port -= 1000;
    co_await until([] { return shows("Sign in") && !shows("Signing in"); }, "the failed connection");
    co_await shot("no-server");
    co_await start("reader");
    for (auto &key : keys) {
        co_await go(key);
        co_await shot("reader-" + file_name(key));
        expect(!activate(window, "page.delete"), "no delete action for a reader on " + key);
        expect(!activate(window, "page.new") && !activate(window, "page.add"), "no new action for a reader on " + key);
    }
}

Task<> certificate_scenario() {
    std::string port_text = std::to_string(https_port);
    auto fill = [port_text] {
        type("Server", "localhost");
        turn("Use HTTPS", true);
        type("Port", port_text);
        type("User name", "admin");
        type("Password", "admin");
    };
    fill();
    co_await click("Sign in");
    co_await until(in_dialog, "the question about the certificate");
    expect(shows("SHA-256"), "the thumbprint");
    co_await shot("certificate");
    co_await click("Cancel");
    co_await until([] { return shows("not trusted"); }, "the message about the certificate");
    expect(prefs().trusted.empty(), "no certificate trusted after Cancel");
    co_await shot("certificate-refused");
    fill();
    co_await click("Sign in");
    co_await until(in_dialog, "the question about the certificate");
    co_await click("Trust and connect");
    co_await until([] { return shows("Needs attention"); }, "the overview");
    expect(prefs().trusted.size() == 1, "one certificate trusted");
    // Trusted now: no second question.
    gtk_widget_activate_action(window, "win.signout", nullptr);
    co_await until([] { return shows("System Deployment Services") && row("Server"); }, "the sign-in screen");
    fill();
    co_await click("Sign in");
    co_await until([] { return shows("Needs attention"); }, "the overview without a question");
}

Task<> tour_scenario() {
    // By what they are and not by their text, so that this works in every language.
    if (GtkWidget *w = find(window, [](GtkWidget *w) { return bool(ADW_IS_SWITCH_ROW(w)); })) adw_switch_row_set_active(ADW_SWITCH_ROW(w), FALSE);
    std::string values[] = {"localhost", std::to_string(port), "admin", "admin"};
    for (int i = 0; i < 4; i++) {
        int left = i;
        GtkWidget *e = find(window, [&left](GtkWidget *w) { return ADW_IS_ENTRY_ROW(w) && left-- == 0; });
        if (e) gtk_editable_set_text(GTK_EDITABLE(e), values[i].c_str());
    }
    co_await shot("signin");
    if (GtkWidget *b = find(window, [](GtkWidget *w) { return GTK_IS_BUTTON(w) && gtk_widget_has_css_class(w, "pill"); })) g_signal_emit_by_name(b, "clicked");
    co_await settle(1500);
    for (auto &key : keys) {
        co_await go(key);
        if (key == "Multicast") co_await select({"Windows 11 Pro"});
        co_await settle(400);
        co_await shot(file_name(key));
    }
    co_await go("ImageGroups");
    co_await look("group-new", "", "new");
    co_await look("group-edit", "Windows 11", "edit");
    co_await look("group-permissions", "Windows 11", "acl");
    co_await look("group-compact", "Windows 11", "compact");
    co_await look("group-delete", "Windows 11", "delete");
    co_await go("ImageGroup:Windows 11");
    co_await look("image", "Windows 11 Pro", "details");
    co_await look("image-export", "Windows 11 Pro", "export");
    co_await look("image-copy", "Windows 11 Pro", "copy");
    co_await look("image-replace", "Windows 11 Pro", "replace");
    co_await look("image-delete", "Windows 11 Pro", "delete");
    co_await look("image-wizard", "", "add");
    co_await go("DriverPackages");
    co_await look("driver", "Contoso Storage", "details");
    co_await look("driver-to-group", "Contoso Storage", "group");
    co_await look("driver-delete", "Contoso Storage", "delete");
    co_await look("driver-wizard", "", "add");
    co_await look("pack-wizard", "", "pack");
    co_await go("DriverGroups");
    co_await look("driver-group-new", "", "new");
    co_await look("driver-group", "Latitude 7440", "details");
    co_await look("driver-group-delete", "Latitude 7440", "delete");
    co_await go("DriverGroup:Latitude 7440");
    co_await look("driver-group-add", "", "add");
    co_await go("Computers");
    co_await look("computer", "PC-001", "details");
    co_await look("computer-delete", "PC-001", "delete");
    co_await look("computer-wizard", "", "add");
    co_await go("Pending");
    co_await look("approve", "192.168.0.1", "approve");
    co_await look("reject", "192.168.0.1", "reject");
    co_await go("Multicast");
    co_await look("transmission", "", "new");
    co_await go("ClientLogs");
    co_await look("log-entry", "PC-001", "details");
    gtk_widget_activate_action(window, "win.about", nullptr);
    co_await settle(500);
    co_await shot("about");
}

std::string next_file;

Task<> images_scenario() {
    file_answer = [](bool) { return next_file; };
    co_await start("admin");
    co_await go("ImageGroups");
    co_await act("new");
    type("Name", "Windows 11");
    co_await click("Create");
    co_await until([] { return shows("already exists"); }, "the error about the name");
    co_await shot("duplicate");
    type("Name", "Office");
    type("Description", "New");
    co_await click("Create");
    co_await gone("the new group");
    co_await select({"Office"});
    co_await act("edit");
    type("Name", "Office 2");
    co_await click("Save");
    co_await gone("the renamed group");
    co_await go("ImageGroup:Office 2");
    expect(rows() == 0, "an empty group");
    co_await shot("empty-group");

    next_file = make_file("install.wim", std::string(3'000'000, 'w'));
    co_await act("add");
    co_await click("Next");
    co_await click("Next");
    co_await click("Browse...");
    co_await shot("wizard-file");
    co_await click("Next");
    co_await until([] { return shows("Image 2 of the file"); }, "the images of the file");
    co_await shot("wizard-images");
    co_await click("Next");
    co_await shot("wizard-settings");
    co_await click("Next");
    co_await shot("wizard-review");
    co_await click("Add");
    co_await shot("wizard-job");
    co_await until([] { return shows("Completing"); }, "the end of the wizard", 20000);
    co_await shot("wizard-done");
    co_await click("Finish");
    co_await gone("the wizard");
    co_await until([] { return rows() == 3; }, "three new images");
    co_await shot("new-images");

    co_await go("ImageGroup:Windows 11");
    co_await select({"Windows 11 Pro"});
    co_await act("details");
    type("Description", "Changed");
    co_await click("Save");
    co_await gone("the image");
    co_await until([] { return shows("Image saved"); }, "the note");
    co_await select({"Windows 11 Pro"});
    next_file = output + "/exported.wim";
    co_await act("export");
    co_await click("Export");
    co_await until([] { return g_file_test(next_file.c_str(), G_FILE_TEST_EXISTS); }, "the exported file");
    co_await gone("the export");
    co_await shot("exported");
    co_await select({"Windows 11 Enterprise"});
    co_await act("move");
    co_await click("Move");
    co_await until([] { return !in_dialog() && rows() == 1; }, "one image less");
    co_await select({"Windows 11 Pro"});
    co_await act("toggle");
    co_await until([] { return shows("Disabled"); }, "the disabled image");
    co_await act("delete");
    co_await click("Delete");
    co_await until([] { return !in_dialog() && rows() == 0; }, "no image");

    co_await go("ImageGroups");
    co_await select({"Office 2"});
    co_await act("compact");
    co_await click("Compact");
    co_await until([] { return shows("compacted"); }, "the note about the space");
    co_await select({"Office 2"});
    co_await act("delete");
    co_await shot("delete-group");
    co_await click("Delete");
    co_await settle(500);
    if (in_dialog()) { // it has images: this needs the box
        co_await shot("delete-group-refused");
        turn("Also delete", true);
        co_await click("Delete");
    }
    co_await gone("the deleted group");
    co_await until([] { return !shows("Office 2"); }, "the group to leave the sidebar");
    co_await shot("group-deleted");
}

Task<> drivers_scenario() {
    file_answer = [](bool) { return next_file; };
    co_await start("admin");
    co_await go("DriverPackages");
    int before = rows();
    next_file = make_file("drivers.zip", "PK");
    co_await act("add");
    co_await click("Next");
    co_await click("Browse...");
    co_await shot("wizard-source");
    co_await click("Next");
    co_await click("Next");
    expect(shows("Select at least one driver group"), "the message about the groups");
    turn("Latitude 7440", true);
    co_await shot("wizard-groups");
    co_await click("Next");
    co_await shot("wizard-settings");
    co_await click("Next");
    co_await shot("wizard-review");
    co_await click("Add");
    co_await until([] { return shows("Completing"); }, "the end of the wizard", 20000);
    co_await shot("wizard-done");
    co_await click("Finish");
    co_await gone("the wizard");
    co_await until([before] { return rows() == before + 1; }, "the new package");
    co_await select({"Contoso Audio", "Contoso Display"});
    co_await shot("two-selected");
    co_await act("toggle");
    co_await until([] { return shows("packages disabled"); }, "the note about two packages");

    co_await go("DriverGroups");
    co_await act("new");
    type("Name", "Test group");
    co_await click("Save");
    co_await gone("the new group");
    co_await go("DriverGroup:Test group");
    co_await act("add");
    co_await select({"Contoso Ethernet", "Contoso Audio"});
    co_await shot("pick-packages");
    co_await click("Add");
    co_await gone("the added packages");
    co_await until([] { return rows() == 2; }, "two packages in the group");
    co_await act("group");
    type("Name", "Renamed");
    co_await click("Save");
    co_await gone("the renamed group");
    co_await until([] { return shows("Renamed"); }, "the new name in the sidebar");
    co_await settle(700);
    co_await shot("renamed");
    co_await select({"Contoso Ethernet"});
    co_await act("remove");
    co_await click("Remove from group");
    co_await until([] { return !in_dialog() && rows() == 1; }, "one package less");

    co_await go("DriverGroups");
    co_await select({"Renamed"});
    co_await act("delete");
    if (GtkWidget *box = find(top(), [](GtkWidget *w) { return bool(GTK_IS_CHECK_BUTTON(w)); })) gtk_check_button_set_active(GTK_CHECK_BUTTON(box), TRUE);
    else expect(false, "the box for the packages");
    co_await shot("delete-with-packages");
    co_await click("Delete");
    co_await gone("the deleted group");
    co_await until([] { return !shows("Renamed"); }, "the group to go");
    co_await go("DriverPackages");
    co_await until([before] { return rows() == before; }, "the package to go with its group");
    expect(!listed("Contoso Audio"), "the package of the group");

    // The server has a problem.
    co_await http_get("/test/fail");
    co_await go("Overview");
    co_await go("DriverPackages");
    co_await until([] { return shows("not available"); }, "the error of the server");
    co_await shot("server-error");
    co_await http_get("/test/fail");
}

Task<> clients_scenario() {
    co_await start("admin");
    co_await go("Computers");
    co_await act("add");
    co_await click("Next");
    type("Computer name", "PC-900");
    co_await click("Next");
    co_await settle(300);
    co_await shot("wizard-no-address");
    type("MAC address", "00155d99aabb");
    for (auto *step : {"domain", "deployment", "unattend", "review"}) {
        co_await click("Next");
        co_await shot(std::string("wizard-") + step);
    }
    co_await click("Add");
    co_await until([] { return shows("Completing"); }, "the end of the wizard");
    co_await click("Finish");
    co_await gone("the wizard");
    co_await until([] { return rows() == 41; }, "the new computer");
    co_await select({"PC-900"});
    co_await act("details");
    type("Description", "Edited");
    co_await click("Save");
    co_await gone("the computer");
    co_await until([] { return listed("Edited"); }, "the description in the list");
    co_await select({"PC-900", "PC-001"});
    co_await act("sync");
    co_await until([] { return shows("2 computers synchronized"); }, "the note of the synchronization");
    co_await select({"PC-900"});
    co_await act("delete");
    co_await click("Delete");
    co_await until([] { return !in_dialog() && rows() == 40; }, "one computer less");

    co_await go("Pending");
    co_await until([] { return rows() == 3; }, "three devices");
    co_await select({"192.168.0.1"});
    co_await act("approve");
    co_await click("Approve");
    co_await gone("the approval");
    co_await until([] { return rows() == 2; }, "two devices left");
    co_await select({"192.168.0.2"});
    co_await act("reject");
    co_await click("Reject");
    co_await gone("the refusal");
    co_await until([] { return rows() == 1; }, "one device left");
    co_await act("clear");
    co_await shot("clear-records");
    co_await click("Delete");
    co_await until([] { return !in_dialog() && rows() == 0; }, "no device");

    co_await go("Multicast");
    co_await select({"Windows 11 Pro"});
    co_await settle(600);
    expect(shows("CAST-1"), "the clients of the transmission");
    co_await act("stop");
    co_await until([] { return shows("Transmission stopped"); }, "the note about the stop");
    co_await act("new");
    type("Name", "Night cast");
    choose("Start", 1);
    co_await shot("new-cast");
    co_await click("Create");
    co_await gone("the new transmission");
    co_await until([] { return listed("Night cast"); }, "the new transmission");
    co_await select({"Night cast"});
    co_await act("delete");
    co_await click("Delete");
    co_await until([] { return !in_dialog() && !listed("Night cast"); }, "the transmission to go");

    co_await go("Settings");
    expect(!enabled("Save settings"), "nothing to save yet");
    type("Pending max retries", "many");
    co_await act("save");
    co_await until(in_dialog, "the error about the number");
    co_await shot("settings-number");
    co_await escape();
    type("Pending max retries", "77");
    co_await go("Overview");
    co_await go("Settings");
    expect(row("Pending max retries") && std::string(gtk_editable_get_text(GTK_EDITABLE(row("Pending max retries")))) == "77", "the edit is still there");
    gtk_widget_activate_action(window, "win.signout", nullptr);
    co_await until(in_dialog, "the question about the edits");
    co_await shot("unsaved");
    co_await click("Cancel");
    co_await act("save");
    co_await until([] { return shows("Settings saved"); }, "the note about the settings");
    co_await shot("settings-saved");
    co_await go("Overview");
    co_await act("check");
    co_await click("Run consistency check");
    co_await until([] { return shows("Images imported: 1"); }, "the report");
    co_await shot("report");
}

Task<> session_scenario() {
    // Another colour and language while signed in.
    co_await start("admin");
    gtk_widget_activate_action(window, "win.color", "s", "dark");
    co_await go("ImageGroups");
    co_await shot("dark");
    gtk_widget_activate_action(window, "win.language", "s", "de-DE");
    co_await until([] { return shows("Abbildgruppen") || shows("Treiber"); }, "the German texts");
    co_await settle(800);
    co_await shot("german");
    gtk_widget_activate_action(window, "win.language", "s", "en-US");
    co_await until([] { return shows("Drivers"); }, "the English texts");
    gtk_widget_activate_action(window, "win.color", "s", "light");
    gtk_window_set_default_size(GTK_WINDOW(window), 400, 700);
    co_await settle(800);
    co_await shot("narrow");
    gtk_window_set_default_size(GTK_WINDOW(window), 1180, 760);
    // The server goes away for some seconds.
    co_await http_get("/test/drop");
    co_await until([] { return shows("was lost at"); }, "the banner about the connection", 20000);
    co_await shot("connection-lost");
    co_await until([] { return shows("Connected to localhost again"); }, "the connection to be back", 20000);
    // The session ends on the server.
    co_await go("Computers");
    co_await http_get("/test/expire");
    co_await until([] { return shows("Sign in again to go on"); }, "the banner about the session", 30000);
    co_await shot("session-ended");
    co_await click("Sign in again");
    co_await until([] { return row("Server") != nullptr; }, "the sign-in screen");
    co_await start("admin");
}

Task<> lock_scenario() {
    // run.sh sets the time of the lock to a minute.
    co_await start("admin");
    prefs().idle_lock_minutes = 1;
    co_await until([] { return shows("This connection is locked"); }, "the lock", 75000);
    co_await shot("locked");
    expect(!activate(window, "page.check"), "no action behind the lock");
    type("Password", "wrong");
    co_await click("Unlock");
    co_await until([] { return shows("Wrong password"); }, "the message about the password");
    co_await shot("wrong-unlock");
    type("Password", "admin");
    co_await click("Unlock");
    co_await until([] { return shows("Needs attention"); }, "the page behind the lock");
}

Task<> wds_scenario() {
    co_await start("admin");
    co_await until([] { return gtk_widget_activate_action(window, "win.migrate", nullptr) != 0; }, "the command for WDS");
    co_await until(in_dialog, "the WDS wizard");
    for (int i = 0; i < 12 && !shows("Completing"); i++) {
        co_await settle(900);
        co_await shot("wds-" + std::to_string(i + 1));
        GtkWidget *b = find(top(), [](GtkWidget *w) { return GTK_IS_BUTTON(w) && gtk_widget_has_css_class(w, "suggested-action"); });
        if (!b || !gtk_widget_is_sensitive(b)) continue;
        g_signal_emit_by_name(b, "clicked");
    }
    co_await shot("wds-done");
    co_await escape();
    co_await settle(500);
    co_await shot("wds-after");
}

Task<> packs_scenario() {
    file_answer = [](bool) { return next_file; };
    co_await start("admin");
    co_await go("DriverPackages");
    int before = rows();
    // A pack of the Driver Pack Creator, after a file that is none.
    co_await act("pack");
    co_await click("Next");
    co_await click("Next");
    expect(shows("Choose the file of the driver pack."), "the message about the missing file");
    next_file = make_file("bad.dtdrvpak", "not an archive");
    co_await click("Browse...");
    co_await click("Next");
    co_await until([] { return shows("bad.dtdrvpak") && enabled("Next"); }, "the damaged file to be refused");
    co_await settle(1500);
    expect(!row("Contoso Desk 1"), "a damaged file has no drivers");
    co_await shot("file-bad");
    next_file = output + "/office.dtdrvpak";
    co_await click("Browse...");
    co_await click("Next");
    co_await until([] { return row("Contoso Desk 1") != nullptr; }, "the computers of the pack");
    co_await shot("file-computers");
    co_await click("Next");
    co_await until([] { return enabled("Add"); }, "the review");
    co_await shot("file-review");
    co_await click("Add");
    co_await until([] { return enabled("Finish"); }, "the end of the import", 30000);
    co_await shot("file-done");
    co_await click("Finish");
    co_await until([before] { return !in_dialog() && rows() > before; }, "the new packages");
    // From a catalog. A download with another digest is refused.
    before = rows();
    co_await act("pack");
    co_await click("Next");
    turn("Download a pack", true);
    choose("Manufacturer", 1);
    co_await click("Next");
    co_await until([] { return listed("HP EliteBook Mock"); }, "the catalog");
    co_await shot("catalog");
    co_await select({"HP Tampered Mock"});
    co_await click("Next");
    co_await settle(2500);
    expect(listed("HP Tampered Mock") && !row("nic"), "a download with a wrong digest is refused");
    co_await shot("catalog-tampered");
    co_await select({"HP EliteBook Mock"});
    co_await click("Next");
    co_await until([] { return row("nic") != nullptr; }, "the categories of the pack");
    co_await shot("catalog-categories");
    co_await click("Next");
    co_await click("Add");
    co_await until([] { return enabled("Finish"); }, "the end of the second import", 30000);
    co_await shot("catalog-done");
    co_await click("Finish");
    co_await until([before] { return !in_dialog() && rows() > before; }, "the packages of the catalog");
    // Lenovo has setup programs, for innoextract. This one is none.
    co_await act("pack");
    co_await click("Next");
    turn("Download a pack", true);
    choose("Manufacturer", 2);
    co_await click("Next");
    co_await until([] { return listed("ThinkPad Mock"); }, "the catalog of Lenovo");
    co_await select({"ThinkPad Mock"});
    co_await click("Next");
    co_await until([] { return shows("innoextract") || shows("tp_mock"); }, "the error about the setup program");
    co_await shot("lenovo");
    co_await escape();
}

// The password in the keyring. run.sh starts one of its own, with nothing of the user in it.
Task<> keyring_scenario() {
    auto fill = [](std::string password) {
        type("Server", "localhost");
        turn("Use HTTPS", false);
        type("Port", std::to_string(port));
        type("User name", "admin");
        type("Password", password);
    };
    auto out = []() -> Task<> {
        gtk_widget_activate_action(window, "win.signout", nullptr);
        co_await until([] { return row("Server") != nullptr; }, "the sign-in screen");
    };
    fill("admin");
    turn("Remember the password", true);
    co_await click("Sign in");
    co_await until([] { return shows("Needs attention"); }, "the overview");
    co_await out();
    co_await until([] { return shows("Saved - leave empty"); }, "the note about the saved password");
    co_await shot("saved");
    fill("");
    co_await click("Sign in");
    co_await until([] { return shows("Needs attention"); }, "the overview with the saved password");
    std::string stored = read_file(std::string(g_get_user_config_dir()) + "/sds-manager-gtk/preferences.json");
    Json kept = Json::parse(stored);
    expect(kept["rememberPassword"].b() && kept["password"].null(), "no password in the preferences: " + stored);
    co_await out();
    // Turned off: it is forgotten.
    fill("admin");
    turn("Remember the password", false);
    co_await click("Sign in");
    co_await until([] { return shows("Needs attention"); }, "the overview");
    co_await out();
    co_await settle(1000);
    expect(!shows("Saved - leave empty"), "the password is forgotten");
    fill("");
    co_await click("Sign in");
    co_await until([] { return enabled("Sign in"); }, "the refusal");
    expect(row("Server") != nullptr, "not signed in without a password");
    co_await shot("forgotten");
}

// The picture of the account: red on the left, half transparent blue on the right.
Task<> picture_scenario() {
    file_answer = [](bool) { return next_file; };
    co_await start("admin");
    GdkPixbuf *p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 600, 400);
    gdk_pixbuf_fill(p, 0xff0000ff);
    GdkPixbuf *right = gdk_pixbuf_new_subpixbuf(p, 300, 0, 300, 400);
    gdk_pixbuf_fill(right, 0x0000ff80);
    next_file = output + "/picture.png";
    expect(gdk_pixbuf_save(p, next_file.c_str(), "png", nullptr, nullptr), "the test picture");
    g_object_unref(right);
    g_object_unref(p);
    gtk_widget_activate_action(window, "win.picture", nullptr);
    co_await until(in_dialog, "the dialog of the picture");
    co_await shot("crop");
    GtkWidget *b = find(top(), [](GtkWidget *w) { return GTK_IS_BUTTON(w) && gtk_widget_has_css_class(w, "suggested-action"); });
    if (b) g_signal_emit_by_name(b, "clicked");
    co_await until([] { return !in_dialog(); }, "the dialog to close");
    co_await shot("picture");
    std::string dir = std::string(g_get_user_data_dir()) + "/sds-manager-gtk/pictures", name;
    if (GDir *d = g_dir_open(dir.c_str(), 0, nullptr)) {
        if (const char *n = g_dir_read_name(d)) name = n;
        g_dir_close(d);
    }
    GdkPixbuf *saved = gdk_pixbuf_new_from_file((dir + "/" + name).c_str(), nullptr);
    expect(saved && gdk_pixbuf_get_width(saved) == 256 && gdk_pixbuf_get_has_alpha(saved), "a saved picture of 256 pixels");
    if (!saved) co_return;
    auto near = [saved](int x, int r, int g, int b, int a) {
        const guint8 *c = gdk_pixbuf_read_pixels(saved) + 128 * gdk_pixbuf_get_rowstride(saved) + x * 4;
        return std::abs(c[0] - r) < 4 && std::abs(c[1] - g) < 4 && std::abs(c[2] - b) < 4 && std::abs(c[3] - a) < 4;
    };
    expect(near(40, 255, 0, 0, 255), "red on the left");
    expect(near(216, 0, 0, 255, 128), "half transparent blue on the right");
    g_object_unref(saved);
}

// "Another account", in front of the NTLM proxy: signs in as that account, and never as somebody else.
Task<> account_scenario() {
    auto fill = [](std::string user, std::string password) {
        type("Server", "localhost");
        turn("Use HTTPS", false);
        type("Port", std::to_string(https_port));
        choose("Sign in", 2);
        type("User name", user);
        type("Password", password);
    };
    fill("SDS\\admin", "wrong");
    co_await click("Sign in");
    co_await until([] { return shows("did not accept this account"); }, "the message about the account");
    co_await shot("other-wrong");
    fill("SDS\\reader", "reader");
    co_await click("Sign in");
    if (co_await until([] { return shows("Needs attention"); }, "the overview")) {
        GtkWidget *b = find(window, [](GtkWidget *w) { return GTK_IS_MENU_BUTTON(w) && gtk_menu_button_get_popover(GTK_MENU_BUTTON(w)) && ADW_IS_AVATAR(gtk_menu_button_get_child(GTK_MENU_BUTTON(w))); });
        if (b) gtk_menu_button_popup(GTK_MENU_BUTTON(b));
        co_await settle(500);
        std::string text;
        if (b) collect(GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(b))), text);
        expect(text.find("reader") != std::string::npos, "signed in as the typed account: " + text);
        for (auto &key : keys) co_await go(key);
        co_await shot("other-account");
    }
}

const std::vector<std::pair<std::string, std::function<Task<>()>>> scenarios = {
    {"signin", signin_scenario}, {"certificate", certificate_scenario}, {"tour", tour_scenario}, {"images", images_scenario}, {"drivers", drivers_scenario}, {"clients", clients_scenario},
    {"session", session_scenario}, {"lock", lock_scenario}, {"wds", wds_scenario}, {"packs", packs_scenario}, {"account", account_scenario}, {"keyring", keyring_scenario}, {"picture", picture_scenario}};
