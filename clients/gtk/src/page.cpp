// SPDX-License-Identifier: GPL-3.0-or-later
#include "page.hpp"
#include "dialogs.hpp"

namespace sds {

Page::Page(ContextPtr c, const std::string &title) : ctx(std::move(c)) {
    view = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    header = adw_header_bar_new();
    title_ = adw_window_title_new(title.c_str(), "");
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), title_);
    adw_toolbar_view_add_top_bar(view, header);
    slot = adw_bin_new();
    adw_toolbar_view_add_top_bar(view, slot);
    spinner_ = adw_spinner_new();
    gtk_widget_set_visible(spinner_, FALSE);
    error_label_ = label("", "error");
    selectable(error_label_);
    gtk_widget_set_hexpand(error_label_, TRUE);
    GtkWidget *close = icon_button("window-close-symbolic", L("JobPropertiesDialog", "btnClose.Text"), [this] { show_error(""); });
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_set_valign(close, GTK_ALIGN_START);
    GtkWidget *b = hbox(6, {error_label_, close});
    gtk_widget_set_margin_start(b, 12);
    gtk_widget_set_margin_end(b, 6);
    gtk_widget_set_margin_bottom(b, 6);
    error_ = gtk_revealer_new();
    gtk_revealer_set_child(GTK_REVEALER(error_), b);
    adw_toolbar_view_add_top_bar(view, error_);
    context_menu_ = g_menu_new();
    page_menu_ = g_menu_new();
    group_ = g_simple_action_group_new();
    toasts_ = adw_toast_overlay_new(); // around the content, so that a note never covers the action bar
    adw_toolbar_view_set_content(view, toasts_);
    own(GTK_WIDGET(view));
    gtk_widget_insert_action_group(root, "page", G_ACTION_GROUP(group_));
}

Page::~Page() {
    if (spinner_delay_) g_source_remove(spinner_delay_);
    g_object_unref(context_menu_);
    g_object_unref(page_menu_);
    g_object_unref(group_);
}

void Page::set_title(const std::string &t) { adw_window_title_set_title(ADW_WINDOW_TITLE(title_), t.c_str()); }
void Page::set_subtitle(const std::string &t) { adw_window_title_set_subtitle(ADW_WINDOW_TITLE(title_), t.c_str()); }

GtkWidget *Page::action_button(const std::string &id, const char *css) {
    for (auto &a : actions_) {
        if (a.id != id) continue;
        GtkWidget *b = gtk_button_new(), *c = adw_button_content_new();
        adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(c), a.icon);
        adw_button_content_set_label(ADW_BUTTON_CONTENT(c), a.text.c_str());
        gtk_button_set_child(GTK_BUTTON(b), c);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(b), ("page." + id).c_str());
        if (css) gtk_widget_add_css_class(b, css);
        gtk_widget_set_visible(b, admin() || !a.admin);
        return b;
    }
    return nullptr;
}

void Page::finish(GtkWidget *content, Grid *main, const std::string &noun) {
    main_ = main;
    noun_ = noun;
    if (!admin()) std::erase_if(actions_, [](auto &a) { return a.admin; });
    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_set_scope(GTK_SHORTCUT_CONTROLLER(keys), GTK_SHORTCUT_SCOPE_MANAGED);
    bool selection = false;
    for (auto &a : actions_) {
        GSimpleAction *s = g_simple_action_new(a.id.c_str(), nullptr);
        on(s, "activate", [this, work = a.run] { if (waiting_ == 0) run(work); });
        g_action_map_add_action(G_ACTION_MAP(group_), G_ACTION(s));
        g_object_unref(s);
        if (!a.accel.empty()) {
            GtkShortcut *k = gtk_shortcut_new(gtk_shortcut_trigger_parse_string(a.accel.c_str()), gtk_named_action_new(("page." + a.id).c_str()));
            // Delete and Enter belong to the list; in a text field they edit.
            if (a.need == Need::Nothing || !main) gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), k);
            else {
                GtkEventController *local = gtk_shortcut_controller_new();
                gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(local), k);
                gtk_event_controller_set_propagation_phase(local, GTK_PHASE_CAPTURE);
                gtk_widget_add_controller(main->view(), local);
            }
        }
        selection = selection || a.need != Need::Nothing;
        if (a.primary) {
            GtkWidget *b = gtk_button_new();
            GtkWidget *c = adw_button_content_new();
            adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(c), a.icon);
            adw_button_content_set_label(ADW_BUTTON_CONTENT(c), a.text.c_str());
            adw_button_content_set_can_shrink(ADW_BUTTON_CONTENT(c), TRUE);
            gtk_button_set_child(GTK_BUTTON(b), c);
            gtk_actionable_set_action_name(GTK_ACTIONABLE(b), ("page." + a.id).c_str());
            adw_header_bar_pack_start(ADW_HEADER_BAR(header), b);
        }
    }
    gtk_widget_add_controller(root, keys);
    menu_button_ = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu_button_), "view-more-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_button_), G_MENU_MODEL(page_menu_));
    set_tooltip(menu_button_, T("ActionSidebar", "Actions.Label"));
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), menu_button_);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), icon_button("view-refresh-symbolic", T("MainForm", "RefreshToolStripMenuItem.Text"), [this] { reload(); }));
    if (search_bar_) {
        GtkWidget *t = gtk_toggle_button_new();
        gtk_button_set_icon_name(GTK_BUTTON(t), "system-search-symbolic");
        set_tooltip(t, T("ComputersPage", "btnSearch.Text"));
        g_object_bind_property(t, "active", search_bar_, "search-mode-enabled", GBindingFlags(G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE));
        adw_header_bar_pack_end(ADW_HEADER_BAR(header), t);
        gtk_search_bar_set_key_capture_widget(GTK_SEARCH_BAR(search_bar_), main ? main->view() : root);
        GtkEventController *f = gtk_shortcut_controller_new();
        gtk_shortcut_controller_set_scope(GTK_SHORTCUT_CONTROLLER(f), GTK_SHORTCUT_SCOPE_MANAGED);
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(f), gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control>f"),
            gtk_callback_action_new([](GtkWidget *, GVariant *, gpointer p) -> gboolean {
                gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(p), TRUE);
                return TRUE;
            }, search_bar_, nullptr)));
        gtk_widget_add_controller(root, f);
    }
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), spinner_);
    if (selection && main) {
        bar_ = gtk_action_bar_new();
        bar_label_ = label("", "heading", false);
        gtk_label_set_ellipsize(GTK_LABEL(bar_label_), PANGO_ELLIPSIZE_END);
        gtk_widget_set_margin_start(bar_label_, 6);
        bar_box_ = hbox(6);
        bar_more_ = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(bar_more_), "view-more-symbolic");
        gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(bar_more_), G_MENU_MODEL(context_menu_));
        gtk_menu_button_set_direction(GTK_MENU_BUTTON(bar_more_), GTK_ARROW_UP);
        gtk_action_bar_pack_start(GTK_ACTION_BAR(bar_), bar_label_);
        gtk_action_bar_pack_end(GTK_ACTION_BAR(bar_), bar_more_);
        gtk_action_bar_pack_end(GTK_ACTION_BAR(bar_), bar_box_);
        gtk_action_bar_set_revealed(GTK_ACTION_BAR(bar_), FALSE);
        adw_toolbar_view_add_bottom_bar(view, bar_);
    }
    build_menus();
    if (main) {
        main->set_menu(G_MENU_MODEL(context_menu_));
        main->selection_changed = [this] { update_actions(); };
    }
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts_), content);
    update_actions();
}

void Page::build_menus() {
    g_menu_remove_all(context_menu_);
    g_menu_remove_all(page_menu_);
    if (bar_box_)
        while (GtkWidget *w = gtk_widget_get_first_child(bar_box_)) gtk_box_remove(GTK_BOX(bar_box_), w);
    GMenu *danger = g_menu_new();
    int shown = 0, total = 0;
    for (auto &a : actions_) total += a.need != Need::Nothing;
    for (auto &a : actions_) {
        std::string name = "page." + a.id;
        if (a.need == Need::Nothing) {
            if (!a.primary) g_menu_append(page_menu_, a.text.c_str(), name.c_str());
            continue;
        }
        g_menu_append(a.danger ? danger : context_menu_, a.text.c_str(), name.c_str());
        // The first ones as buttons, and the one that deletes; the menu has them all.
        if (!bar_box_ || !(shown < 3 || a.danger)) continue;
        shown++;
        GtkWidget *b = gtk_button_new();
        if (a.danger) {
            gtk_button_set_icon_name(GTK_BUTTON(b), a.icon);
            set_tooltip(b, a.text);
        } else {
            GtkWidget *c = adw_button_content_new();
            adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(c), a.icon);
            adw_button_content_set_label(ADW_BUTTON_CONTENT(c), a.text.c_str());
            adw_button_content_set_can_shrink(ADW_BUTTON_CONTENT(c), TRUE);
            gtk_button_set_child(GTK_BUTTON(b), c);
        }
        gtk_actionable_set_action_name(GTK_ACTIONABLE(b), name.c_str());
        gtk_box_append(GTK_BOX(bar_box_), b);
    }
    if (bar_more_) gtk_widget_set_visible(bar_more_, shown < total);
    if (g_menu_model_get_n_items(G_MENU_MODEL(danger))) g_menu_append_section(context_menu_, nullptr, G_MENU_MODEL(danger));
    g_object_unref(danger);
    gtk_widget_set_visible(menu_button_, g_menu_model_get_n_items(G_MENU_MODEL(page_menu_)) > 0);
}

void Page::enable(const std::string &id, bool on) {
    if (GAction *a = g_action_map_lookup_action(G_ACTION_MAP(group_), id.c_str())) g_simple_action_set_enabled(G_SIMPLE_ACTION(a), on);
}
void Page::relabel(const std::string &id, const std::string &text, const char *icon) {
    for (auto &a : actions_) {
        if (a.id != id || a.text == text) continue;
        a.text = text;
        a.icon = icon;
        build_menus();
        return;
    }
}

void Page::update_actions() {
    size_t n = main_ ? main_->selected().size() : 0;
    for (auto &a : actions_)
        if (a.need != Need::Nothing) enable(a.id, a.need == Need::Any ? n > 0 : n == 1);
    if (bar_) {
        gtk_action_bar_set_revealed(GTK_ACTION_BAR(bar_), n > 0);
        if (n > 0 && !noun_.empty()) gtk_label_set_text(GTK_LABEL(bar_label_), T("Items", noun_ + (n == 1 ? ".Selected.One" : ".Selected.Many"), {n}).c_str());
    }
    selection_changed();
}

void Page::add_search(const std::string &placeholder, std::function<void(const std::string &)> changed) {
    search_bar_ = gtk_search_bar_new();
    search_entry_ = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search_entry_), placeholder.c_str());
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search_entry_), 350);
    gtk_widget_set_size_request(search_entry_, 320, -1);
    gtk_search_bar_set_child(GTK_SEARCH_BAR(search_bar_), search_entry_);
    gtk_search_bar_connect_entry(GTK_SEARCH_BAR(search_bar_), GTK_EDITABLE(search_entry_));
    on(search_entry_, "search-changed", [this, changed] { changed(trim(gtk_editable_get_text(GTK_EDITABLE(search_entry_)))); });
    adw_toolbar_view_add_top_bar(view, search_bar_);
}
void Page::add_bar(GtkWidget *w) { adw_toolbar_view_add_top_bar(view, w); }
void Page::focus_list() { if (main_ && main_->count()) gtk_widget_grab_focus(main_->view()); }
void Page::activated() { reload(); }

// ---- Loading and errors ----

void Page::begin_wait() {
    if (waiting_++ > 0) return;
    spinner_delay_ = g_timeout_add(400, [](gpointer p) -> gboolean {
        auto *self = static_cast<Page *>(p);
        // While a dialog is open the user is at work, not the page.
        GtkWindow *w = window_of(self->root);
        if (w && ADW_IS_APPLICATION_WINDOW(w) && adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w))) return G_SOURCE_CONTINUE;
        self->spinner_delay_ = 0;
        gtk_widget_set_visible(self->spinner_, TRUE);
        return G_SOURCE_REMOVE;
    }, this);
}
void Page::end_wait() {
    if (--waiting_ > 0) return;
    if (spinner_delay_) g_source_remove(spinner_delay_);
    spinner_delay_ = 0;
    gtk_widget_set_visible(spinner_, FALSE);
}
void Page::show_error(const std::string &text) {
    if (!text.empty()) gtk_label_set_text(GTK_LABEL(error_label_), text.c_str());
    gtk_revealer_set_reveal_child(GTK_REVEALER(error_), !text.empty());
    stale_error_ = false;
}
void Page::failed(const std::exception &e) { show_error(describe_error(e)); }

static bool connection_failure(const std::exception &e) {
    auto *a = dynamic_cast<const ApiError *>(&e);
    return a && a->status == 0;
}

Task<> Page::attempt(std::function<Task<>()> work, bool loading) {
    begin_wait();
    std::exception_ptr problem;
    try {
        co_await work();
        show_error("");
    } catch (...) { problem = std::current_exception(); }
    end_wait();
    if (!problem || closed) co_return;
    std::string text;
    bool offline = false;
    try { std::rethrow_exception(problem); }
    catch (const Cancelled &) { notify(T("SdsPage", "Cancelled.Message")); co_return; }
    catch (const std::exception &e) {
        text = describe_error(e);
        offline = connection_failure(e);
    }
    if (offline && ctx->connection_failed) ctx->connection_failed();
    if (loading || offline) {
        show_error(text);
        stale_error_ = offline;
    } else co_await tell(root, "", text);
}

void Page::reload() { launch([this] { return attempt([this] { return load(); }, true); }); }
void Page::run(std::function<Task<>()> work) { launch([this, work] { return attempt(work, false); }); }

Task<> Page::refresh() {
    try {
        co_await load_live();
        if (stale_error_) show_error("");
    } catch (const Cancelled &) {
    } catch (const std::exception &e) {
        if (closed) co_return;
        if (connection_failure(e)) {
            if (ctx->connection_failed) ctx->connection_failed(); // the shell tells
        } else {
            show_error(describe_error(e));
            stale_error_ = true;
        }
    }
}

// ---- Shared work ----

Task<> stop_if_failed(std::vector<std::string> failures, size_t total) {
    if (failures.empty()) co_return;
    std::string text = join(failures, "\n");
    if (total > 1) text = T("SdsPage", "Failed.Message", {failures.size(), total}) + "\n" + text;
    throw std::runtime_error(text);
}

Task<> Page::batch(std::vector<Json> items, std::function<std::string(const Json &)> name, std::function<Task<>(const Json &)> work, std::string done) {
    std::vector<std::string> failures;
    for (auto &i : items) {
        try { co_await work(i); }
        catch (const std::exception &e) { failures.push_back((items.size() == 1 ? "" : name(i) + ": ") + describe_error(e)); }
    }
    co_await load();
    co_await stop_if_failed(failures, items.size());
    notify(done);
}

std::string ask_about(const std::string &question, const std::vector<std::string> &names, const std::string &note) {
    std::string text;
    if (names.size() == 1) text = T("Items", question + ".One", {names[0]});
    else {
        size_t shown = names.size() > 11 ? 10 : names.size();
        text = T("Items", question + ".Many", {names.size()}) + "\n\n" + join({names.begin(), names.begin() + long(shown)}, "\n");
        if (shown < names.size()) text += "\n" + T("Items", "More", {names.size() - shown});
    }
    return note.empty() ? text : text + "\n\n" + note;
}

Json job_result(const Json &job) {
    try { return Json::parse(job["resultJson"].str()); }
    catch (const std::exception &) { return {}; }
}
Column text_column(const std::string &title, const std::string &member, bool mono, bool expand) {
    return {.title = title, .text = [member](const Json &i) { return i[member].str(); }, .sort = {}, .css = {}, .mono = mono, .expand = expand};
}
Column date_column(const std::string &title, const std::string &member) {
    return {.title = title, .text = [member](const Json &i) { return format_date(i[member].str()); }, .sort = [member](const Json &i) { return Json(unix_time(i[member].str())); }, .css = {}};
}
Column number_column(const std::string &title, const std::string &member) {
    return {.title = title, .text = [member](const Json &i) { return i[member].str(); }, .sort = [member](const Json &i) { return i[member]; }, .css = {}};
}
std::vector<std::string> names_in(const std::vector<Json> &items, const std::string &member) {
    std::vector<std::string> r;
    for (auto &i : items) r.push_back(i[member].str());
    return r;
}
const char *job_css(const Json &j) {
    std::string s = j["status"].str();
    return s == "Succeeded" ? "success" : s == "Failed" ? "error" : "warning";
}

Task<Json> Page::track(Json job, std::string title) {
    Json finished = co_await track_job(root, api(), job, title);
    if (finished.null()) notify(T("SdsPage", "RunningBackgroundSeeJobs.Message", {title}));
    else if (finished["status"].str() == "Failed") show_error(T("SdsPage", "Failed.Label", {title, finished["error"].str()}));
    co_return finished;
}
Task<std::vector<Json>> Page::track_all(std::vector<Json> jobs, std::string title) {
    std::vector<Json> done;
    for (size_t i = 0; i < jobs.size(); i++) {
        Json r = co_await track(jobs[i], jobs.size() == 1 ? title : T("SdsPage", "Of.Label", {title, i + 1, jobs.size()}));
        if (r.null()) break;
        done.push_back(r);
    }
    co_return done;
}

Task<> Page::download_job(Json job, std::string name) {
    if (name.empty()) name = "export";
    if (!lower(name).ends_with(".wim")) name += ".wim";
    std::string target = co_await save_file(root, T("SdsPage", "SaveExportedImage.Label"), replace_all(name, "/", ""), filters(T("SdsPage", "WindowsImagesWimWimAll.Message")));
    if (target.empty()) co_return;
    std::string path = "api/jobs/" + seg(job["id"].str()) + "/file";
    auto client = api();
    co_await transfer(root, T("SdsPage", "Downloading.Label"), T("SdsPage", "Saving.Message", {basename_of(target)}),
                      [=](Progress p, Cancel c) { return client->download(path, target, p, c); });
    notify(T("SdsPage", "Saved.Message", {target}));
}

Task<> Page::add_images(std::string group, std::string file) {
    auto r = co_await image_add_wizard(root, api(), group, file);
    if (!r.done) co_return;
    if (!r.jobs.empty()) {
        if (!job_finished(r.jobs[0])) notify(T("SdsPage", "ImagesAreBeingAddedBackground.Message"));
        else if (r.jobs[0]["status"].str() == "Succeeded") notify(T("SdsPage", "ImagesAdded.Message"));
    }
    if (ctx->image_groups_changed) ctx->image_groups_changed((co_await api()->get("api/image-groups")).arr());
    if (!closed) co_await load();
}
Task<> Page::add_computer() {
    if (!co_await computer_add_wizard(root, api())) co_return;
    notify(T("SdsPage", "ComputerAdded.Message"));
    co_await load();
}
static std::string drivers_note(const std::vector<Json> &jobs) {
    bool running = false, good = !jobs.empty();
    for (auto &j : jobs) {
        running = running || !job_finished(j);
        good = good && j["status"].str() == "Succeeded";
    }
    return running ? T("SdsPage", "DriversAreBeingAddedBackground.Message") : good ? T("SdsPage", "FinishedAddingDrivers.Message") : "";
}
Task<> Page::add_drivers(std::string file) {
    auto r = co_await driver_add_wizard(root, api(), file);
    if (!r.done) co_return;
    if (auto n = drivers_note(r.jobs); !n.empty()) notify(n);
    if (r.group_created && ctx->driver_groups_changed) ctx->driver_groups_changed((co_await api()->get("api/driver-groups")).arr());
    co_await load();
}
Task<> Page::add_driver_pack(std::string file) {
    auto r = co_await driver_pack_wizard(root, api(), file);
    if (!r.done) co_return;
    if (auto n = drivers_note(r.jobs); !n.empty()) notify(n);
    if (r.group_created && ctx->driver_groups_changed) ctx->driver_groups_changed((co_await api()->get("api/driver-groups")).arr());
    co_await load();
}
Task<> Page::new_transmission() {
    auto images = (co_await api()->get("api/images")).arr();
    if (images.empty()) throw std::runtime_error(T("SdsPage", "TransmissionNeedsInstallImageAdd.Message"));
    if (!co_await new_multicast(root, api(), images)) co_return;
    notify(T("SdsPage", "TransmissionCreated.Message"));
    co_await load();
}

void Page::drag_packages(Grid *grid, const std::string &except) {
    grid->set_draggable([this, grid, except](bool started) {
        if (!started) { ctx->drag.reset(); return; }
        auto packages = grid->selected();
        auto group_of = [except](const std::string &key) -> std::string {
            if (!key.starts_with(DriverGroupKey)) return "";
            std::string g = key.substr(DriverGroupKey.size());
            return same(g, except) ? "" : g;
        };
        ctx->drag = Drag{
            [=](const std::string &key) {
                std::string g = group_of(key);
                if (g.empty()) return false;
                for (auto &p : packages) {
                    auto in = p["groups"].strings();
                    if (std::find(in.begin(), in.end(), g) == in.end()) return true;
                }
                return false; // it has them all already
            },
            [=, this](const std::string &key, bool) {
                std::string g = group_of(key);
                run([=, this]() -> Task<> {
                    Json ids(Json::Array{});
                    for (auto &p : packages) ids.push(p["id"]);
                    co_await api()->post("api/driver-groups/" + seg(g) + "/packages", Json::object({{"packageIds", ids}}));
                    notify(count_text(packages.size(), "Package.AddedTo", g));
                    co_await load();
                });
            }};
    });
}

} // namespace sds
