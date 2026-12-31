// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.hpp"
#include "gss.hpp"
#include <glib/gstdio.h>

namespace sds {

static std::string W(const char *key, const std::vector<Arg> &args = {}) { return T("MainForm", key, args); }
static std::string N(const char *key, const std::vector<Arg> &args = {}) { return T("Gtk", key, args); }
static std::string short_name(const std::string &account) { return account.substr(account.rfind('\\') + 1); }

static void apply_colors() {
    auto &c = prefs().color_mode;
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), c == "light" ? ADW_COLOR_SCHEME_FORCE_LIGHT : c == "dark" ? ADW_COLOR_SCHEME_FORCE_DARK : ADW_COLOR_SCHEME_DEFAULT);
}

// ---- The window ----

Window::Window(GtkApplication *app) {
    window_ = ADW_APPLICATION_WINDOW(adw_application_window_new(app));
    own(GTK_WIDGET(window_));
    gtk_window_set_default_size(GTK_WINDOW(root), prefs().width, prefs().height);
    gtk_widget_set_size_request(root, 360, 420);
    gtk_window_set_icon_name(GTK_WINDOW(root), "net.codingwonders.SdsManager");
    apply_colors();
    state_action("color", prefs().color_mode, [](std::string v) {
        prefs().color_mode = v;
        prefs().save();
        apply_colors();
    });
    state_action("language", prefs().language, [this](std::string v) {
        launch([this, v]() -> Task<> {
            if (!co_await may_leave()) {
                g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(window_), "language")), g_variant_new_string(prefs().language.c_str()));
                co_return;
            }
            prefs().language = v;
            prefs().save();
            loc::init(v);
            build();
        });
    });
    action("migrate", nullptr, [this](GVariant *) { launch([this] { return migrate(); }); });
    action("openapi", nullptr, [this](GVariant *) { if (session_) open_uri(root, session_->client->endpoint.base() + "openapi/v1.json"); });
    action("about", nullptr, [this](GVariant *) { show_about(root); });
    action("refresh", nullptr, [this](GVariant *) { if (page() && idle_screen()) page()->reload(); });
    action("signout", nullptr, [this](GVariant *) { launch([this]() -> Task<> { if (co_await may_leave()) co_await sign_out_now(); }); });
    action("picture", nullptr, [this](GVariant *) { launch([this] { return choose_picture(""); }); });
    const char *refresh[] = {"F5", "<Control>r", nullptr}, *close[] = {"<Control>w", "<Control>q", nullptr};
    gtk_application_set_accels_for_action(app, "win.refresh", refresh);
    gtk_application_set_accels_for_action(app, "window.close", close);
    on(root, "close-request", [this](const GValue *, GValue *result) {
        g_value_set_boolean(result, TRUE);
        if (!closing_) launch([this] { return close_window(); });
    });
    on(root, "notify::suspended", [this] { refresh_when_possible(); });
    adw_application_window_set_content(window_, stack_ = gtk_stack_new());
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    watch_input();
    build();
}

Window::~Window() {
    stack_ = nullptr;
    stop_watching();
    if (idle_timer_) g_source_remove(idle_timer_);
}

void Window::failed(const std::exception &e) {
    spawn([keep = Ref<GtkWidget>::keep(root), text = describe_error(e)]() -> Task<> { co_await tell(keep.get(), "", text); });
}

GAction *Window::action(const char *name, const GVariantType *type, std::function<void(GVariant *)> f) {
    GSimpleAction *a = g_simple_action_new(name, type);
    on(a, "activate", [f](const GValue *v, GValue *) { f(g_value_get_variant(v)); });
    g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(a));
    g_object_unref(a);
    return G_ACTION(a);
}
void Window::state_action(const char *name, const std::string &value, std::function<void(std::string)> f) {
    GSimpleAction *a = g_simple_action_new_stateful(name, G_VARIANT_TYPE_STRING, g_variant_new_string(value.c_str()));
    on(a, "activate", [a, f](const GValue *v, GValue *) {
        std::string s = g_variant_get_string(g_value_get_variant(v), nullptr);
        g_simple_action_set_state(a, g_variant_new_string(s.c_str()));
        // After the menu has closed: a new language builds the window again.
        on_main([f, s] { f(s); });
    });
    g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(a));
    g_object_unref(a);
}

GMenuModel *Window::main_menu() {
    auto item = [](GMenu *m, const std::string &text, const char *action, const std::string &target) {
        GMenuItem *i = g_menu_item_new(text.c_str(), nullptr);
        g_menu_item_set_action_and_target(i, action, "s", target.c_str());
        g_menu_append_item(m, i);
        g_object_unref(i);
    };
    GMenu *menu = g_menu_new(), *colors = g_menu_new(), *names = g_menu_new(), *system = g_menu_new(), *view = g_menu_new(), *tools = g_menu_new(), *help = g_menu_new();
    item(colors, W("UseSystemSettingToolStripMenuItem.Text"), "win.color", "");
    item(colors, W("LightToolStripMenuItem.Text"), "win.color", "light");
    item(colors, W("DarkToolStripMenuItem.Text"), "win.color", "dark");
    item(system, W("UseSystemSettingToolStripMenuItem.Text"), "win.language", "");
    for (auto &l : loc::languages()) item(names, l.name, "win.language", l.code);
    g_menu_prepend_section(names, nullptr, G_MENU_MODEL(system));
    g_menu_append_submenu(view, W("ColorModeToolStripMenuItem.Text").c_str(), G_MENU_MODEL(colors));
    g_menu_append_submenu(view, W("LanguageToolStripMenuItem.Text").c_str(), G_MENU_MODEL(names));
    // There only while the server runs WDS.
    GMenuItem *wds = g_menu_item_new(W("MigrateDataFromWDSServerToolStripMenuItem.Text").c_str(), "win.migrate");
    g_menu_item_set_attribute(wds, "hidden-when", "s", "action-disabled");
    g_menu_append_item(tools, wds);
    g_object_unref(wds);
    GMenuItem *openapi = g_menu_item_new(W("OpenApiDocumentToolStripMenuItem.Text").c_str(), "win.openapi");
    g_menu_item_set_attribute(openapi, "hidden-when", "s", "action-disabled");
    g_menu_append_item(help, openapi);
    g_object_unref(openapi);
    g_menu_append(help, W("AboutToolStripMenuItem.Text").c_str(), "win.about");
    for (auto *s : {view, tools, help}) g_menu_append_section(menu, nullptr, G_MENU_MODEL(s));
    for (auto *s : {colors, names, system, view, tools, help}) g_object_unref(s);
    return G_MENU_MODEL(menu);
}

static GtkWidget *menu_button(GMenuModel *menu, const std::string &tip) {
    GtkWidget *b = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(b), "open-menu-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(b), menu);
    gtk_menu_button_set_primary(GTK_MENU_BUTTON(b), TRUE);
    set_tooltip(b, tip);
    g_object_unref(menu);
    return b;
}

static void enable(AdwApplicationWindow *w, const char *name, bool on) { g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(w), name)), on); }

void Window::build() {
    // A new language: the pages open again, and what was typed to sign in stays.
    std::string page = current_, typed[] = {server_.row ? server_.text() : prefs().server, user_.row ? user_.text() : "", password_.row ? password_.text() : "", port_.row ? port_.text() : ""};
    bool again = server_.row != nullptr, was_locked = locked_;
    std::string method = again ? method_.value() : prefs().method == SignInMethod::Kerberos ? "kerberos" : prefs().method == SignInMethod::OtherAccount ? "other" : "password";
    bool https = again ? https_.active() : prefs().https, remembered = again ? remember_.active() : prefs().remember_password;
    if (banner_timer_) g_source_remove(std::exchange(banner_timer_, 0));
    close_pages();
    entries_.clear();
    while (GtkWidget *w = gtk_widget_get_first_child(stack_)) gtk_stack_remove(GTK_STACK(stack_), w);
    gtk_stack_add_named(GTK_STACK(stack_), build_sign_in(), "signin");
    gtk_stack_add_named(GTK_STACK(stack_), build_main(), "main");
    gtk_stack_add_named(GTK_STACK(stack_), build_lock(), "lock");
    server_.set(typed[0]);
    https_.set(https);
    port_.set(again ? typed[3] : std::to_string(prefs().port ? prefs().port : https ? Endpoint::HttpsPort : Endpoint::HttpPort));
    method_.set(method);
    remember_.set(remembered);
    if (again) user_.set(typed[1]);
    password_.set(typed[2]);
    update_sign_in();
    if (!session_) { show_sign_in(); return; }
    signed_in(session_);
    navigate(page.empty() ? "Overview" : page);
    if (was_locked) lock();
}

void Window::show_screen(const char *name) {
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), name);
    std::string title = !session_ ? W("Form.Text") : W(locked_ ? "DISMToolsSystemDeploymentServicesManager.Message" : "DISMToolsSystemDeploymentServicesManager.Label", {session_->client->endpoint.host});
    gtk_window_set_title(GTK_WINDOW(root), title.c_str());
    bool open = session_ && !locked_;
    for (auto *a : {"refresh", "signout", "picture", "openapi"}) enable(window_, a, open);
    if (!open) enable(window_, "migrate", false);
}

// ---- Signing in ----

GtkWidget *Window::build_sign_in() {
    server_ = entry(L("MainForm", "Label3.Text"));
    port_ = entry(L("MainForm", "Label4.Text"));
    gtk_text_set_input_purpose(GTK_TEXT(gtk_editable_get_delegate(GTK_EDITABLE(port_.row))), GTK_INPUT_PURPOSE_DIGITS);
    https_ = switch_row(L("MainForm", "cbHttps.Text"));
    on(https_.row, "notify::active", [this] { port_.set(std::to_string(https_.active() ? Endpoint::HttpsPort : Endpoint::HttpPort)); });
    method_ = combo("", {});
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(method_.row), W("btnSignIn.Text").c_str());
    adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(method_.row), TRUE); // before there is a choice, or the first one is not shown
    method_.fill({{"password", W("rbPasswordSignIn.Text")}, {"kerberos", N("KerberosSignIn")}, {"other", W("rbOtherUserSignIn.Text")}});
    user_ = entry(L("MainForm", "lblUserName.Text"));
    password_ = password(L("MainForm", "lblPassword.Text"));
    remember_ = switch_row(N("Remember"));
    adw_action_row_set_title_lines(ADW_ACTION_ROW(remember_.row), 0);
    method_.changed([this] { user_.set(method_.value() == "other" ? prefs().other_user : prefs().user); update_sign_in(); });
    for (auto *e : {&server_, &user_}) on(e->row, "changed", [this] { look_for_saved(); });
    on(remember_.row, "notify::active", [this] { look_for_saved(); });
    for (auto *e : {&server_, &port_, &user_, &password_}) on(e->row, "entry-activated", [this] { launch([this] { return sign_in_pressed(); }); });

    GtkWidget *icon = gtk_image_new_from_icon_name("net.codingwonders.SdsManager");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 96);
    GtkWidget *title = label(W("Label2.Text"), "title-1");
    gtk_label_set_xalign(GTK_LABEL(title), 0.5);
    gtk_label_set_justify(GTK_LABEL(title), GTK_JUSTIFY_CENTER);
    sign_in_status_ = label("", "error");
    selectable(sign_in_status_);
    gtk_widget_set_visible(sign_in_status_, FALSE);
    sign_in_button_ = text_button(W("btnSignIn.Text"), [this] { launch([this] { return sign_in_pressed(); }); }, "suggested-action pill");
    gtk_widget_set_halign(sign_in_button_, GTK_ALIGN_CENTER);
    sign_in_spinner_ = adw_spinner_new();
    gtk_widget_set_visible(sign_in_spinner_, FALSE);
    sign_in_form_ = vbox(18, {group("", "", {server_.row, https_.row, port_.row}), group("", "", {method_.row, user_.row, password_.row, remember_.row})});
    GtkWidget *all = vbox(18, {icon, title, sign_in_form_, sign_in_status_, sign_in_spinner_, sign_in_button_});
    margins(all, 24);
    gtk_widget_set_valign(all, GTK_ALIGN_CENTER);
    AdwToolbarView *view = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    GtkWidget *bar = adw_header_bar_new();
    adw_header_bar_set_show_title(ADW_HEADER_BAR(bar), FALSE);
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), menu_button(main_menu(), W("ToolsToolStripMenuItem.Text")));
    adw_toolbar_view_add_top_bar(view, bar);
    adw_toolbar_view_set_content(view, scrolled(clamped(all, 460)));
    return GTK_WIDGET(view);
}

void Window::update_sign_in() {
    std::string m = method_.value();
    gtk_widget_set_visible(user_.row, m != "kerberos");
    gtk_widget_set_visible(password_.row, m != "kerberos");
    gtk_widget_set_visible(remember_.row, m == "password");
    gtk_widget_set_sensitive(sign_in_form_, !busy_);
    gtk_widget_set_sensitive(sign_in_button_, !busy_);
    gtk_widget_set_visible(sign_in_spinner_, busy_);
    gtk_button_set_label(GTK_BUTTON(sign_in_button_), W(busy_ ? "Signing.Message" : "btnSignIn.Text").c_str());
    look_for_saved();
}

void Window::set_status(const std::string &text) {
    gtk_label_set_text(GTK_LABEL(sign_in_status_), text.c_str());
    gtk_widget_set_visible(sign_in_status_, !text.empty());
}

void Window::show_sign_in() {
    locked_ = false;
    show_screen("signin");
    if (server_.trimmed().empty()) gtk_widget_grab_focus(server_.row);
    else if (method_.value() == "kerberos") gtk_widget_grab_focus(sign_in_button_);
    else gtk_widget_grab_focus(user_.trimmed().empty() ? user_.row : password_.row);
}

std::optional<Endpoint> Window::typed_endpoint() const {
    int64_t port = 0;
    if (server_.trimmed().empty() || !whole_number(port_.trimmed(), port)) return {};
    try { return Endpoint::make(server_.trimmed(), https_.active(), int(port)); }
    catch (const std::exception &) { return {}; }
}

// The password box says when one is saved for this account on this server.
void Window::look_for_saved() {
    auto e = typed_endpoint();
    std::string who = e && remember_.active() && method_.value() == "password" && !user_.trimmed().empty() ? e->host + "\n" + lower(user_.trimmed()) : "";
    if (who == saved_for_) return;
    saved_for_ = who;
    saved_ = false;
    auto show = [this] { adw_preferences_row_set_title(ADW_PREFERENCES_ROW(password_.row), (L("MainForm", "lblPassword.Text") + (saved_ ? " (" + N("SavedLeaveEmpty") + ")" : "")).c_str()); };
    show();
    if (who.empty()) return;
    launch([this, who, show, host = e->host, user = user_.trimmed()]() -> Task<> {
        co_await sleep_ms(300);
        if (who != saved_for_) co_return;
        bool there = co_await secrets::has(host, user);
        if (who != saved_for_) co_return;
        saved_ = there;
        show();
    });
}

static std::string sign_in_failure(const ApiError &e, const std::string &method) {
    if (e.status == 401) return method == "password" ? W("WrongUserNamePasswordAccount.Message") : N(method == "kerberos" ? "TicketRejected" : "AccountRejected");
    if (e.status == 404 && (method != "password" || e.problem.null())) return W("ServerDoesNotOfferSDS.Message");
    return describe_error(e);
}

Task<> Window::sign_in_pressed() {
    if (busy_) co_return;
    set_status("");
    Endpoint e;
    try {
        int64_t port = 0;
        if (!whole_number(port_.trimmed(), port)) throw std::runtime_error(T("FieldsPanel", "EnterWholeNumber.Message", {L("MainForm", "Label4.Text")}));
        e = Endpoint::make(server_.trimmed(), https_.active(), int(port));
    } catch (const std::exception &x) {
        set_status(x.what());
        gtk_widget_grab_focus(server_.row);
        co_return;
    }
    std::string method = method_.value(), user = user_.trimmed(), secret = password_.text();
    if (method != "kerberos") {
        if (user.empty()) {
            set_status(W("EnterUserNameDOMAINUser.Message"));
            gtk_widget_grab_focus(user_.row);
            co_return;
        }
        if (secret.empty() && method != "password") {
            set_status(W("EnterPassword.Message"));
            gtk_widget_grab_focus(password_.row);
            co_return;
        }
    }
    busy_ = true;
    update_sign_in();
    SessionPtr s;
    bool used_saved = false;
    std::string problem, principal;
    try {
        if (method == "kerberos") {
            try { principal = co_await in_thread([] { return ticket_principal(); }); }
            catch (const std::exception &x) { problem = N("NoTicket", {e.host, x.what()}); }
        } else if (secret.empty()) {
            // Asked here again: the note at the password comes a moment after the last change of the fields.
            bool there = co_await secrets::has(e.host, user);
            if (there) secret = co_await secrets::lookup(e.host, user);
            used_saved = there;
            if (secret.empty()) problem = W("EnterPassword.Message");
        }
        std::optional<Credential> c;
        if (method != "kerberos") c = Credential{user, secret};
        if (problem.empty()) s = co_await connect(e, method == "password" ? AuthMode::Password : AuthMode::Negotiate, c);
    } catch (const Cancelled &) {
        problem = N("CertificateRefused");
    } catch (const ApiError &x) {
        problem = sign_in_failure(x, method);
        if (x.status == 401 && used_saved) {
            // Changed on the server since it was saved.
            problem = N("SavedPasswordGone");
            saved_for_ = "?";
        }
    } catch (const std::exception &x) {
        problem = describe_error(x);
    }
    if (saved_for_ == "?") co_await secrets::forget(e.host, user);
    busy_ = false;
    update_sign_in();
    if (!s) {
        set_status(problem);
        if (method != "kerberos") gtk_widget_grab_focus(password_.row);
        co_return;
    }
    auto &p = prefs();
    p.server = e.host;
    p.https = e.https;
    p.port = e.port == (e.https ? Endpoint::HttpsPort : Endpoint::HttpPort) ? 0 : e.port;
    p.method = method == "password" ? SignInMethod::Password : method == "other" ? SignInMethod::OtherAccount : SignInMethod::Kerberos;
    if (method == "password") {
        p.user = user;
        p.remember_password = remember_.active();
    } else if (method == "other") p.other_user = user;
    p.save();
    how_ = method == "password" ? W("PasswordSign.Label") : method == "other" ? W("WindowsSignOtherAccount.Label") : N("KerberosLabel");
    unlock_user_ = method == "kerberos" ? principal : user;
    std::string typed = password_.text();
    password_.set("");
    signed_in(s);
    navigate("Overview");
    if (method == "password") co_await remember(e, user, typed);
}

Task<SessionPtr> Window::connect(Endpoint e, AuthMode mode, std::optional<Credential> c) {
    std::optional<UntrustedCertificate> untrusted;
    try { co_return co_await sign_in(e, mode, c); }
    catch (const UntrustedCertificate &x) { untrusted = x; }
    if (!co_await ask_trust(e, *untrusted)) throw Cancelled();
    prefs().trusted.insert(thumbprint(untrusted->certificate.get(), G_CHECKSUM_SHA256));
    prefs().save();
    co_return co_await sign_in(e, mode, c);
}

static std::string in_colons(const std::string &hex) {
    std::string r;
    for (size_t i = 0; i < hex.size(); i++) r += (i && i % 2 == 0 ? ":" : "") + hex.substr(i, 1);
    return r;
}

Task<bool> Window::ask_trust(Endpoint e, UntrustedCertificate problem) {
    GTlsCertificate *c = problem.certificate.get();
    auto text = [](char *s) { std::string r = s ? s : ""; g_free(s); return r.starts_with("CN=") && r.find(',') == std::string::npos ? r.substr(3) : r; };
    auto date = [](GDateTime *d) {
        if (!d) return std::string();
        char *s = g_date_time_format(d, "%x");
        std::string r = s ? s : "";
        g_free(s);
        g_date_time_unref(d);
        return r;
    };
    std::vector<std::string> flags;
    const std::pair<GTlsCertificateFlags, const char *> names[] = {{G_TLS_CERTIFICATE_UNKNOWN_CA, "UntrustedRoot"}, {G_TLS_CERTIFICATE_BAD_IDENTITY, "NameMismatch"}, {G_TLS_CERTIFICATE_NOT_ACTIVATED, "NotYetValid"},
        {G_TLS_CERTIFICATE_EXPIRED, "Expired"}, {G_TLS_CERTIFICATE_REVOKED, "Revoked"}, {G_TLS_CERTIFICATE_INSECURE, "WeakSignature"}, {G_TLS_CERTIFICATE_GENERIC_ERROR, "Other"}};
    for (auto &[f, n] : names) if (problem.errors & f) flags.push_back(n);
    std::string body = W("CertificateNotTrustedComputerIssued.Message", {e.host, "\n", text(g_tls_certificate_get_subject_name(c)), text(g_tls_certificate_get_issuer_name(c)), date(g_tls_certificate_get_not_valid_before(c)),
                                                                         date(g_tls_certificate_get_not_valid_after(c)), thumbprint(c, G_CHECKSUM_SHA1), join(flags)});
    GtkWidget *sha = label("SHA-256: " + in_colons(thumbprint(c, G_CHECKSUM_SHA256)), "caption monospace");
    selectable(sha);
    gtk_label_set_wrap_mode(GTK_LABEL(sha), PANGO_WRAP_WORD_CHAR);
    co_return co_await ask(root, W("UntrustedCertificate.Label"), body, N("Trust"), true, sha);
}

Task<> Window::remember(Endpoint e, std::string user, std::string password) {
    std::string problem;
    try {
        if (!prefs().remember_password) co_await secrets::forget(e.host, user);
        else if (!password.empty()) co_await secrets::store(e.host, user, password);
        saved_for_ = "?";
        look_for_saved();
    } catch (const std::exception &x) { problem = x.what(); }
    if (!problem.empty()) co_await tell(root, N("SavedPassword"), N("PasswordNotSaved", {problem}));
}

// ---- The session ----

void Window::signed_in(SessionPtr s) {
    session_ = s;
    locked_ = false;
    context_ = std::make_shared<Context>();
    context_->session = s;
    context_->admin = s->admin();
    context_->navigate = [this](const std::string &key) { navigate(key); };
    context_->image_groups_changed = [this](const Json::Array &g) { set_image_groups(g); };
    context_->driver_groups_changed = [this](const Json::Array &g) { set_driver_groups(g); };
    context_->connection_failed = [this] { check_connection(); };
    adw_window_title_set_title(ADW_WINDOW_TITLE(server_title_), W("ServerNode.Text").c_str());
    adw_window_title_set_subtitle(ADW_WINDOW_TITLE(server_title_), s->client->endpoint.host.c_str());
    gtk_label_set_text(GTK_LABEL(account_name_), s->name().c_str());
    gtk_label_set_text(GTK_LABEL(account_role_), (value_text("Role", s->admin() ? "Admin" : "Reader") + "  ·  " + how_).c_str());
    gtk_label_set_text(GTK_LABEL(account_server_), W("Server.Label", {s->client->endpoint.host}).c_str());
    show_picture();
    last_input_ = g_get_monotonic_time();
    show_screen("main");
    start_watching();
    launch([this] { return load_groups(); });
    launch([this] { return look_for_wds(); });
}

Task<bool> Window::may_leave() {
    for (auto &[key, p] : pages_)
        if (p->unsaved()) co_return co_await ask(root, N("Unsaved"), N("UnsavedText"), N("Discard"), true);
    co_return true;
}

Task<> Window::sign_out_now() {
    auto s = std::exchange(session_, nullptr);
    stop_watching();
    close_pages();
    set_image_groups({});
    set_driver_groups({});
    show_sign_in();
    co_await sign_out(s);
}

Task<> Window::close_window() {
    closing_ = true;
    if (!co_await may_leave()) {
        closing_ = false;
        co_return;
    }
    if (!gtk_window_is_maximized(GTK_WINDOW(root))) gtk_window_get_default_size(GTK_WINDOW(root), &prefs().width, &prefs().height);
    prefs().save();
    gtk_widget_set_visible(root, FALSE);
    // Or the session would stay on the server until its time runs out.
    auto s = std::exchange(session_, nullptr);
    stop_watching();
    co_await sign_out(s);
    gtk_window_destroy(GTK_WINDOW(root));
}

Task<> Window::look_for_wds() {
    enable(window_, "migrate", false);
    auto s = session_;
    try {
        Json r = co_await s->client->get("api/server/wds");
        if (s == session_ && !locked_) enable(window_, "migrate", r["running"].b());
    } catch (const std::exception &e) {
        g_debug("WDS: %s", e.what()); // not worth a message
    }
}

Task<> Window::migrate() {
    if (!session_) co_return;
    bool done = co_await wds_migration_wizard(root, session_->client, session_->admin());
    if (!done || !session_) co_return;
    co_await load_groups();
    if (page()) page()->reload();
}

// ---- The sidebar ----

GtkWidget *Window::nav_row(const std::string &key, const std::string &text, const char *icon, const std::string &section, bool child) {
    GtkWidget *l = label(text, nullptr, false), *b = hbox(12, {gtk_image_new_from_icon_name(icon), l}), *r = gtk_list_box_row_new();
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    if (child) gtk_widget_set_margin_start(b, 24);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(r), b);
    g_object_set_data_full(G_OBJECT(r), "key", g_strdup(key.c_str()), g_free);
    if (!section.empty()) g_object_set_data_full(G_OBJECT(r), "section", g_strdup(section.c_str()), g_free);
    return r;
}

GtkWidget *Window::build_main() {
    list_ = gtk_list_box_new();
    gtk_widget_add_css_class(list_, "navigation-sidebar");
    gtk_list_box_set_header_func(GTK_LIST_BOX(list_), [](GtkListBoxRow *r, GtkListBoxRow *, gpointer) {
        auto *s = static_cast<const char *>(g_object_get_data(G_OBJECT(r), "section"));
        if (!s || gtk_list_box_row_get_header(r)) return;
        GtkWidget *l = label(s, "heading dim-label", false);
        margins(l, 12);
        gtk_widget_set_margin_bottom(l, 6);
        gtk_list_box_row_set_header(r, l);
    }, nullptr, nullptr);
    const struct { const char *key; std::string text; const char *icon; std::string section; } all[] = {
        {"Overview", W("OverviewToolStripMenuItem.Text"), "user-home-symbolic", ""}, {"Settings", W("Settings.Label"), "emblem-system-symbolic", ""}, {"Jobs", W("JobsToolStripMenuItem.Text"), "view-list-symbolic", ""},
        {"Multicast", W("Multicast.Label"), "network-transmit-symbolic", ""}, {"ImageGroups", W("ImageGroupsToolStripMenuItem.Text"), "drive-harddisk-symbolic", W("InstallImages.Label")},
        {"DriverPackages", W("DriverPackagesToolStripMenuItem.Text"), "application-x-firmware-symbolic", W("Drivers.Label")}, {"DriverGroups", W("DriverGroupsToolStripMenuItem.Text"), "folder-symbolic", ""},
        {"Computers", W("ComputersToolStripMenuItem.Text"), "computer-symbolic", W("Clients.Label")}, {"Pending", W("PendingDevicesToolStripMenuItem.Text"), "dialog-question-symbolic", ""},
        {"ClientLogs", W("ClientLogsToolStripMenuItem.Text"), "text-x-generic-symbolic", ""}};
    for (auto &i : all) {
        GtkWidget *r = nav_row(i.key, i.text, i.icon, i.section, false);
        gtk_list_box_append(GTK_LIST_BOX(list_), r);
        entries_.push_back({i.key, i.text, "", r});
    }
    on(list_, "row-selected", [this](const GValue *v, GValue *) {
        auto *r = static_cast<GtkListBoxRow *>(g_value_get_object(v));
        if (r && !filling_ && session_) show_page(static_cast<const char *>(g_object_get_data(G_OBJECT(r), "key")));
    });
    on(list_, "row-activated", [this] {
        adw_navigation_split_view_set_show_content(ADW_NAVIGATION_SPLIT_VIEW(split_), TRUE);
        if (page()) page()->focus_list();
    });
    accept_drags();

    AdwToolbarView *side = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    GtkWidget *bar = adw_header_bar_new();
    server_title_ = adw_window_title_new("", "");
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(bar), server_title_);
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), build_account_menu());
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), menu_button(main_menu(), W("ToolsToolStripMenuItem.Text")));
    adw_toolbar_view_add_top_bar(side, bar);
    adw_toolbar_view_set_content(side, scrolled(list_));

    content_ = gtk_stack_new();
    banner_ = adw_banner_new("");
    g_object_ref_sink(banner_);
    g_object_set_data_full(G_OBJECT(content_), "banner", banner_, g_object_unref);
    on(banner_, "button-clicked", [this] {
        if (connection_ == Connection::Ended) launch([this] { return sign_out_now(); });
        else if (watcher_) {
            gtk_widget_set_sensitive(banner_, FALSE); // on again when the attempt fails
            watcher_->check_now();
        }
    });
    split_ = adw_navigation_split_view_new();
    adw_navigation_split_view_set_sidebar(ADW_NAVIGATION_SPLIT_VIEW(split_), adw_navigation_page_new(GTK_WIDGET(side), W("ServerNode.Text").c_str()));
    adw_navigation_split_view_set_content(ADW_NAVIGATION_SPLIT_VIEW(split_), adw_navigation_page_new(content_, "SDS Manager"));
    adw_navigation_split_view_set_min_sidebar_width(ADW_NAVIGATION_SPLIT_VIEW(split_), 230);
    // In a bin of its own, so that a new language takes the breakpoint away with the rest.
    GtkWidget *bin = adw_breakpoint_bin_new();
    gtk_widget_set_size_request(bin, 360, 200);
    adw_breakpoint_bin_set_child(ADW_BREAKPOINT_BIN(bin), split_);
    AdwBreakpoint *narrow = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 720sp"));
    adw_breakpoint_add_setters(narrow, G_OBJECT(split_), "collapsed", TRUE, nullptr);
    adw_breakpoint_bin_add_breakpoint(ADW_BREAKPOINT_BIN(bin), narrow);
    return bin;
}

GtkWidget *Window::build_account_menu() {
    avatar_ = adw_avatar_new(24, "", TRUE);
    big_avatar_ = adw_avatar_new(96, "", TRUE);
    auto centered = [](const char *css) {
        GtkWidget *l = label("", css);
        gtk_label_set_xalign(GTK_LABEL(l), 0.5);
        gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
        return l;
    };
    account_name_ = centered("heading");
    account_role_ = centered("caption");
    account_server_ = centered("caption dim-label");
    GtkWidget *pop = gtk_popover_new();
    auto closing = [pop](std::function<void()> f) { return [pop, f] { gtk_popover_popdown(GTK_POPOVER(pop)); f(); }; };
    GtkWidget *change = text_button(W("ChangePictureToolStripMenuItem.Text"), closing([this] { launch([this] { return choose_picture(""); }); }), "flat");
    remove_picture_ = text_button(W("RemovePictureToolStripMenuItem.Text"), closing([this] {
        if (!session_) return;
        g_unlink(picture_path(session_->name()).c_str());
        show_picture();
    }), "flat");
    GtkWidget *out = text_button(W("AccountSignOutToolStripMenuItem.Text"), closing([this] { g_action_group_activate_action(G_ACTION_GROUP(window_), "signout", nullptr); }), "flat");
    GtkWidget *b = vbox(6, {big_avatar_, account_name_, account_role_, account_server_, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), change, remove_picture_, out});
    margins(b, 12);
    gtk_widget_set_size_request(b, 240, -1);
    gtk_popover_set_child(GTK_POPOVER(pop), b);
    account_button_ = gtk_menu_button_new();
    gtk_menu_button_set_child(GTK_MENU_BUTTON(account_button_), avatar_);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(account_button_), pop);
    set_tooltip(account_button_, W("AccountPictureToolStripLabel.AccessibleName"));
    accept_files(account_button_, {"png", "jpg", "jpeg", "bmp", "gif", "webp"}, [this](std::string f) { launch([this, f] { return choose_picture(f); }); });
    return account_button_;
}

void Window::show_picture() {
    std::string file = picture_path(session_->name());
    Ref<GdkTexture> t;
    if (g_file_test(file.c_str(), G_FILE_TEST_EXISTS)) {
        GError *e = nullptr;
        t = Ref<GdkTexture>::take(gdk_texture_new_from_filename(file.c_str(), &e));
        if (e) g_debug("picture: %s", take_error(e).c_str());
    }
    for (auto *a : {avatar_, big_avatar_, lock_avatar_}) {
        adw_avatar_set_text(ADW_AVATAR(a), short_name(session_->name()).c_str());
        adw_avatar_set_custom_image(ADW_AVATAR(a), GDK_PAINTABLE(t.get()));
    }
    gtk_widget_set_sensitive(remove_picture_, bool(t));
}

Task<> Window::choose_picture(std::string file) {
    if (!session_) co_return;
    std::string account = session_->name();
    if (file.empty()) file = co_await open_file(root, W("ChoosePicture.Label", {account}), {{W("ChangePicture.Label"), {"png", "jpg", "jpeg", "bmp", "gif", "webp"}}});
    if (file.empty() || !session_) co_return;
    std::string problem = co_await crop_picture(root, file, account);
    if (!problem.empty()) co_await tell(root, W("ChangePicture.Label"), W("PictureCouldNotUsed.Message", {problem}));
    if (session_) show_picture();
}

void Window::set_groups(const std::string &parent, const std::string &prefix, const char *icon, std::vector<std::pair<std::string, std::string>> groups) {
    auto at = std::ranges::find(entries_, parent, &Entry_::key);
    if (at == entries_.end()) return;
    size_t first = size_t(at - entries_.begin()) + 1, last = first;
    while (last < entries_.size() && entries_[last].key.starts_with(prefix)) last++;
    bool same_names = last - first == groups.size();
    for (size_t i = 0; same_names && i < groups.size(); i++) same_names = entries_[first + i].text == groups[i].first;
    if (!same_names) {
        std::string selected = current_;
        filling_ = true; // the selection moves with the rows, not the page
        for (size_t i = first; i < last; i++) {
            if (std::ranges::none_of(groups, [&](auto &g) { return prefix + g.first == entries_[i].key; })) close_page(entries_[i].key);
            gtk_list_box_remove(GTK_LIST_BOX(list_), entries_[i].row);
        }
        entries_.erase(entries_.begin() + long(first), entries_.begin() + long(last));
        for (size_t i = 0; i < groups.size(); i++) {
            GtkWidget *r = nav_row(prefix + groups[i].first, groups[i].first, icon, "", true);
            gtk_list_box_insert(GTK_LIST_BOX(list_), r, int(first + i));
            entries_.insert(entries_.begin() + long(first + i), Entry_{prefix + groups[i].first, groups[i].first, "", r});
        }
        auto still = std::ranges::find(entries_, selected, &Entry_::key);
        if (still != entries_.end()) gtk_list_box_select_row(GTK_LIST_BOX(list_), GTK_LIST_BOX_ROW(still->row));
        filling_ = false;
        if (still == entries_.end() && selected.starts_with(prefix)) navigate(parent);
    }
    for (size_t i = 0; i < groups.size(); i++) {
        auto &e = entries_[first + i];
        if (e.tip == groups[i].second) continue;
        e.tip = groups[i].second;
        set_tooltip(e.row, e.tip);
    }
}
static std::string about(const Json &g) { return g["description"].str().empty() ? "" : ". " + g["description"].str(); }
void Window::set_image_groups(const Json::Array &groups) {
    std::vector<std::pair<std::string, std::string>> r;
    for (auto &g : groups) r.push_back({g["name"].str(), W("ImageS.Label", {g["imageCount"].i64(), about(g)})});
    set_groups("ImageGroups", ImageGroupKey, "folder-symbolic", r);
}
void Window::set_driver_groups(const Json::Array &groups) {
    std::vector<std::pair<std::string, std::string>> r;
    for (auto &g : groups) r.push_back({g["name"].str(), W("PackageS.Label", {g["packageCount"].i64(), W(g["enabled"].b() ? "Enabled.Label" : "Disabled.Label"), about(g)})});
    set_groups("DriverGroups", DriverGroupKey, "folder-symbolic", r);
}
Task<> Window::load_groups() {
    auto s = session_;
    if (!s) co_return;
    try {
        Json images = co_await s->client->get("api/image-groups"), drivers = co_await s->client->get("api/driver-groups");
        if (s != session_) co_return;
        set_image_groups(images.arr());
        set_driver_groups(drivers.arr());
    } catch (const std::exception &e) { g_debug("groups: %s", e.what()); } // the pages tell
}

void Window::navigate(const std::string &key) {
    auto e = std::ranges::find(entries_, key, &Entry_::key);
    if (e == entries_.end()) { // a group that the sidebar does not have yet
        if (key != current_) show_page(key);
        return;
    }
    if (gtk_list_box_get_selected_row(GTK_LIST_BOX(list_)) == GTK_LIST_BOX_ROW(e->row) && key != current_) show_page(key);
    else gtk_list_box_select_row(GTK_LIST_BOX(list_), GTK_LIST_BOX_ROW(e->row));
    adw_navigation_split_view_set_show_content(ADW_NAVIGATION_SPLIT_VIEW(split_), TRUE);
}

// Images and packages dragged from a page are dropped on a group.
void Window::accept_drags() {
    GtkDropTarget *t = gtk_drop_target_new(G_TYPE_STRING, GdkDragAction(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    auto over = [this, t](const GValue *v, GValue *result) {
        GdkDragAction action = GdkDragAction(0);
        GtkListBoxRow *r = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list_), int(g_value_get_double(v + 1)));
        auto *key = r ? static_cast<const char *>(g_object_get_data(G_OBJECT(r), "key")) : nullptr;
        drop_key_.clear();
        if (key && context_ && context_->drag && context_->drag->accepts(key)) {
            // With Ctrl only the copy is left.
            GdkDrop *drop = gtk_drop_target_get_current_drop(t);
            action = drop && (gdk_drop_get_actions(drop) & GDK_ACTION_MOVE) ? GDK_ACTION_MOVE : GDK_ACTION_COPY;
            drop_key_ = key;
            drop_copy_ = action == GDK_ACTION_COPY;
            gtk_list_box_drag_highlight_row(GTK_LIST_BOX(list_), r);
        } else gtk_list_box_drag_unhighlight_row(GTK_LIST_BOX(list_));
        g_value_set_flags(result, action);
    };
    on(t, "enter", over);
    on(t, "motion", over);
    on(t, "leave", [this] { gtk_list_box_drag_unhighlight_row(GTK_LIST_BOX(list_)); });
    on(t, "drop", [this](const GValue *, GValue *result) {
        gtk_list_box_drag_unhighlight_row(GTK_LIST_BOX(list_));
        bool ok = !drop_key_.empty() && context_ && context_->drag;
        g_value_set_boolean(result, ok);
        // Once the drag has ended: dropping can open a dialog.
        if (ok) on_main([drag = *context_->drag, key = drop_key_, copy = drop_copy_, keep = Ref<GtkWidget>::keep(root)] { drag.drop(key, copy); });
    });
    gtk_widget_add_controller(list_, GTK_EVENT_CONTROLLER(t));
}

// ---- The pages ----

Page *Window::page() const {
    auto p = pages_.find(current_);
    return p == pages_.end() ? nullptr : p->second.part;
}

void Window::show_page(const std::string &key) {
    if (!session_) return;
    auto p = pages_.find(key);
    if (p == pages_.end()) {
        p = pages_.emplace(key, make_page(key, context_)).first;
        gtk_stack_add_child(GTK_STACK(content_), p->second->root);
    }
    current_ = key;
    if (GtkWidget *old = gtk_widget_get_parent(banner_)) adw_bin_set_child(ADW_BIN(old), nullptr);
    adw_bin_set_child(ADW_BIN(p->second->slot), banner_);
    gtk_stack_set_visible_child(GTK_STACK(content_), p->second->root);
    page_stale_ = false;
    if (watcher_) watcher_->set_polling(p->second->poll_seconds(), p->second->always_poll());
    p->second->activated();
}

void Window::close_page(const std::string &key) {
    auto p = pages_.find(key);
    if (p == pages_.end()) return;
    p->second->closed = true;
    if (gtk_widget_get_parent(banner_) == p->second->slot) adw_bin_set_child(ADW_BIN(p->second->slot), nullptr);
    gtk_stack_remove(GTK_STACK(content_), p->second->root);
    pages_.erase(p);
}
void Window::close_pages() {
    while (!pages_.empty()) close_page(std::string(pages_.begin()->first));
    current_.clear();
}

// ---- What changes on the server ----

void Window::start_watching() {
    stop_watching();
    watcher_ = std::make_shared<Watcher>(session_->client);
    watcher_->changed = [this](const std::vector<std::string> &topics, bool all) { changed(topics, all); };
    watcher_->polled = [this] {
        if (page() && !page()->topics().empty()) page_stale_ = true;
        refresh_when_possible();
    };
    watcher_->lost = [this] {
        if (connection_ != Connection::Lost) show_connection(Connection::Lost);
        gtk_widget_set_sensitive(banner_, TRUE);
    };
    watcher_->restored = [this] {
        show_connection(Connection::Restored);
        changed({}, true);
    };
    watcher_->ended = [this] { show_connection(Connection::Ended); };
    if (page()) watcher_->set_polling(page()->poll_seconds(), page()->always_poll());
    watcher_->start();
}
void Window::stop_watching() {
    if (watcher_) watcher_->stop();
    watcher_.reset();
    page_stale_ = tree_stale_ = false;
    if (refresh_timer_) g_source_remove(std::exchange(refresh_timer_, 0));
    show_connection(Connection::Fine);
}
void Window::check_connection() {
    if (watcher_ && !watcher_->is_lost()) watcher_->check_now();
}

void Window::changed(const std::vector<std::string> &topics, bool all) {
    if (page())
        for (auto &t : page()->topics()) page_stale_ = page_stale_ || all || std::ranges::count(topics, t);
    tree_stale_ = tree_stale_ || all || std::ranges::count(topics, "imageGroups") || std::ranges::count(topics, "driverGroups");
    refresh_when_possible();
}

bool Window::idle_screen() const {
    return session_ && !locked_ && !busy_ && !closing_ && !adw_application_window_get_visible_dialog(window_) && !file_dialog_open();
}

// Not while the user is in the middle of something, and never more than a tenth of the time.
void Window::refresh_when_possible() {
    if ((!page_stale_ && !tree_stale_) || !watcher_ || gtk_window_is_suspended(GTK_WINDOW(root))) return;
    if (!refresh_timer_)
        refresh_timer_ = g_timeout_add(500, [](gpointer p) -> gboolean {
            auto *self = static_cast<Window *>(p);
            if (!self->page_stale_ && !self->tree_stale_) { self->refresh_timer_ = 0; return G_SOURCE_REMOVE; }
            self->launch([self] { return self->refresh_now(); });
            return G_SOURCE_CONTINUE;
        }, this);
    launch([this] { return refresh_now(); });
}

Task<> Window::refresh_now() {
    if (refreshing_ || !watcher_ || watcher_->is_lost() || g_get_monotonic_time() < refresh_after_ || !idle_screen()) co_return;
    Page *p = page();
    if (p && !p->can_refresh()) co_return;
    // A context menu or a pressed button would act on rows that are gone.
    GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(root));
    if (GdkDevice *d = seat ? gdk_seat_get_pointer(seat) : nullptr; d && (gdk_device_get_modifier_state(d) & GDK_BUTTON1_MASK)) co_return;
    refreshing_ = true;
    gint64 start = g_get_monotonic_time();
    if (page_stale_ && p) {
        page_stale_ = false;
        auto keep = Ref<GtkWidget>::keep(p->root);
        co_await p->refresh();
    }
    if (tree_stale_) {
        tree_stale_ = false;
        co_await load_groups();
    }
    refreshing_ = false;
    gint64 now = g_get_monotonic_time();
    refresh_after_ = now + std::clamp<gint64>((now - start) * 10, G_USEC_PER_SEC, 30 * G_USEC_PER_SEC);
}

void Window::show_connection(Connection c) {
    connection_ = c;
    if (banner_timer_) g_source_remove(std::exchange(banner_timer_, 0));
    std::string host = session_ ? session_->client->endpoint.host : "", text, button;
    if (c == Connection::Lost) {
        GDateTime *now = g_date_time_new_now_local();
        char *time = g_date_time_format(now, "%H:%M");
        text = W("ConnectionLost.Message", {host, time});
        g_free(time);
        g_date_time_unref(now);
        button = W("TryNow.Label");
    } else if (c == Connection::Restored) {
        text = W("ConnectionRestored.Message", {host});
        banner_timer_ = g_timeout_add_seconds(5, [](gpointer p) -> gboolean {
            auto *self = static_cast<Window *>(p);
            self->banner_timer_ = 0;
            self->show_connection(Connection::Fine);
            return G_SOURCE_REMOVE;
        }, this);
    } else if (c == Connection::Ended) {
        text = W("SessionEnded.Message", {host});
        button = W("SignInAgain.Label");
    }
    if (!stack_ || !gtk_widget_get_first_child(stack_)) return; // the window is closing
    if (!text.empty()) {
        adw_banner_set_use_markup(ADW_BANNER(banner_), FALSE);
        adw_banner_set_title(ADW_BANNER(banner_), text.c_str());
        adw_banner_set_button_label(ADW_BANNER(banner_), button.empty() ? nullptr : button.c_str());
    }
    gtk_widget_set_sensitive(banner_, TRUE);
    adw_banner_set_revealed(ADW_BANNER(banner_), c != Connection::Fine);
}

// ---- The lock ----

void Window::watch_input() {
    auto touch = [this] { last_input_ = g_get_monotonic_time(); };
    auto add = [this](GtkEventController *c) {
        gtk_event_controller_set_propagation_phase(c, GTK_PHASE_CAPTURE);
        gtk_widget_add_controller(root, c);
        return c;
    };
    on(add(gtk_event_controller_key_new()), "key-pressed", [touch](const GValue *, GValue *r) { touch(); g_value_set_boolean(r, FALSE); });
    on(add(gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES)), "scroll", [touch](const GValue *, GValue *r) { touch(); g_value_set_boolean(r, FALSE); });
    on(add(gtk_event_controller_motion_new()), "motion", [this, touch](const GValue *v, GValue *) {
        // GTK also tells of a move when something appears under a still pointer.
        double x = g_value_get_double(v), y = g_value_get_double(v + 1);
        if (x == pointer_x_ && y == pointer_y_) return;
        pointer_x_ = x;
        pointer_y_ = y;
        touch();
    });
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    on(add(GTK_EVENT_CONTROLLER(click)), "pressed", touch);
    touch();
    idle_timer_ = g_timeout_add_seconds(5, [](gpointer p) -> gboolean {
        auto *self = static_cast<Window *>(p);
        int minutes = prefs().idle_lock_minutes;
        if (minutes <= 0 || !self->session_ || self->locked_) return G_SOURCE_CONTINUE;
        // An open dialog (an import, a job in progress...) is not sitting idle.
        if (!self->idle_screen()) self->last_input_ = g_get_monotonic_time();
        else if (g_get_monotonic_time() - self->last_input_ >= minutes * 60 * G_USEC_PER_SEC) self->lock();
        return G_SOURCE_CONTINUE;
    }, this);
}

GtkWidget *Window::build_lock() {
    lock_avatar_ = adw_avatar_new(96, "", TRUE);
    auto centered = [](const std::string &text, const char *css) {
        GtkWidget *l = label(text, css);
        gtk_label_set_xalign(GTK_LABEL(l), 0.5);
        gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
        return l;
    };
    lock_account_ = centered("", "dim-label");
    lock_password_ = password(L("MainForm", "lblLockPassword.Text"));
    on(lock_password_.row, "entry-activated", [this] { launch([this] { return unlock(); }); });
    lock_status_ = label("", "error");
    lock_button_ = text_button(W("btnUnlock.Text"), [this] { launch([this] { return unlock(); }); }, "suggested-action pill");
    lock_sign_out_ = text_button(W("btnLockSignOut.Text"), [this] { launch([this] { return sign_out_now(); }); }, "pill");
    GtkWidget *buttons = hbox(12, {lock_sign_out_, lock_button_});
    gtk_widget_set_halign(buttons, GTK_ALIGN_CENTER);
    GtkWidget *b = vbox(18, {lock_avatar_, centered(W("lblLockTitle.Text"), "title-1"), lock_account_, centered(W("YourCurrentSessionHasBeen.Message"), nullptr), group("", "", {lock_password_.row}), lock_status_, buttons});
    margins(b, 24);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    AdwToolbarView *view = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    GtkWidget *bar = adw_header_bar_new();
    adw_header_bar_set_show_title(ADW_HEADER_BAR(bar), FALSE);
    adw_toolbar_view_add_top_bar(view, bar);
    adw_toolbar_view_set_content(view, scrolled(clamped(b, 460)));
    return GTK_WIDGET(view);
}

void Window::update_lock() {
    for (auto *w : {lock_password_.row, lock_button_, lock_sign_out_}) gtk_widget_set_sensitive(w, !busy_);
    gtk_button_set_label(GTK_BUTTON(lock_button_), W(busy_ ? "Unlocking.Message" : "btnUnlock.Text").c_str());
}

void Window::lock() {
    locked_ = true;
    stop_watching(); // the page is read again when it is unlocked
    gtk_label_set_text(GTK_LABEL(lock_account_), (session_->name() + "\n" + W("Server2.Label", {value_text("Role", session_->admin() ? "Admin" : "Reader"), session_->client->endpoint.host})).c_str());
    gtk_label_set_text(GTK_LABEL(lock_status_), "");
    lock_password_.set("");
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(lock_password_.row), L("MainForm", "lblLockPassword.Text").c_str());
    update_lock();
    show_screen("lock");
    gtk_widget_grab_focus(lock_password_.row);
    if (session_->client->mode == AuthMode::Password && prefs().remember_password)
        launch([this]() -> Task<> {
            if (co_await secrets::has(session_->client->endpoint.host, unlock_user_) && locked_)
                adw_preferences_row_set_title(ADW_PREFERENCES_ROW(lock_password_.row), (L("MainForm", "lblLockPassword.Text") + " (" + N("SavedLeaveEmpty") + ")").c_str());
        });
}

// With the password of the same account. A Kerberos session asks for it too: its ticket would let anybody in.
Task<SessionPtr> Window::sign_in_again() {
    auto client = session_->client;
    std::string secret = lock_password_.text(), problem;
    bool saved = false, plain = client->mode == AuthMode::Password;
    try {
        if (secret.empty() && plain && prefs().remember_password) {
            secret = co_await secrets::lookup(client->endpoint.host, unlock_user_);
            saved = true;
        }
        if (!secret.empty()) co_return co_await sign_in(client->endpoint, client->mode, Credential{unlock_user_, secret});
        problem = W("EnterPassword.Message");
    } catch (const ApiError &e) {
        problem = e.status != 401 ? describe_error(e) : saved ? N("SavedPasswordGone") : W("WrongPasswordAccountCannotSign.Message");
        saved = saved && e.status == 401;
    } catch (const std::exception &e) { problem = describe_error(e); saved = false; }
    if (saved) co_await secrets::forget(client->endpoint.host, unlock_user_);
    gtk_label_set_text(GTK_LABEL(lock_status_), problem.c_str());
    co_return nullptr;
}

Task<> Window::unlock() {
    if (busy_ || !locked_ || !session_) co_return;
    gtk_label_set_text(GTK_LABEL(lock_status_), "");
    busy_ = true;
    update_lock();
    SessionPtr s = co_await sign_in_again();
    busy_ = false;
    update_lock();
    if (!s || !locked_ || !session_) {
        if (s) co_await sign_out(s);
        if (locked_) gtk_widget_grab_focus(lock_password_.row);
        co_return;
    }
    // The server signed in whoever the password was for: only the locked account may go on.
    if (!same(s->name(), session_->name())) {
        gtk_label_set_text(GTK_LABEL(lock_status_), W("CannotUnlockConnectionSignedAs.Message", {s->name(), session_->name()}).c_str());
        co_await sign_out(s);
        co_return;
    }
    auto old = session_;
    lock_password_.set("");
    locked_ = false;
    last_input_ = g_get_monotonic_time();
    if (s->admin() != old->admin()) {
        // Another role: the pages have other actions.
        std::string key = current_;
        close_pages();
        signed_in(s);
        navigate(key);
    } else {
        session_ = s;
        context_->session = s;
        show_screen("main");
        start_watching();
        launch([this] { return look_for_wds(); });
        if (page()) page()->reload();
    }
    co_await sign_out(old);
}

} // namespace sds
