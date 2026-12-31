// SPDX-License-Identifier: GPL-3.0-or-later
// Overview, jobs, multicast and the settings of the server.
#include "dialogs.hpp"
#include "page.hpp"

namespace sds {
namespace {

std::string O(const char *key, std::vector<Arg> args = {}) { return T("OverviewPage", key, args); }
std::string J(const char *key, std::vector<Arg> args = {}) { return T("JobsPage", key, args); }
std::string M(const char *key, std::vector<Arg> args = {}) { return T("MulticastPage", key, args); }
std::string S(const char *key, std::vector<Arg> args = {}) { return T("SettingsPage", key, args); }

std::string described(const Json &j) { return j["description"].str() + (j["error"].str().empty() ? "" : " - " + j["error"].str()); }

// ---- Overview ----

class OverviewPage : public Page {
    struct Tile { const char *caption, *count, *page, *icon; GtkWidget *number = nullptr; };
    std::vector<Tile> tiles_ = {{"tileImageGroups.Caption", "imageGroups", "ImageGroups", "folder-symbolic"}, {"tileImages.Caption", "images", "ImageGroups", "drive-harddisk-symbolic"},
                                {"tileDriverPackages.Caption", "driverPackages", "DriverPackages", "application-x-firmware-symbolic"}, {"tileDriverGroups.Caption", "driverGroups", "DriverGroups", "folder-symbolic"},
                                {"tileComputers.Caption", "computers", "Computers", "computer-symbolic"}, {"tilePending.Caption", "pendingDevices", "Pending", "dialog-question-symbolic"},
                                {"tileMulticast.Caption", "multicastTransmissions", "Multicast", "network-transmit-symbolic"}};
    GtkWidget *attention_, *jobs_, *info_[7];
    std::vector<GtkWidget *> attention_rows_, job_rows_;
    std::string shown_attention_, shown_jobs_;
    Json server_;

public:
    explicit OverviewPage(ContextPtr c) : Page(std::move(c), T("MainForm", "OverviewToolStripMenuItem.Text")) {
        add_action({.id = "images", .text = O("btnAddImages.Text"), .icon = "drive-harddisk-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return add_images(""); }});
        add_action({.id = "drivers", .text = O("btnImportDrivers.Text"), .icon = "application-x-firmware-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return add_drivers(); }});
        add_action({.id = "computer", .text = O("btnAddComputer.Text"), .icon = "computer-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return add_computer(); }});
        add_action({.id = "cast", .text = O("btnNewTransmission.Text"), .icon = "network-transmit-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return new_transmission(); }});
        add_action({.id = "check", .text = O("btnReconcile.Text"), .icon = "object-select-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return reconcile(); }});
        add_action({.id = "shareimages", .text = O("btnOpenImagesShare.Text"), .icon = "folder-open-symbolic", .need = Need::Nothing, .admin = false, .accel = "", .run = [this] { return open_share("images"); }});
        add_action({.id = "sharedrivers", .text = O("btnOpenDriversShare.Text"), .icon = "folder-open-symbolic", .need = Need::Nothing, .admin = false, .accel = "", .run = [this] { return open_share("drivers"); }});
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 2);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 4);
        gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 12);
        gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 12);
        for (auto &t : tiles_) {
            t.number = label("–", "title-1 numeric", false);
            GtkWidget *icon = gtk_image_new_from_icon_name(t.icon);
            gtk_widget_set_hexpand(icon, TRUE);
            gtk_widget_set_halign(icon, GTK_ALIGN_END);
            gtk_widget_add_css_class(icon, "dim-label");
            GtkWidget *caption = label(O(t.caption), "caption-heading", false);
            gtk_label_set_ellipsize(GTK_LABEL(caption), PANGO_ELLIPSIZE_END);
            GtkWidget *inside = vbox(6, {hbox(6, {t.number, icon}), caption});
            margins(inside, 12);
            GtkWidget *b = gtk_button_new();
            gtk_button_set_child(GTK_BUTTON(b), inside);
            gtk_widget_add_css_class(b, "card");
            on(b, "clicked", [this, page = std::string(t.page)] { ctx->navigate(page); });
            gtk_flow_box_append(GTK_FLOW_BOX(flow), b);
            gtk_widget_set_focusable(gtk_widget_get_parent(b), FALSE); // the button has the focus, not its cell
        }
        attention_ = group(O("lblAttentionHeading.Text"));
        GtkWidget *about = group(O("lblServerHeading.Text"));
        const char *captions[] = {"lblServerCaption.Text", "lblVersionCaption.Text", "lblRootCaption.Text", "lblImagesShareCaption.Text", "lblDriversShareCaption.Text", "lblDataDirectoryCaption.Text", "lblActiveDirectoryCaption.Text"};
        for (int i = 0; i < 7; i++) add(about, info_[i] = info_row(L("OverviewPage", captions[i]), ""));
        jobs_ = group(O("lblJobsHeading.Text"));
        adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(jobs_), text_button(T("MainForm", "JobsToolStripMenuItem.Text"), [this] { ctx->navigate("Jobs"); }, "flat"));
        GtkWidget *all = vbox(24, {flow, attention_});
        if (admin()) {
            GtkWidget *quick = adw_wrap_box_new();
            adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(quick), 12);
            adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(quick), 12);
            for (auto *id : {"images", "drivers", "computer", "cast"}) adw_wrap_box_append(ADW_WRAP_BOX(quick), action_button(id));
            gtk_box_append(GTK_BOX(all), vbox(12, {label(O("lblQuickActions.Text"), "heading"), quick}));
        }
        gtk_box_append(GTK_BOX(all), jobs_);
        gtk_box_append(GTK_BOX(all), about);
        margins(all, 24);
        finish(scrolled(clamped(all, 860)));
    }
    std::vector<std::string> topics() const override { return {"imageGroups", "images", "drivers", "driverGroups", "computers", "pendingDevices", "multicast", "jobs"}; }
    int poll_seconds() const override { return 5; }

private:
    static void replace(GtkWidget *group, std::vector<GtkWidget *> &old, std::vector<GtkWidget *> fresh) {
        for (auto *w : old) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(group), w);
        for (auto *w : fresh) add(group, w);
        old = std::move(fresh);
    }
    GtkWidget *link(const std::string &text, const char *page, const char *icon, const char *css) {
        GtkWidget *r = adw_action_row_new(), *i = gtk_image_new_from_icon_name(icon);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), text.c_str());
        adw_action_row_set_title_lines(ADW_ACTION_ROW(r), 0);
        if (css) gtk_widget_add_css_class(i, css);
        adw_action_row_add_prefix(ADW_ACTION_ROW(r), i);
        if (page) {
            adw_action_row_add_suffix(ADW_ACTION_ROW(r), gtk_image_new_from_icon_name("go-next-symbolic"));
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), TRUE);
            on(r, "activated", [this, p = std::string(page)] { ctx->navigate(p); });
        }
        return r;
    }
    Task<> load() override {
        server_ = co_await api()->get("api/server");
        Json jobs = co_await api()->get("api/jobs" + query("take", "20"));
        const Json &n = server_["counts"];
        set_subtitle(O("ConnectedSDS.Message", {server_["server"].str(), server_["version"].str()}));
        for (auto &t : tiles_) {
            gtk_label_set_text(GTK_LABEL(t.number), std::to_string(n[t.count].i64()).c_str());
            if (std::string(t.count) == "pendingDevices") (n[t.count].i64() ? gtk_widget_add_css_class : gtk_widget_remove_css_class)(t.number, "warning");
        }
        std::string values[] = {server_["server"].str(), server_["version"].str(), server_["root"].str(), server_["shares"]["images"].str(), server_["shares"]["drivers"].str(),
                                server_["dataDirectory"].str(), O(server_["activeDirectory"].b() ? "Enabled.Label" : "DisabledLocalDatabaseOnly.Label")};
        for (int i = 0; i < 7; i++) set_info(info_[i], values[i]);
        enable("shareimages", !values[3].empty());
        enable("sharedrivers", !values[4].empty());
        show_attention(n, jobs.arr());
        show_recent(jobs.arr());
    }
    void show_attention(const Json &n, const Json::Array &jobs) {
        double since = double(g_get_real_time()) / 1e6 - 86400;
        size_t failed = 0, running = 0;
        std::string last;
        for (auto &j : jobs) {
            if (!job_finished(j)) running++;
            if (j["status"].str() != "Failed" || unix_time((j["completedUtc"].null() ? j["createdUtc"] : j["completedUtc"]).str()) < since) continue;
            if (!failed++) last = j["description"].str();
        }
        // Only when something changed, or a click could land on a row that is being replaced.
        std::string now = n["pendingDevices"].str() + "|" + std::to_string(failed) + "|" + last + "|" + std::to_string(running) + "|" + n["imageGroups"].str();
        if (now == shown_attention_) return;
        shown_attention_ = now;
        std::vector<GtkWidget *> rows;
        if (n["pendingDevices"].i64()) rows.push_back(link(O("DeviceSWaitingApproval.Label", {n["pendingDevices"].i64()}), "Pending", "dialog-question-symbolic", "warning"));
        if (failed) rows.push_back(link(O("JobSFailedLast24.Message", {failed, last}), "Jobs", "dialog-error-symbolic", "error"));
        if (running) rows.push_back(link(O("JobSRunning.Label", {running}), "Jobs", "content-loading-symbolic", "accent"));
        if (!n["imageGroups"].i64()) rows.push_back(link(O("NoImageGroupYetCreate.Message"), "ImageGroups", "folder-new-symbolic", nullptr));
        if (rows.empty()) rows.push_back(link(O("NothingNeedsAttention.Message"), nullptr, "object-select-symbolic", "success"));
        replace(attention_, attention_rows_, rows);
    }
    void show_recent(Json::Array jobs) {
        if (jobs.size() > 6) jobs.resize(6);
        std::string now = Json(jobs).dump();
        if (now == shown_jobs_) return;
        shown_jobs_ = now;
        std::vector<GtkWidget *> rows;
        for (auto &j : jobs) {
            GtkWidget *r = adw_action_row_new();
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), described(j).c_str());
            adw_action_row_set_subtitle(ADW_ACTION_ROW(r), (value_text("JobType", j["type"].str()) + "  ·  " + format_date(j["createdUtc"].str())).c_str());
            std::string s = value_text("JobStatus", j["status"].str());
            if (!job_finished(j)) s += " " + j["progress"].str() + "%";
            adw_action_row_add_suffix(ADW_ACTION_ROW(r), label(s, job_css(j), false));
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), TRUE);
            on(r, "activated", [this, j] { show_jobs(root, api(), {j}); });
            rows.push_back(r);
        }
        if (rows.empty()) {
            GtkWidget *r = adw_action_row_new();
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), O("gridRecentJobs.EmptyText").c_str());
            gtk_widget_add_css_class(r, "dim-label");
            rows.push_back(r);
        }
        replace(jobs_, job_rows_, rows);
    }
    // \\server\share is smb://server/share here.
    Task<> open_share(std::string which) {
        std::string path = trim(replace_all(server_["shares"][which].str(), "\\", "/"));
        while (path.starts_with("/")) path.erase(0, 1);
        std::vector<std::string> parts;
        for (auto &p : split(path, "/")) if (!p.empty()) parts.push_back(seg(p));
        if (!parts.empty()) open_uri(root, "smb://" + join(parts, "/"));
        co_return;
    }
    Task<> reconcile() {
        if (!co_await ask(root, O("btnReconcile.Text"), O("CompareDatabaseIMAGESDRIVERSFolders.Message"), O("btnReconcile.Text"))) co_return;
        Json r = co_await api()->send("POST", "api/server/reconcile", {}, {}, 600);
        co_await load();
        std::string text;
        const std::pair<const char *, const char *> parts[] = {{"ImageGroupsImported.Label", "groupsImported"}, {"ImageGroupsRecreated.Label", "groupsRecreated"}, {"ImagesImported.Label", "imagesImported"},
            {"ImagesMissing.Label", "imagesMissing"}, {"ImagesRestored.Label", "imagesRestored"}, {"DriverPackagesImported.Label", "driversImported"}, {"DriverPackagesMissing.Label", "driversMissing"},
            {"DriverFoldersIgnored.Label", "driverFoldersIgnored"}, {"Errors.Label", "errors"}};
        for (auto &[title, member] : parts) {
            text += O(title) + ": " + std::to_string(r[member].arr().size()) + "\n";
            for (auto &i : r[member].strings()) text += "    " + i + "\n";
        }
        show_text(root, O("ConsistencyReport.Label"), text);
        notify(O("ConsistencyCheckFinished.Message"));
    }
};

// ---- Jobs ----

class JobsPage : public Page {
public:
    explicit JobsPage(ContextPtr c) : Page(std::move(c), T("MainForm", "JobsToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            date_column(J("colCreated.HeaderText"), "createdUtc"), {.title = J("colType.HeaderText"), .text = [](const Json &j) { return value_text("JobType", j["type"].str()); }, .sort = {}, .css = {}},
            {.title = J("colDescription.HeaderText"), .text = described, .sort = {}, .css = {}, .expand = true},
            {.title = J("colStatus.HeaderText"), .text = [](const Json &j) { return value_text("JobStatus", j["status"].str()); }, .sort = {}, .css = job_css},
            {.title = J("colProgress.HeaderText"), .text = describe_progress, .sort = [](const Json &j) { return j["progress"]; }, .css = {}},
            text_column(J("colRequestedBy.HeaderText"), "requestedBy"), date_column(J("colCompleted.HeaderText"), "completedUtc")}, J("gridJobs.EmptyText")));
        add_action({.id = "details", .text = J("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::Any, .admin = false, .accel = "<Alt>Return", .run = [this] { return details(); }});
        add_action({.id = "download", .text = J("btnDownload.Text"), .icon = "folder-download-symbolic", .need = Need::One, .admin = false, .accel = "<Control>s", .run = [this] { return download(); }});
        auto_ = gtk_toggle_button_new();
        gtk_button_set_icon_name(GTK_BUTTON(auto_), "media-playback-start-symbolic");
        set_tooltip(auto_, J("btnAutoRefresh.Text"));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_), TRUE);
        on(auto_, "toggled", [this] { if (following()) reload(); });
        adw_header_bar_pack_start(ADW_HEADER_BAR(header), auto_);
        grid_->activated = [this] { run([this] { return details(); }); };
        finish(grid_->widget, grid_, "Job");
    }
    std::vector<std::string> topics() const override { return following() ? std::vector<std::string>{"jobs"} : std::vector<std::string>{}; }
    int poll_seconds() const override { return 2; }

private:
    Grid *grid_;
    GtkWidget *auto_;
    bool following() const { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(auto_)); }
    Task<> load() override {
        std::string path = "api/jobs" + query("take", "100");
        grid_->set_items((co_await api()->get(path)).arr());
    }
    static bool has_file(const Json &j) { return j["type"].str() == "ExportImage" && j["status"].str() == "Succeeded" && job_result(j)["staged"].b(); }
    void selection_changed() override { enable("download", has_file(grid_->single())); }
    Task<> details() {
        show_jobs(root, api(), grid_->selected());
        co_return;
    }
    Task<> download() {
        Json j = grid_->single();
        co_await download_job(j, job_result(j)["name"].str());
    }
};

// ---- Multicast ----

class MulticastPage : public Page {
public:
    explicit MulticastPage(ContextPtr c) : Page(std::move(c), T("MainForm", "MulticastTransmissionsToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(M("colName.HeaderText"), "name", false, true),
            {.title = M("colImage.HeaderText"), .text = [](const Json &t) { return t["imageName"].str().empty() ? M("UnknownImage.Label") : t["imageName"].str(); }, .sort = {}, .css = {}},
            {.title = M("colType.HeaderText"), .text = [](const Json &t) { return value_text("MulticastType", t["type"].str()); }, .sort = {}, .css = {}},
            {.title = M("colState.HeaderText"), .text = [](const Json &t) { return value_text("MulticastState", t["state"].str()); }, .sort = {},
             .css = [](const Json &t) -> const char * { std::string s = t["state"].str(); return failed_sender(t) ? "error" : s == "Active" ? "success" : s == "Waiting" ? "warning" : nullptr; }},
            {.title = M("colCriteria.HeaderText"), .text = criteria, .sort = {}, .css = {}}, number_column(M("colClients.HeaderText"), "connectedClients"),
            {.title = M("colSession.HeaderText"), .text = session, .sort = {}, .css = {}, .mono = true}, date_column(M("colActivated.HeaderText"), "activatedUtc"),
            {.title = M("colError.HeaderText"), .text = [](const Json &t) { return t["lastError"].str(); }, .sort = {}, .css = [](const Json &) { return "error"; }}}, M("gridTransmissions.EmptyText")));
        clients_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(M("colClientMac.HeaderText"), "macAddress", true), text_column("IP", "ipAddress"), text_column(M("colComputer.HeaderText"), "computerName", false, true),
            {.title = M("colPercent.HeaderText"), .text = [](const Json &c) { return c["percentComplete"].str() + "%"; }, .sort = [](const Json &c) { return c["percentComplete"]; }, .css = {}},
            number_column(M("colStream.HeaderText"), "stream"), date_column(M("colJoined.HeaderText"), "joinedUtc"), date_column(M("colLeft.HeaderText"), "leftUtc"),
            {.title = M("colReason.HeaderText"), .text = [](const Json &c) { return c["disconnectReason"].str(); }, .sort = {}, .css = [](const Json &) { return "error"; }}}, M("gridClients.EmptyText")));
        add_action({.id = "new", .text = M("btnNew.Text"), .icon = "list-add-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return new_transmission(); }, .primary = true});
        add_action({.id = "start", .text = M("btnStart.Text"), .icon = "media-playback-start-symbolic", .need = Need::Any, .admin = true, .accel = "", .run = [this] { return start(); }});
        add_action({.id = "stop", .text = M("btnStop.Text"), .icon = "media-playback-stop-symbolic", .need = Need::Any, .admin = true, .accel = "", .run = [this] { return stop(); }});
        add_action({.id = "delete", .text = M("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        add_action({.id = "disconnect", .text = M("btnDisconnect.Text"), .icon = "network-offline-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return disconnect(); }});
        heading_ = label(M("lblClients.Text"), "heading", false);
        gtk_widget_set_hexpand(heading_, TRUE);
        detail_ = label("", "caption dim-label");
        selectable(detail_);
        GtkWidget *top = hbox(6, {heading_});
        if (GtkWidget *b = action_button("disconnect"); admin()) gtk_box_append(GTK_BOX(top), b);
        else g_object_unref(g_object_ref_sink(b));
        GtkWidget *info = vbox(6, {top, detail_});
        margins(info, 12);
        gtk_widget_set_vexpand(clients_->widget, TRUE);
        GtkWidget *split = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
        gtk_widget_set_size_request(grid_->widget, -1, 140);
        gtk_widget_set_size_request(clients_->widget, -1, 120);
        gtk_paned_set_start_child(GTK_PANED(split), grid_->widget);
        gtk_paned_set_end_child(GTK_PANED(split), vbox(0, {info, clients_->widget}));
        gtk_paned_set_shrink_start_child(GTK_PANED(split), FALSE);
        gtk_paned_set_shrink_end_child(GTK_PANED(split), FALSE);
        gtk_paned_set_position(GTK_PANED(split), 280);
        clients_->selection_changed = [this] { enable("disconnect", !connected().empty()); };
        finish(split, grid_, "Transmission");
    }
    std::vector<std::string> topics() const override { return {"multicast"}; }
    int poll_seconds() const override { return 5; }
    bool always_poll() const override { return true; } // the server does not report changes of its sender

private:
    Grid *grid_, *clients_;
    GtkWidget *heading_, *detail_;
    std::string shown_;
    static bool failed_sender(const Json &t) { return !t["lastError"].str().empty(); }
    static std::string criteria(const Json &t) {
        std::vector<std::string> parts;
        if (!t["startClientThreshold"].null()) parts.push_back(M("Clients.Label", {t["startClientThreshold"].i64()}));
        if (!t["startTimeUtc"].null()) parts.push_back(format_date(t["startTimeUtc"].str()));
        return parts.size() == 2 ? M("Or.Label", {parts[0], parts[1]}) : join(parts);
    }
    static std::string session(const Json &t) {
        auto &s = t["session"]["streams"].arr();
        if (s.empty()) return t["state"].str() == "Active" && !failed_sender(t) ? M("Preparing.Message") : "";
        return s[0]["address"].str() + ":" + s[0]["port"].str() + (s.size() > 1 ? " +" + std::to_string(s.size() - 1) : "");
    }
    static std::string session_detail(const Json &t) {
        if (failed_sender(t)) return M("SenderErrorStartRetries.Message", {t["lastError"].str()});
        const Json &s = t["session"];
        if (s.null()) return M(t["state"].str() == "Active" ? "ExportingImageMulticastSessionStarts.Message" : "NoSessionTransmissionNotSending.Message");
        std::vector<std::string> streams;
        for (auto &x : s["streams"].arr())
            streams.push_back(M("At.Label", {x["index"].i64(), x["address"].str(), x["port"].str(), x["rateKBps"].i64() <= 0 ? M("Unlimited.Label") : M("KBps.Label", {x["rateKBps"].i64()})}));
        return M("SessionBlocksBytesSHA256.Message", {s["sessionId"].str(), format_bytes(s["fileLength"].i64()), s["totalBlocks"].i64(), s["blockSize"].i64(), s["sha256"].str(), join(streams, "; "), M(s["fallbackToUnicast"].b() ? "On.Label" : "Off.Label")});
    }
    // The list does not always carry the clients: they are read with the selected transmission.
    Task<> load() override {
        Json::Array list = (co_await api()->get("api/multicast")).arr();
        std::string id = grid_->single()["id"].str();
        for (auto &t : list)
            if (!id.empty() && t["id"].str() == id) t = co_await api()->get("api/multicast/" + id);
        shown_ = id;
        grid_->set_items(list);
    }
    std::vector<Json> startable() const {
        auto t = grid_->selected();
        std::erase_if(t, [](const Json &i) { return i["state"].str() == "Active" && !failed_sender(i); });
        return t;
    }
    std::vector<Json> stoppable() const {
        auto t = grid_->selected();
        std::erase_if(t, [](const Json &i) { return i["state"].str() != "Active"; });
        return t;
    }
    std::vector<Json> connected() const {
        auto c = clients_->selected();
        std::erase_if(c, [](const Json &i) { return !i["leftUtc"].null(); });
        return c;
    }
    void selection_changed() override {
        auto to_start = startable();
        bool retry = !to_start.empty() && std::ranges::all_of(to_start, [](const Json &t) { return t["state"].str() == "Active"; });
        relabel("start", M(retry ? "Retry.Label" : "btnStart.Text"), retry ? "view-refresh-symbolic" : "media-playback-start-symbolic");
        enable("start", !to_start.empty());
        enable("stop", !stoppable().empty());
        Json t = grid_->single();
        size_t n = grid_->selected().size();
        gtk_label_set_text(GTK_LABEL(heading_), (t.null() ? n > 1 ? M("SelectSingleTransmissionSeeClients.Message") : M("lblClients.Text") : M("Clients2.Label", {t["name"].str()})).c_str());
        gtk_label_set_text(GTK_LABEL(detail_), t.null() ? "" : session_detail(t).c_str());
        gtk_widget_set_visible(detail_, !t.null());
        clients_->set_items(t["clients"].arr());
        enable("disconnect", !connected().empty());
        if (!t.null() && t["id"].str() != shown_) {
            shown_ = t["id"].str();
            reload();
        }
    }
    static std::string name_of(const Json &t) { return t["name"].str(); }
    Task<> start() {
        auto list = startable();
        co_await batch(list, name_of, [this](const Json &t) -> Task<> {
            Json r = co_await api()->post("api/multicast/" + t["id"].str() + "/start");
            if (failed_sender(r)) throw std::runtime_error(r["lastError"].str());
        }, count_text(list.size(), "Transmission.Started"));
    }
    Task<> stop() {
        auto list = stoppable();
        co_await batch(list, name_of, [this](const Json &t) -> Task<> { co_await api()->post("api/multicast/" + t["id"].str() + "/stop"); }, count_text(list.size(), "Transmission.Stopped"));
    }
    Task<> remove() {
        auto list = grid_->selected();
        std::string text = ask_about("Transmission.Delete", names_in(list, "name"));
        if (!co_await ask(root, M(list.size() == 1 ? "DeleteTransmission.Label" : "DeleteTransmissions.Label"), text, M("btnDelete.Text"), true)) co_return;
        co_await batch(list, name_of, [this](const Json &t) { return api()->del("api/multicast/" + t["id"].str()); }, count_text(list.size(), "Transmission.Deleted"));
    }
    Task<> disconnect() {
        auto list = connected();
        std::string base = "api/multicast/" + grid_->single()["id"].str() + "/clients/";
        if (list.empty()) co_return;
        co_await batch(list, [](const Json &c) { return c["computerName"].str().empty() ? c["macAddress"].str() : c["computerName"].str(); }, [this, base](const Json &c) { return api()->del(base + c["id"].str()); },
                       count_text(list.size(), "Client.Disconnected"));
    }
};

// ---- Settings ----

class SettingsPage : public Page {
    struct Field { std::string member; std::function<Json()> get; std::function<void(const Json &)> set; std::function<void()> check; };
    std::vector<Field> fields_;
    Json current_;
    bool filling_ = false, dirty_ = false;
    Combo architecture_;
    GtkWidget *banner_, *unattend_, *unattend_remove_ = nullptr, *console_, *console_state_, *console_link_;

    void edited() {
        if (filling_ || current_.null()) return;
        dirty_ = !(merged() == current_);
        enable("save", dirty_);
        enable("discard", dirty_);
    }
    Json merged() const {
        Json m = current_;
        for (auto &f : fields_) {
            Json v = f.get();
            // A field that the server did not send stays away while it is empty.
            if (v.null() && current_[f.member].null()) continue;
            if (current_[f.member].null() && v == Json(false)) continue;
            m.set(f.member, v);
        }
        return m;
    }
    GtkWidget *text(const char *member, const char *key) {
        auto e = entry(L("SettingsPage", key));
        gtk_widget_set_sensitive(e.row, admin());
        on(e.row, "changed", [this] { edited(); });
        fields_.push_back({member, [e] { return or_null(e.trimmed()); }, [e](const Json &v) { e.set(v.str()); }, {}});
        return e.row;
    }
    GtkWidget *number(const char *member, const char *key) {
        std::string title = L("SettingsPage", key);
        auto e = entry(title);
        gtk_widget_set_sensitive(e.row, admin());
        gtk_text_set_input_purpose(GTK_TEXT(gtk_editable_get_delegate(GTK_EDITABLE(e.row))), GTK_INPUT_PURPOSE_DIGITS);
        on(e.row, "changed", [this] { edited(); });
        auto get = [e]() -> Json {
            int64_t n = 0;
            return whole_number(e.trimmed(), n) ? Json(n) : or_null(e.trimmed());
        };
        auto check = [e, title] {
            int64_t n = 0;
            if (e.trimmed().empty() || whole_number(e.trimmed(), n)) return;
            e.error(true);
            gtk_widget_grab_focus(e.row);
            throw std::runtime_error(T("FieldsPanel", "EnterWholeNumber.Message", {title}));
        };
        fields_.push_back({member, get, [e](const Json &v) { e.set(v.str()); }, check});
        return e.row;
    }
    GtkWidget *toggle(const char *member, const char *key) {
        auto s = switch_row(L("SettingsPage", key));
        gtk_widget_set_sensitive(s.row, admin());
        on(s.row, "notify::active", [this] { edited(); });
        fields_.push_back({member, [s] { return Json(s.active()); }, [s](const Json &v) { s.set(v.b()); }, {}});
        return s.row;
    }
    GtkWidget *choice(const char *member, const char *key, const char *kind, const std::vector<std::string> &values) {
        auto c = combo(L("SettingsPage", key), value_choices(kind, values));
        gtk_widget_set_sensitive(c.row, admin());
        c.changed([this] { edited(); });
        fields_.push_back({member, [c] { return or_null(c.value()); }, [c](const Json &v) { if (!v.null()) c.set(v.str()); }, {}});
        return c.row;
    }

public:
    explicit SettingsPage(ContextPtr c) : Page(std::move(c), T("MainForm", "ServerSettingsToolStripMenuItem.Text")) {
        add_action({.id = "save", .text = S("btnSave.Text"), .icon = "document-save-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>s", .run = [this] { return save(); }, .primary = true});
        add_action({.id = "discard", .text = S("btnReload.Text"), .icon = "edit-undo-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { dirty_ = false; return load(); }});
        GtkWidget *response = group(S("tpClientResponse.Text"), "", {
            choice("responsePolicy", "ResponsePolicy.Label", "ResponsePolicy", {"RespondToNone", "KnownOnly", "All"}), toggle("requireApprovalForUnknown", "RequireApprovalUnknownClients.Label"),
            number("pendingPollIntervalSeconds", "PendingPollIntervalS.Label"), number("pendingMaxRetries", "PendingMaxRetries.Label"), number("pendingRecordRetentionDays", "KeepDecidedRecordsDays.Label"),
            text("pendingMessage", "PendingMessage.Label")});
        GtkWidget *naming = group(S("tpNaming.Text"), "", {
            text("namingPolicy", "NamingPolicyFirstLastUsername.Message"), choice("accountLocation", "ComputerAccountLocation.Label", "AccountLocation", {"ServerDomain", "UserDomain", "UserOrganizationalUnit", "Specific"}),
            text("domain", "Domain.Label"), text("organizationalUnit", "OUSpecific.Label"), toggle("joinDomain", "JoinClientsDomain.Label"), choice("defaultJoinRights", "DefaultJoinRights.Label", "JoinRights", {"JoinOnly", "Full"}),
            text("defaultJoinUser", "DefaultJoinUser.Label"), text("defaultBootProgram", "DefaultBootProgram.Label")});
        GtkWidget *logging = group(S("tpLogging.Text"), "", {
            toggle("clientLoggingEnabled", "ClientLoggingEnabled.Label"), choice("clientLoggingLevel", "Level.Label", "LogLevel", {"None", "Errors", "Warnings", "Info"}), number("clientLogRetentionDays", "RetentionDays.Label")});
        GtkWidget *cast = group(S("tpMulticast.Text"), "", {
            text("multicastAddressStart", "FirstAddress.Label"), text("multicastAddressEnd", "LastAddress.Label"), number("multicastPortStart", "FirstUDPPort.Label"), number("multicastPortEnd", "LastUDPPort.Label"),
            choice("multicastTransferMode", "TransferMode.Label", "TransferMode", {"SingleSession", "TwoStreams", "ThreeStreams"}), number("multicastSlowClientThresholdKbps", "SlowClientThresholdKBps0.Message"),
            number("multicastMaxRateKbps", "FastestStreamRateKBps0.Message"), number("multicastTimeToLive", "TimeLive1LocalSubnet.Message"), toggle("multicastFallbackToUnicast", "FallBackUnicast.Label")});
        console_state_ = adw_action_row_new();
        std::string address = "http://" + ctx->host() + ":8351";
        console_link_ = text_button(address, [this, address] { open_uri(root, address); }, "flat");
        gtk_widget_set_valign(console_link_, GTK_ALIGN_CENTER);
        adw_action_row_add_suffix(ADW_ACTION_ROW(console_state_), console_link_);
        console_ = group(S("tpWebConsole.Text"), S("lblWebConsoleInfo.Text") + "\n\n" + S("lblWebConsoleNote.Text"), {toggle("webConsoleEnabled", "WebConsoleEnabled.Label"), console_state_});
        gtk_widget_set_visible(console_, FALSE);

        architecture_ = combo(L("SettingsPage", "lblArchitecture.Text"), {{"amd64", "amd64"}, {"x86", "x86"}, {"arm64", "arm64"}}, "amd64");
        architecture_.changed([this] { run([this] { return show_unattend(); }); });
        unattend_ = adw_action_row_new();
        adw_action_row_set_title_lines(ADW_ACTION_ROW(unattend_), 0);
        if (admin()) {
            GtkWidget *choose = text_button(S("btnEditUnattend.Text"), [this] { run([this] { return choose_unattend(); }); });
            unattend_remove_ = text_button(S("btnRemoveUnattend.Text"), [this] { run([this] { return remove_unattend(); }); }, "destructive-action");
            for (auto *b : {choose, unattend_remove_}) {
                gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
                adw_action_row_add_suffix(ADW_ACTION_ROW(unattend_), b);
            }
            accept_files(root, {"xml"}, [this](std::string f) { run([this, f] { return drop_unattend(f); }); });
        }
        GtkWidget *unattended = group(S("tpUnattend.Text"), S("lblUnattendHint.Text"), {architecture_.row, unattend_});
        finish(pref_page({response, naming, logging, cast, console_, unattended}));
        edited();
        enable("save", false);
        enable("discard", false);
    }
    std::vector<std::string> topics() const override { return {"settings"}; }
    bool can_refresh() const override { return !dirty_ && Page::can_refresh(); }
    bool unsaved() const override { return dirty_; }

private:
    void show(const Json &s) {
        filling_ = true;
        current_ = s;
        for (auto &f : fields_) f.set(s[f.member]);
        filling_ = false;
        dirty_ = false;
        enable("save", false);
        enable("discard", false);
        gtk_widget_set_visible(console_, !s["webConsoleEnabled"].null());
    }
    Task<> load() override {
        // Shown again with edits in it: those stay.
        if (!dirty_) show(co_await api()->get("api/server/settings"));
        check_console(false);
        co_await show_unattend();
    }
    Task<> save() {
        for (auto &f : fields_) if (f.check) f.check();
        Json before = current_["webConsoleEnabled"], wanted = merged();
        show(co_await api()->put("api/server/settings", wanted));
        notify(S("SettingsSaved.Message"));
        check_console(!(current_["webConsoleEnabled"] == before));
    }
    // Whether something answers at the address of the web console. It takes a moment to start.
    void check_console(bool starting) {
        if (current_["webConsoleEnabled"].null()) return;
        launch([this, starting]() -> Task<> {
            bool on = current_["webConsoleEnabled"].b();
            gtk_widget_set_visible(console_link_, on);
            auto state = [this](const char *key) { adw_preferences_row_set_title(ADW_PREFERENCES_ROW(console_state_), S(key).c_str()); };
            if (!on) { state("WebConsoleOff.Label"); co_return; }
            state("WebConsoleChecking.Label");
            bool answers = false;
            for (int tries = starting ? 10 : 1; tries > 0 && !answers && !closed; tries--) {
                auto client = Ref<GSocketClient>::take(g_socket_client_new());
                g_socket_client_set_timeout(client.get(), 3);
                auto r = co_await gio([&](GAsyncReadyCallback cb, gpointer data) { g_socket_client_connect_to_host_async(client.get(), ctx->host().c_str(), 8351, nullptr, cb, data); });
                GError *e = nullptr;
                if (GSocketConnection *s = g_socket_client_connect_to_host_finish(client.get(), r.get(), &e)) {
                    answers = true;
                    g_object_unref(s);
                }
                g_clear_error(&e);
                if (!answers && tries > 1) co_await sleep_ms(1000);
            }
            if (current_["webConsoleEnabled"].b()) state(answers ? "WebConsoleOn.Label" : "WebConsoleNoAnswer.Message");
        });
    }
    static std::string unattend_path(const std::string &arch) { return "api/server/client-unattend/" + arch; }
    Task<> show_unattend() {
        std::string arch = architecture_.value();
        bool there = (co_await api()->optional_text(unattend_path(arch))).has_value();
        if (arch != architecture_.value()) co_return; // another one was chosen meanwhile
        if (unattend_remove_) gtk_widget_set_sensitive(unattend_remove_, there);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(unattend_), S(there ? "ServerHasClientUnattend.Message" : "NoClientUnattendArchitecture.Message").c_str());
    }
    Task<> set_unattend(std::string file) {
        std::string arch = architecture_.value(), xml = read_file(file), name = basename_of(file);
        if (std::string p = xml_problem(xml); !p.empty()) throw std::runtime_error(S("NotValidXMLFile.Message", {name, p}));
        co_await api()->set_optional_xml(unattend_path(arch), xml);
        co_await show_unattend();
        notify(S("ClientUnattendSet.Message", {arch, name}));
    }
    Task<> choose_unattend() {
        std::string file = co_await open_file(root, S("SelectClientUnattendFile.Message", {architecture_.value()}), filters(S("UnattendFilesXmlXmlAll.Message")));
        if (!file.empty()) co_await set_unattend(file);
    }
    Task<> drop_unattend(std::string file) {
        if (co_await ask(root, S("tpUnattend.Text"), S("UseAsClientUnattend.Message", {basename_of(file), architecture_.value()}), L("MessageBox", "Yes.Button"))) co_await set_unattend(file);
    }
    Task<> remove_unattend() {
        std::string arch = architecture_.value();
        if (!co_await ask(root, S("tpUnattend.Text"), S("RemoveClientUnattend.Question", {arch}), S("btnRemoveUnattend.Text"), true)) co_return;
        co_await api()->set_optional_xml(unattend_path(arch), "");
        co_await show_unattend();
        notify(S("ClientUnattendRemoved.Message", {arch}));
    }
};
} // namespace

PagePtr make_page(const std::string &key, ContextPtr c) {
    if (key.starts_with(ImageGroupKey)) return PagePtr(images_page(c, key.substr(ImageGroupKey.size())));
    if (key.starts_with(DriverGroupKey)) return PagePtr(driver_group_page(c, key.substr(DriverGroupKey.size())));
    if (key == "Settings") return PagePtr(new SettingsPage(c));
    if (key == "Jobs") return PagePtr(new JobsPage(c));
    if (key == "Multicast") return PagePtr(new MulticastPage(c));
    if (key == "ImageGroups") return PagePtr(image_groups_page(c));
    if (key == "DriverPackages") return PagePtr(drivers_page(c));
    if (key == "DriverGroups") return PagePtr(driver_groups_page(c));
    if (key == "Computers") return PagePtr(computers_page(c));
    if (key == "Pending") return PagePtr(pending_page(c));
    if (key == "ClientLogs") return PagePtr(client_logs_page(c));
    return PagePtr(new OverviewPage(c));
}

} // namespace sds
