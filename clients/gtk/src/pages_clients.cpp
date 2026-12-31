// SPDX-License-Identifier: GPL-3.0-or-later
// Known computers, devices that wait for approval, and the logs of the clients.
#include "dialogs.hpp"
#include "page.hpp"

namespace sds {
namespace {

std::string C(const char *key, std::vector<Arg> args = {}) { return T("ComputersPage", key, args); }
std::string P(const char *key, std::vector<Arg> args = {}) { return T("PendingDevicesPage", key, args); }
std::string L_(const char *key, std::vector<Arg> args = {}) { return T("ClientLogsPage", key, args); }

class ComputersPage : public Page {
public:
    explicit ComputersPage(ContextPtr c) : Page(std::move(c), T("MainForm", "KnownComputersToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(C("colName.HeaderText"), "name"), text_column(C("colDescription.HeaderText"), "description", false, true), text_column(C("colMac.HeaderText"), "macAddress", true),
            text_column(C("colArch.HeaderText"), "architecture"),
            {.title = C("colDomain.HeaderText"), .text = [](const Json &i) {
                 std::string domain = i["domain"].str(), ou = i["organizationalUnit"].str();
                 return (!i["joinDomain"].b() ? C("NoJoin.Label") : domain.empty() ? C("Default.Label") : domain) + (ou.empty() ? "" : " / " + ou);
             }, .sort = {}, .css = {}},
            {.title = C("colOrigin.HeaderText"), .text = [](const Json &i) { return value_text("ComputerOrigin", i["origin"].str()); }, .sort = {}, .css = {}},
            {.title = C("colDirectory.HeaderText"), .text = [](const Json &i) {
                 std::string s = i["directorySync"].str();
                 return C(s == "InSync" ? "Sync.Label" : s == "Failed" ? "Failed.Label" : "N.Label");
             }, .sort = {}, .css = [](const Json &i) -> const char * { std::string s = i["directorySync"].str(); return s == "InSync" ? "success" : s == "Failed" ? "error" : nullptr; }},
            date_column(C("colLastSeen.HeaderText"), "lastSeenUtc"), text_column("SMBIOS GUID", "smbiosGuid", true)}, C("gridComputers.EmptyText")));
        add_action({.id = "add", .text = C("btnAdd.Text"), .icon = "list-add-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return add_computer(); }, .primary = true});
        add_action({.id = "details", .text = C("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::One, .admin = false, .accel = "<Alt>Return", .run = [this] { return details(false); }});
        add_action({.id = "unattend", .text = C("btnUnattend.Text"), .icon = "text-x-generic-symbolic", .need = Need::One, .admin = false, .accel = "<Control>u", .run = [this] { return details(true); }});
        add_action({.id = "sync", .text = C("btnSync.Text"), .icon = "view-refresh-symbolic", .need = Need::Any, .admin = true, .accel = "", .run = [this] { return sync(); }});
        add_action({.id = "delete", .text = C("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        add_search(C("NameMAC.Label"), [this](const std::string &t) { search_ = t; reload(); });
        grid_->activated = [this] { run([this] { return details(false); }); };
        finish(grid_->widget, grid_, "Computer");
    }
    std::vector<std::string> topics() const override { return {"computers"}; }

private:
    Grid *grid_;
    std::string search_;
    Task<> load() override {
        std::string path = "api/computers" + query("search", search_);
        grid_->set_items((co_await api()->get(path)).arr());
    }
    Task<> details(bool unattend) {
        Json computer = grid_->single();
        if (computer.null()) co_return;
        if (!co_await computer_properties(root, api(), computer, admin(), unattend)) co_return;
        notify(C("ComputerSaved.Message"));
        co_await load();
    }
    Task<> sync() {
        auto computers = grid_->selected();
        co_await batch(computers, [](const Json &i) { return i["name"].str(); }, [this](const Json &i) -> Task<> {
            Json r = co_await api()->post("api/computers/" + i["id"].str() + "/sync");
            if (r["directorySync"].str() == "Failed") throw std::runtime_error(C("ActiveDirectorySynchronizationFailed.Label", {r["directoryError"].str()}));
        }, count_text(computers.size(), "Computer.Synchronized"));
    }
    Task<> remove() {
        auto computers = grid_->selected();
        auto r = co_await delete_computers(root, api(), computers);
        if (!r.changed && !r.done) co_return;
        co_await load();
        notify(r.done ? count_text(computers.size(), "Computer.Deleted") : C("OnlySomeComputersWereDeleted.Message"));
    }
};

bool pending(const Json &d) { return d["status"].str() == "Pending"; }

class PendingPage : public Page {
public:
    explicit PendingPage(ContextPtr c) : Page(std::move(c), T("MainForm", "PendingDevicesToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("requestId", std::vector<Column>{
            number_column(P("colRequest.HeaderText"), "requestId"), text_column(P("colMac.HeaderText"), "macAddress", true),
            {.title = P("colStatus.HeaderText"), .text = [](const Json &d) { return value_text("PendingStatus", d["status"].str()); }, .sort = {},
             .css = [](const Json &d) { std::string s = d["status"].str(); return s == "Approved" ? "success" : s == "Rejected" ? "error" : "warning"; }},
            text_column(P("colReportedName.HeaderText"), "reportedName"), text_column("IP", "ipAddress"), text_column(P("colArch.HeaderText"), "architecture"),
            date_column(P("colFirstSeen.HeaderText"), "firstSeenUtc"), date_column(P("colLastSeen.HeaderText"), "lastSeenUtc"),
            {.title = P("colDecided.HeaderText"), .text = [](const Json &d) -> std::string {
                 if (d["decidedUtc"].null()) return "";
                 std::string m = d["message"].str();
                 return P("By.Label", {format_date(d["decidedUtc"].str()), d["decidedBy"].str(), m.empty() ? "" : " - " + m});
             }, .sort = [](const Json &d) { return Json(unix_time(d["decidedUtc"].str())); }, .css = {}},
            text_column("SMBIOS GUID", "smbiosGuid", true)}, P("gridDevices.EmptyText")));
        add_action({.id = "approve", .text = P("btnApprove.Text"), .icon = "object-select-symbolic", .need = Need::Any, .admin = true, .accel = "<Control>Return", .run = [this] { return approve(); }});
        add_action({.id = "reject", .text = P("btnReject.Text"), .icon = "process-stop-symbolic", .need = Need::Any, .admin = true, .accel = "", .run = [this] { return reject(); }});
        add_action({.id = "delete", .text = P("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        add_action({.id = "all", .text = P("btnApproveAll.Text"), .icon = "object-select-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return approve_all(); }});
        add_action({.id = "clear", .text = P("btnDeleteRecords.Text"), .icon = "user-trash-symbolic", .need = Need::Nothing, .admin = true, .accel = "", .run = [this] { return clear(); }});
        status_ = dropdown({{"", P("All.Label")}, {"Pending", value_text("PendingStatus", "Pending")}, {"Approved", value_text("PendingStatus", "Approved")}, {"Rejected", value_text("PendingStatus", "Rejected")}}, "Pending");
        status_.changed([this] { reload(); });
        GtkWidget *bar = hbox(6, {label(L("PendingDevicesPage", "lblStatus.Text"), "dim-label", false), status_.row});
        margins(bar, 6);
        gtk_widget_set_margin_start(bar, 12);
        add_bar(bar);
        grid_->activated = [this] { show_device(root, grid_->single()); };
        finish(grid_->widget, grid_, "Device");
    }
    std::vector<std::string> topics() const override { return {"pendingDevices"}; }
    int poll_seconds() const override { return 5; }

private:
    Grid *grid_;
    Combo status_;
    Task<> load() override {
        std::string path = "api/pending-devices" + query("status", status_.value());
        auto devices = (co_await api()->get(path)).arr();
        any_pending_ = std::ranges::any_of(devices, pending);
        grid_->set_items(devices);
    }
    bool any_pending_ = false;
    std::vector<Json> open() const {
        auto d = grid_->selected();
        std::erase_if(d, [](const Json &i) { return !pending(i); });
        return d;
    }
    void selection_changed() override {
        enable("approve", !open().empty());
        enable("reject", !open().empty());
        enable("all", any_pending_ || !(status_.value().empty() || status_.value() == "Pending"));
        enable("clear", grid_->count() > 0);
    }
    Task<> decided(Outcome r, std::string done, std::string some) {
        if (!r.done && !r.changed) co_return;
        co_await load();
        notify(r.done ? done : some);
    }
    Task<> approve() {
        auto devices = open();
        auto r = co_await approve_devices(root, api(), devices);
        co_await decided(r, r.message, P("OnlySomeRequestsWereApproved.Message"));
    }
    Task<> approve_all() {
        auto r = co_await approve_devices(root, api(), std::nullopt);
        co_await decided(r, r.message, P("OnlySomeRequestsWereApproved.Message"));
    }
    Task<> reject() {
        auto devices = open();
        auto r = co_await reject_devices(root, api(), devices);
        co_await decided(r, count_text(devices.size(), "Request.Rejected"), P("OnlySomeRequestsWereRejected.Message"));
    }
    Task<> remove() {
        auto devices = grid_->selected();
        std::vector<std::string> names;
        for (auto &d : devices) names.push_back(d["macAddress"].str().empty() ? P("Request2.Label", {d["requestId"].str()}) : P("Request.Label", {d["requestId"].str(), d["macAddress"].str()}));
        bool one = devices.size() == 1;
        std::string text = one ? T("Items", "Record.Delete.One", {devices[0]["requestId"].str()}) : ask_about("Record.Delete", names);
        if (!co_await ask(root, P(one ? "DeleteRecord.Label" : "DeleteDeviceRecords.Label"), text, P("btnDelete.Text"), true)) co_return;
        co_await batch(devices, [](const Json &d) { return d["requestId"].str(); }, [this](const Json &d) { return api()->del("api/pending-devices/" + d["requestId"].str()); }, count_text(devices.size(), "Record.Deleted"));
    }
    Task<> clear() {
        std::string status = status_.value();
        std::string question = P(status == "Pending" ? "DeleteEveryPendingRecord.Message" : status == "Approved" ? "DeleteEveryApprovedRecord.Message" : status == "Rejected" ? "DeleteEveryRejectedRecord.Message" : "DeleteEveryRecord.Message");
        if (!co_await ask(root, P("DeleteDeviceRecords.Label"), question, P("btnDelete.Text"), true)) co_return;
        std::string path = "api/pending-devices" + query("status", status);
        Json r = co_await api()->send("DELETE", path);
        notify(r["deleted"].null() ? P("RecordsDeleted.Message") : P("DeletedRecordS.Message", {r["deleted"].i64()}));
        co_await load();
    }
};

// A day for a filter, or none.
struct Day {
    GtkWidget *button = gtk_menu_button_new(), *calendar = gtk_calendar_new();
    std::shared_ptr<bool> set = std::make_shared<bool>(false);
    std::string name;
    explicit Day(const std::string &title) : name(title) {
        GtkWidget *none = text_button(L_("Any.Label"), [this] { *set = false; show(); gtk_popover_popdown(gtk_menu_button_get_popover(GTK_MENU_BUTTON(button))); });
        GtkWidget *pop = gtk_popover_new();
        gtk_popover_set_child(GTK_POPOVER(pop), vbox(6, {calendar, none}));
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), pop);
        on(calendar, "day-selected", [this] { *set = true; show(); });
        show();
    }
    Day(const Day &) = delete;
    void show() {
        std::string t = L_("Any.Label");
        if (*set) {
            GDateTime *d = gtk_calendar_get_date(GTK_CALENDAR(calendar));
            char *s = g_date_time_format(d, "%x");
            t = s;
            g_free(s);
            g_date_time_unref(d);
        }
        gtk_menu_button_set_label(GTK_MENU_BUTTON(button), (name + ": " + t).c_str());
    }
    std::string utc(int after) const { // its midnight, some days later
        if (!*set) return "";
        GDateTime *d = gtk_calendar_get_date(GTK_CALENDAR(calendar));
        int y, m, n;
        g_date_time_get_ymd(d, &y, &m, &n);
        GDateTime *start = g_date_time_new_local(y, m, n, 0, 0, 0), *moved = g_date_time_add_days(start, after), *u = g_date_time_to_utc(moved);
        char *s = g_date_time_format(u, "%Y-%m-%dT%H:%M:%SZ");
        std::string r = s;
        g_free(s);
        for (auto *x : {d, start, moved, u}) g_date_time_unref(x);
        return r;
    }
};

class ClientLogsPage : public Page {
public:
    explicit ClientLogsPage(ContextPtr c) : Page(std::move(c), T("MainForm", "ClientLogsToolStripMenuItem.Text")), from_(L_("From.Label")), to_(L_("To.Label")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            date_column(L_("colTime.HeaderText"), "timestampUtc"),
            {.title = L_("colLevel.HeaderText"), .text = [](const Json &e) { return level(e["level"].str()); }, .sort = {},
             .css = [](const Json &e) -> const char * { std::string s = e["level"].str(); return s.starts_with("Error") ? "error" : s.starts_with("Warning") ? "warning" : nullptr; }},
            text_column(L_("colComputer.HeaderText"), "computerName"), text_column(L_("colMessage.HeaderText"), "message", false, true), text_column(L_("colPhase.HeaderText"), "phase"),
            text_column(L_("colImage.HeaderText"), "imageName"), text_column(L_("colMac.HeaderText"), "macAddress", true), text_column("IP", "ipAddress")}, L_("gridLogs.EmptyText")));
        add_action({.id = "query", .text = L_("btnQuery.Text"), .icon = "edit-find-symbolic", .need = Need::Nothing, .admin = false, .accel = "", .run = [this] { return load(); }, .primary = true});
        add_action({.id = "details", .text = L_("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::Any, .admin = false, .accel = "<Alt>Return", .run = [this] { show(); return nothing(); }});
        GtkWidget *bar = adw_wrap_box_new();
        adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(bar), 6);
        adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(bar), 6);
        level_ = dropdown(value_choices("LogLevel", {"Errors", "Warnings", "Info"}, L_("colLevel.HeaderText") + ": " + L_("Any.Label")));
        level_.changed([this] { reload(); });
        auto text = [this](const std::string &hint) {
            GtkWidget *e = gtk_entry_new();
            gtk_entry_set_placeholder_text(GTK_ENTRY(e), hint.c_str());
            gtk_editable_set_width_chars(GTK_EDITABLE(e), 16);
            on(e, "activate", [this] { reload(); });
            return e;
        };
        mac_ = text(L_("MACAddress.Label"));
        computer_ = text(L_("colComputer.HeaderText"));
        take_ = gtk_spin_button_new_with_range(1, 10000, 100);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(take_), 200);
        for (auto *w : {from_.button, to_.button, level_.row, computer_, mac_, hbox(6, {label(L_("MaxEntries.Label"), "dim-label", false), take_})}) adw_wrap_box_append(ADW_WRAP_BOX(bar), w);
        margins(bar, 6);
        add_bar(bar);
        grid_->activated = [this] { show(); };
        finish(grid_->widget, grid_, "Entry");
    }
    std::vector<std::string> topics() const override { return {"clientLogs"}; }

private:
    Grid *grid_;
    Day from_, to_;
    Combo level_;
    GtkWidget *mac_, *computer_, *take_;
    std::string path_;
    static Task<> nothing() { co_return; }
    static std::string level(const std::string &s) { return s == "Error" ? value_text("LogLevel", "Errors") : s == "Warning" ? value_text("LogLevel", "Warnings") : value_text("LogLevel", s); }
    Task<> load() override {
        auto text = [](GtkWidget *e) { return trim(gtk_editable_get_text(GTK_EDITABLE(e))); };
        path_ = "api/client-logs" + query("from", from_.utc(0), "to", to_.utc(1), "mac", text(mac_), "computer", text(computer_), "level", level_.value(), "take", std::to_string(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(take_))));
        return load_live();
    }
    // By itself the page asks what it asked last, not what is being typed.
    Task<> load_live() override {
        if (!path_.empty()) grid_->set_items((co_await api()->get(path_)).arr());
    }
    void show() {
        auto e = grid_->selected();
        if (e.size() == 1) show_text(root, L_("LogEntry.Label", {e[0]["id"].i64()}), e[0].dump(true));
        else if (!e.empty()) show_text(root, L_("LogEntries.Label", {e.size()}), Json(Json::Array(e)).dump(true));
    }
};
} // namespace

Page *computers_page(ContextPtr c) { return new ComputersPage(std::move(c)); }
Page *pending_page(ContextPtr c) { return new PendingPage(std::move(c)); }
Page *client_logs_page(ContextPtr c) { return new ClientLogsPage(std::move(c)); }

} // namespace sds
