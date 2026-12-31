// SPDX-License-Identifier: GPL-3.0-or-later
// Driver packages, driver groups, and the packages of one group.
#include "dialogs.hpp"
#include "page.hpp"
#include <set>

namespace sds {
namespace {

std::string D(const char *key, std::vector<Arg> args = {}) { return T("DriversPage", key, args); }
std::string P(const char *key, std::vector<Arg> args = {}) { return T("DriverGroupsPage", key, args); }
std::string G(const char *key, std::vector<Arg> args = {}) { return T("DriverGroupPage", key, args); }

Column state_column() {
    return {.title = D("colState.HeaderText"), .text = [](const Json &p) {
        std::vector<std::string> s = {D(p["enabled"].b() ? "Enabled.Label" : "Disabled.Label"), D(p["signed"].b() ? "Signed.Label" : "Unsigned.Label")};
        if (p["bootCritical"].b()) s.push_back(D("BootCritical.Label"));
        return join(s);
    }, .sort = {}, .css = [](const Json &p) -> const char * { return p["enabled"].b() && p["signed"].b() ? nullptr : "warning"; }};
}
Column version_column() {
    return {.title = D("colVersion.HeaderText"), .text = [](const Json &p) {
        std::string date = p["driverDate"].str().substr(0, 10);
        return p["version"].str() + (date.empty() ? "" : " (" + date + ")");
    }, .sort = {}, .css = {}};
}
Column size_column() {
    return {.title = D("colSize.HeaderText"), .text = [](const Json &p) { return format_bytes(p["sizeBytes"].i64()); }, .sort = [](const Json &p) { return p["sizeBytes"]; }, .css = {}};
}

class DriversPage : public Page {
public:
    explicit DriversPage(ContextPtr c) : Page(std::move(c), T("MainForm", "DriverPackagesToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(D("colName.HeaderText"), "displayName", false, true), text_column("INF", "infName"), text_column(D("colClass.HeaderText"), "className"),
            text_column(D("colProvider.HeaderText"), "provider"), version_column(), text_column(D("colArch.HeaderText"), "architecture"),
            {.title = D("colHardwareIds.HeaderText"), .text = [](const Json &p) { return std::to_string(hardware_ids(p)); }, .sort = [](const Json &p) { return Json(hardware_ids(p)); }, .css = {}}, size_column(),
            {.title = D("colGroups.HeaderText"), .text = [](const Json &p) { return join(p["groups"].strings()); }, .sort = {}, .css = {}}, state_column(),
            text_column(D("colFolder.HeaderText"), "folderName", true)}, D("gridDrivers.EmptyText")));
        add_action({.id = "add", .text = D("btnImport.Text"), .icon = "list-add-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return add_drivers(); }, .primary = true});
        add_action({.id = "pack", .text = D("btnAddPack.Text"), .icon = "package-x-generic-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control><Shift>n", .run = [this] { return add_driver_pack(); }});
        add_action({.id = "details", .text = D("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::One, .admin = false, .accel = "<Alt>Return", .run = [this] { return details(); }});
        add_action({.id = "toggle", .text = D("btnToggle.Text"), .icon = "process-stop-symbolic", .need = Need::Any, .admin = true, .accel = "<Control>e", .run = [this] { return toggle(); }});
        add_action({.id = "group", .text = D("btnAddToGroup.Text"), .icon = "folder-symbolic", .need = Need::Any, .admin = true, .accel = "<Control>g", .run = [this] { return to_group(); }});
        add_action({.id = "delete", .text = D("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        add_search(D("NameProviderHardwareId.Label"), [this](const std::string &t) { search_ = t; reload(); });
        arch_ = dropdown({{"", D("lblArchitecture.Text") + ": " + D("Any.Label")}, {"x86", "x86"}, {"amd64", "amd64"}, {"arm64", "arm64"}});
        group_ = dropdown({{"", D("lblDriverGroup.Text") + ": " + D("Any.Label")}});
        state_ = dropdown({{"", D("lblEnabled.Text") + ": " + D("Any.Label")}, {"true", D("Enabled.Label")}, {"false", D("Disabled.Label")}});
        class_ = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(class_), (D("lblClass.Text") + " (" + D("NetSCSIAdapter.Message") + ")").c_str());
        gtk_editable_set_width_chars(GTK_EDITABLE(class_), 24);
        on(class_, "activate", [this] { reload(); });
        for (auto *f : {&arch_, &group_, &state_}) f->changed([this] { if (!filling_) reload(); });
        GtkWidget *bar = adw_wrap_box_new();
        adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(bar), 6);
        adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(bar), 6);
        for (auto *w : {arch_.row, group_.row, state_.row, class_}) adw_wrap_box_append(ADW_WRAP_BOX(bar), w);
        margins(bar, 6);
        add_bar(bar);
        grid_->activated = [this] { run([this] { return details(); }); };
        finish(grid_->widget, grid_, "Package");
        if (!admin()) return;
        accept_files(root, {"zip", "dtdrvpak"}, [this](std::string f) {
            run([this, f] { return lower(f).ends_with(".zip") ? add_drivers(f) : add_driver_pack(f); });
        });
        drag_packages(grid_, "");
    }
    std::vector<std::string> topics() const override { return {"drivers", "driverGroups"}; }

private:
    Grid *grid_;
    Combo arch_, group_, state_;
    GtkWidget *class_;
    std::string search_;
    bool filling_ = false;
    static int64_t hardware_ids(const Json &p) { return p["hardwareIdCount"].null() ? int64_t(p["hardwareIds"].arr().size()) : p["hardwareIdCount"].i64(); }
    Task<> load() override {
        auto groups = (co_await api()->get("api/driver-groups")).arr();
        std::vector<Choice> choices = {{"", D("lblDriverGroup.Text") + ": " + D("Any.Label")}};
        for (auto &g : groups) choices.push_back({g["name"].str(), g["name"].str()});
        std::string before = group_.value();
        filling_ = true;
        group_.fill(choices);
        if (std::ranges::any_of(choices, [&](auto &c) { return c.value == before; })) group_.set(before);
        filling_ = false;
        std::string path = "api/drivers" + query("architecture", arch_.value(), "class", trim(gtk_editable_get_text(GTK_EDITABLE(class_))), "group", group_.value(), "search", search_, "enabled", state_.value());
        grid_->set_items((co_await api()->get(path)).arr());
    }
    bool all_disabled() const { return std::ranges::none_of(grid_->selected(), [](const Json &i) { return i["enabled"].b(); }); }
    void selection_changed() override {
        bool enabling = !grid_->selected().empty() && all_disabled();
        relabel("toggle", D(enabling ? "Enable.Label" : "btnToggle.Text"), enabling ? "object-select-symbolic" : "process-stop-symbolic");
    }
    Task<> details() {
        if (grid_->single().null()) co_return;
        Json full = co_await api()->get("api/drivers/" + seg(grid_->single()["id"].str()));
        if (!co_await driver_properties(root, api(), full, admin())) co_return;
        notify(D("DriverPackageSaved.Message"));
        co_await load();
    }
    Task<> toggle() {
        auto packages = grid_->selected();
        bool enabling = all_disabled();
        co_await batch(packages, [](const Json &p) { return p["displayName"].str(); },
                       [this, enabling](const Json &p) -> Task<> { co_await api()->patch("api/drivers/" + seg(p["id"].str()), Json::object({{"enabled", enabling}})); },
                       count_text(packages.size(), enabling ? "Package.Enabled" : "Package.Disabled"));
    }
    Task<> to_group() {
        auto packages = grid_->selected();
        auto groups = (co_await api()->get("api/driver-groups")).arr();
        if (groups.empty()) throw std::runtime_error(D("CreateDriverGroupFirst.Message"));
        std::vector<std::string> open;
        for (auto &g : groups) {
            auto lacks = [&](const Json &p) { return std::ranges::count(p["groups"].strings(), g["name"].str()) == 0; };
            if (std::ranges::any_of(packages, lacks)) open.push_back(g["name"].str());
        }
        if (open.empty()) throw std::runtime_error(D(packages.size() == 1 ? "PackageAlreadyEveryDriverGroup.Message" : "PackagesAreAlreadyEveryDriver.Message"));
        if (!co_await add_to_driver_group(root, api(), packages, open)) co_return;
        notify(count_text(packages.size(), "Package.Added"));
        co_await load();
    }
    Task<> remove() {
        auto packages = grid_->selected();
        auto names = names_in(packages, "folderName");
        bool one = names.size() == 1;
        std::string text = ask_about("Package.Delete", names, D(one ? "FolderDeletedToo.Message" : "TheirFoldersAreDeletedToo.Message"));
        if (!co_await ask(root, D(one ? "DeleteDriverPackage.Label" : "DeleteDriverPackages.Label"), text, D("btnDelete.Text"), true)) co_return;
        co_await batch(packages, [](const Json &p) { return p["displayName"].str(); }, [this](const Json &p) { return api()->del("api/drivers/" + seg(p["id"].str())); }, count_text(packages.size(), "Package.Deleted"));
    }
};

class DriverGroupsPage : public Page {
public:
    explicit DriverGroupsPage(ContextPtr c) : Page(std::move(c), T("MainForm", "DriverGroupsToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(P("colName.HeaderText"), "name"), text_column(P("colDescription.HeaderText"), "description", false, true),
            {.title = P("colEnabled.HeaderText"), .text = [](const Json &g) { return P(g["enabled"].b() ? "colEnabled.HeaderText" : "Disabled.Label"); }, .sort = {}, .css = [](const Json &g) { return g["enabled"].b() ? "success" : "warning"; }},
            {.title = P("colApplicability.HeaderText"), .text = [](const Json &g) { return value_text("DriverApplicability", g["applicability"].str()); }, .sort = {}, .css = {}},
            {.title = P("colFilters.HeaderText"), .text = [](const Json &g) { return describe_filters(g["filters"]); }, .sort = {}, .css = {}, .expand = true},
            number_column(P("colPackages.HeaderText"), "packageCount"), date_column(P("colCreated.HeaderText"), "createdUtc")}, P("gridGroups.EmptyText")));
        add_action({.id = "new", .text = P("btnNewGroup.Text"), .icon = "folder-new-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return create(); }, .primary = true});
        add_action({.id = "show", .text = P("btnPackages.Text"), .icon = "folder-open-symbolic", .need = Need::One, .admin = false, .accel = "", .run = [this] { return show(); }});
        add_action({.id = "details", .text = P("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::One, .admin = false, .accel = "<Alt>Return", .run = [this] { return details(); }});
        add_action({.id = "delete", .text = P("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        grid_->activated = [this] { ctx->navigate(DriverGroupKey + grid_->single()["name"].str()); };
        finish(grid_->widget, grid_, "Group");
    }
    std::vector<std::string> topics() const override { return {"driverGroups", "drivers"}; }

private:
    Grid *grid_;
    Task<> load() override {
        auto groups = (co_await api()->get("api/driver-groups")).arr();
        grid_->set_items(groups);
        if (ctx->driver_groups_changed) ctx->driver_groups_changed(groups);
    }
    Task<> show() {
        ctx->navigate(DriverGroupKey + grid_->single()["name"].str());
        co_return;
    }
    Task<> create() {
        if (!co_await new_driver_group(root, api())) co_return;
        notify(P("DriverGroupSaved.Message"));
        co_await load();
    }
    Task<> details() {
        if ((co_await driver_group_properties(root, api(), grid_->single(), admin())).empty()) co_return;
        notify(P("DriverGroupSaved.Message"));
        co_await load();
    }
    // The packages stay unless the box is ticked. One that is in several of the groups counts once.
    Task<> remove() {
        auto groups = grid_->selected();
        auto names = names_in(groups, "name");
        bool one = names.size() == 1;
        std::vector<Json> packages;
        std::set<std::string> seen;
        for (auto &n : names)
            for (auto &p : (co_await api()->get("api/driver-groups/" + seg(n) + "/packages")).arr())
                if (seen.insert(p["id"].str()).second) packages.push_back(p);
        std::vector<std::string> others;
        size_t shared = 0;
        for (auto &p : packages) {
            bool elsewhere = false;
            for (auto &g : p["groups"].strings()) {
                if (std::ranges::any_of(names, [&](auto &n) { return same(n, g); })) continue;
                elsewhere = true;
                if (std::ranges::count(others, g) == 0) others.push_back(g);
            }
            shared += elsewhere;
        }
        GtkWidget *box = gtk_check_button_new_with_label(T("Gtk", one ? "AlsoPackages.One" : "AlsoPackages.Many", {packages.size()}).c_str());
        gtk_widget_set_sensitive(box, !packages.empty());
        GtkWidget *note = label(P(one ? "PackagesAreKept.Message" : "TheirPackagesAreKept.Message"), "dim-label");
        std::string kept = P(one ? "PackagesAreKept.Message" : "TheirPackagesAreKept.Message");
        std::string gone = shared ? T("Gtk", "SharedPackages", {join(others), shared}) : D(packages.size() == 1 ? "FolderDeletedToo.Message" : "TheirFoldersAreDeletedToo.Message");
        on(box, "toggled", [box, note, kept, gone] {
            bool also = gtk_check_button_get_active(GTK_CHECK_BUTTON(box));
            gtk_label_set_text(GTK_LABEL(note), (also ? gone : kept).c_str());
            (also ? gtk_widget_add_css_class : gtk_widget_remove_css_class)(note, "warning");
        });
        auto hold = Ref<GtkWidget>::sink(box);
        if (!co_await ask(root, P(one ? "DeleteDriverGroup.Label" : "DeleteDriverGroups.Label"), ask_about("Group.Delete", names), P("btnDelete.Text"), true, vbox(6, {box, note}))) co_return;
        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(box))) {
            // First the packages: when one cannot be deleted the groups stay, to try again.
            std::vector<std::string> failures;
            for (auto &p : packages) {
                std::string problem;
                try { co_await api()->del("api/drivers/" + seg(p["id"].str())); }
                catch (const ApiError &e) { if (e.status != 404) problem = describe_error(e); } // 404: already gone
                if (!problem.empty()) failures.push_back(p["displayName"].str() + ": " + problem);
            }
            if (!failures.empty()) {
                co_await load();
                co_await stop_if_failed(failures, packages.size());
            }
        }
        co_await batch(groups, [](const Json &g) { return g["name"].str(); }, [this](const Json &g) { return api()->del("api/driver-groups/" + seg(g["name"].str())); }, count_text(groups.size(), "Group.Deleted"));
    }
};

class DriverGroupPage : public Page {
public:
    DriverGroupPage(ContextPtr c, const std::string &name) : Page(std::move(c), name), name_(name) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(G("colName.HeaderText"), "displayName", false, true), text_column("INF", "infName"), text_column(G("colClass.HeaderText"), "className"), text_column(G("colProvider.HeaderText"), "provider"),
            version_column(), text_column(G("colArch.HeaderText"), "architecture"), size_column(), state_column(), text_column(G("colFolder.HeaderText"), "folderName", true)}, G("gridPackages.EmptyText")));
        add_action({.id = "add", .text = G("btnAddPackages.Text"), .icon = "list-add-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return add_some(); }, .primary = true});
        add_action({.id = "group", .text = G("btnGroupProperties.Text"), .icon = "document-properties-symbolic", .need = Need::Nothing, .admin = false, .accel = "<Control>p", .run = [this] { return group_details(); }});
        add_action({.id = "details", .text = G("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::One, .admin = false, .accel = "<Alt>Return", .run = [this] { return details(); }});
        add_action({.id = "remove", .text = G("btnRemove.Text"), .icon = "list-remove-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }});
        grid_->activated = [this] { run([this] { return details(); }); };
        finish(grid_->widget, grid_, "Package");
        if (admin()) drag_packages(grid_, name_);
    }
    std::vector<std::string> topics() const override { return {"driverGroups", "drivers"}; }

private:
    std::string name_;
    Json group_;
    Grid *grid_;
    std::string path() const { return "api/driver-groups/" + seg(name_); }
    Task<> load() override {
        auto groups = (co_await api()->get("api/driver-groups")).arr();
        auto mine = std::ranges::find_if(groups, [this](const Json &g) { return same(g["name"].str(), name_); });
        if (mine == groups.end()) {
            if (ctx->driver_groups_changed) ctx->driver_groups_changed(groups);
            throw std::runtime_error(G("DriverGroupNoLongerExists.Message", {name_}));
        }
        group_ = *mine;
        std::string about = group_["description"].str();
        set_subtitle(join({about.empty() ? G(group_["enabled"].b() ? "Enabled.Label" : "Disabled.Label") : about + "  ·  " + G(group_["enabled"].b() ? "Enabled.Label" : "Disabled.Label"),
                           G(group_["applicability"].str() == "All" ? "AllPackages.Label" : "MatchingPackages.Label"), P("colFilters.HeaderText") + ": " + describe_filters(group_["filters"])}, "  ·  "));
        grid_->set_items((co_await api()->get(path() + "/packages")).arr());
    }
    Task<> add_some() {
        auto all = (co_await api()->get("api/drivers")).arr();
        if (all.empty()) throw std::runtime_error(G("ThereAreNoDriverPackages.Message"));
        std::erase_if(all, [this](const Json &p) { return std::ranges::any_of(p["groups"].strings(), [this](auto &g) { return same(g, name_); }); });
        if (all.empty()) throw std::runtime_error(G("EveryDriverPackageAlreadyGroup.Message"));
        if (!co_await add_packages(root, api(), name_, all)) co_return;
        notify(G("PackagesAddedGroup.Message"));
        co_await load();
    }
    Task<> group_details() {
        std::string saved = co_await driver_group_properties(root, api(), group_, admin());
        if (saved.empty()) co_return;
        notify(G("DriverGroupSaved.Message"));
        if (saved == name_) { co_await load(); co_return; }
        auto go = ctx;
        auto groups = (co_await api()->get("api/driver-groups")).arr();
        // Under its new name it is another page.
        if (go->driver_groups_changed) go->driver_groups_changed(groups);
        go->navigate(DriverGroupKey + saved);
    }
    Task<> details() {
        if (grid_->single().null()) co_return;
        Json full = co_await api()->get("api/drivers/" + seg(grid_->single()["id"].str()));
        if (!co_await driver_properties(root, api(), full, admin())) co_return;
        notify(G("DriverPackageSaved.Message"));
        co_await load();
    }
    Task<> remove() {
        auto packages = grid_->selected();
        auto names = names_in(packages, "displayName");
        std::string text = ask_about("Package.Remove", names, G(names.size() == 1 ? "LeavesGroupPackageItselfKept.Message" : "TheyLeaveGroupPackagesThemselves.Message", {name_}));
        if (!co_await ask(root, G("btnRemove.Text"), text, G("btnRemove.Text"), true)) co_return;
        Json ids(Json::Array{});
        for (auto &p : packages) ids.push(p["id"]);
        co_await api()->post(path() + "/packages/remove", Json::object({{"packageIds", ids}}));
        notify(count_text(packages.size(), "Package.Removed"));
        co_await load();
    }
};
} // namespace

Page *drivers_page(ContextPtr c) { return new DriversPage(std::move(c)); }
Page *driver_groups_page(ContextPtr c) { return new DriverGroupsPage(std::move(c)); }
Page *driver_group_page(ContextPtr c, const std::string &name) { return new DriverGroupPage(std::move(c), name); }

} // namespace sds
