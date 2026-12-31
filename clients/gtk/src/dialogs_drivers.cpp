// SPDX-License-Identifier: GPL-3.0-or-later
#include "dialogs.hpp"
#include "page.hpp"
#include <algorithm>
#include <set>

namespace sds {

std::string describe_filters(const Json &filters) {
    if (filters.arr().empty()) return T("DriverGroupsPage", "None.Label");
    std::vector<std::string> r;
    for (auto &f : filters.arr())
        r.push_back(value_text("FilterType", f["type"].str()) + " " + value_text("FilterPolicy", f["policy"].str()) + ": " + join(f["values"].strings()));
    return join(r, "; ");
}

namespace {
std::string package_name(const Json &p) { return p["displayName"].str().empty() ? p["infName"].str() : p["displayName"].str(); }
std::string package_details(const Json &p) { return join({p["className"].str(), p["version"].str(), p["architecture"].str()}, "  ·  "); }
Json ids_of(const std::vector<Json> &packages) {
    Json ids(Json::Array{});
    for (auto &p : packages) ids.push(p["id"]);
    return ids;
}

// A row for a thing in a list, with a button that takes it out.
GtkWidget *item_row(const std::string &title, const std::string &subtitle, const std::string &remove, bool editable, std::function<void()> removed) {
    GtkWidget *r = adw_action_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title.c_str());
    adw_action_row_set_subtitle(ADW_ACTION_ROW(r), subtitle.c_str());
    if (editable) {
        GtkWidget *x = icon_button("list-remove-symbolic", remove, std::move(removed));
        gtk_widget_add_css_class(x, "flat");
        gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
        adw_action_row_add_suffix(ADW_ACTION_ROW(r), x);
    }
    return r;
}

// The filters of a driver group, edited in place.
class FilterList {
    struct Row { GtkWidget *row; Entry values; Combo type, policy; };
    std::vector<std::shared_ptr<Row>> rows_;
    bool editable_;
    std::string section_;

public:
    GtkWidget *group;
    FilterList(const std::string &section, const std::string &intro, bool editable) : editable_(editable), section_(section) {
        group = sds::group(T("DriverGroupPropertiesDialog", "tpFilters.Text"), intro);
        GtkWidget *more = icon_button("list-add-symbolic", L(section, "btnAddFilter.Text"), [this] {
            add_row({});
            gtk_widget_grab_focus(rows_.back()->row);
        });
        gtk_widget_add_css_class(more, "flat");
        gtk_widget_set_visible(more, editable);
        adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(group), more);
    }
    void add_row(const Json &f) {
        auto r = std::make_shared<Row>();
        r->values = entry(T(section_, "colValues.HeaderText"), join(f["values"].strings()));
        r->row = r->values.row;
        r->type = dropdown(value_choices("FilterType", {"Manufacturer", "Model", "ChassisType", "BiosVendor", "BiosVersion", "InstallImage", "OsVersion", "OsEdition", "OsLanguage"}), f["type"].str());
        r->policy = dropdown(value_choices("FilterPolicy", {"Include", "Exclude"}), f["policy"].str());
        adw_entry_row_add_prefix(ADW_ENTRY_ROW(r->row), r->policy.row);
        adw_entry_row_add_prefix(ADW_ENTRY_ROW(r->row), r->type.row);
        gtk_widget_set_sensitive(r->type.row, editable_);
        gtk_widget_set_sensitive(r->policy.row, editable_);
        gtk_editable_set_editable(GTK_EDITABLE(r->row), editable_);
        if (editable_) {
            GtkWidget *x = icon_button("user-trash-symbolic", L(section_, "btnRemoveFilter.Text"), [this, p = r.get()] {
                adw_preferences_group_remove(ADW_PREFERENCES_GROUP(group), p->row);
                std::erase_if(rows_, [p](auto &i) { return i.get() == p; });
            });
            gtk_widget_add_css_class(x, "flat");
            gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
            adw_entry_row_add_suffix(ADW_ENTRY_ROW(r->row), x);
        }
        add(group, r->row);
        rows_.push_back(r);
    }
    Json value() const {
        Json a(Json::Array{});
        for (auto &r : rows_) a.push(Json::object({{"type", r->type.value()}, {"policy", r->policy.value()}, {"values", Json::array(split_list(r->values.text()))}}));
        return a;
    }
};

Combo applicability(const std::string &value) {
    return combo(L("DriverGroupPropertiesDialog", "lblApplicabilityCaption.Text"),
                 {{"Matching", T("DriverGroupPropertiesDialog", "Applicability.Matching.Label")}, {"All", T("DriverGroupPropertiesDialog", "Applicability.All.Label")}}, value);
}

class NewGroupDialog : public Dialog {
    ClientPtr api_;
    Entry name_, description_;
    Combo apply_;
    Switch enabled_;
    FilterList filters_;
    static std::string S(const char *k) { return T("DriverGroupEditDialog", k); }

public:
    explicit NewGroupDialog(ClientPtr api) : Dialog(S("Form.Text"), S("btnOk.Text"), 640, 560), api_(std::move(api)), filters_("DriverGroupEditDialog", S("lblFilters.Text"), true) {
        name_ = entry(S("lblName.Text"));
        description_ = entry(S("lblDescription.Text"));
        apply_ = applicability("Matching");
        enabled_ = switch_row(S("chkEnabled.Text"), "", true);
        content(pref_page({group("", "", {name_.row, description_.row, apply_.row, enabled_.row}), filters_.group}));
    }
    void opened() override { gtk_widget_grab_focus(name_.row); }
    Task<> accept() override {
        if (name_.trimmed().empty()) { name_.error(true); throw std::runtime_error(T("DriverGroupPropertiesDialog", "EnterNameDriverGroup.Message")); }
        co_await api_->post("api/driver-groups", Json::object({{"name", name_.trimmed()}, {"description", or_null(description_.trimmed())}, {"enabled", enabled_.active()},
                                                               {"applicability", apply_.value()}, {"filters", filters_.value()}}));
        close(true);
    }
};

class PickPackagesDialog : public Dialog {
    ClientPtr api_;
    std::string group_;
    std::unique_ptr<Grid> grid_;

public:
    std::vector<Json> picked;
    // Without api, the choice is only given back.
    PickPackagesDialog(ClientPtr api, const std::string &group, const std::vector<Json> &packages)
        : Dialog(T("DriverGroupAddPackagesDialog", "AddPackages.Label", {group}), T("DriverGroupAddPackagesDialog", "btnOk.Text"), 720, 560), api_(std::move(api)), group_(group) {
        auto S = [](const char *k) { return T("DriverGroupAddPackagesDialog", k); };
        grid_ = std::make_unique<Grid>("id", std::vector<Column>{{S("colPackage.Text"), package_name, {}, {}, false, true},
                                                                 {S("colClass.Text"), [](const Json &p) { return p["className"].str(); }, {}, {}},
                                                                 {S("colVersion.Text"), [](const Json &p) { return p["version"].str(); }, {}, {}},
                                                                 {S("colArchitecture.Text"), [](const Json &p) { return p["architecture"].str(); }, {}, {}},
                                                                 {"INF", [](const Json &p) { return p["infName"].str(); }, {}, {}}},
                                       T("DriversPage", "gridDrivers.EmptyText"));
        grid_->set_items(packages);
        GtkWidget *s = gtk_search_entry_new();
        gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(s), T("DriversPage", "NameProviderHardwareId.Label").c_str());
        on(s, "search-changed", [this, s] {
            std::string t = trim(gtk_editable_get_text(GTK_EDITABLE(s)));
            grid_->set_filter([t](const Json &p) { return t.empty() || contains(package_name(p) + " " + p["infName"].str() + " " + p["provider"].str() + " " + p["className"].str(), t); });
        });
        margins(s, 12);
        grid_->activated = [this] { press(); };
        content(vbox(0, {label(T("Gtk", "PickPackages"), "dim-label"), s, grid_->widget}));
        gtk_widget_set_margin_start(gtk_widget_get_prev_sibling(s), 12);
        gtk_widget_set_margin_end(gtk_widget_get_prev_sibling(s), 12);
    }
    Task<> accept() override {
        picked = grid_->selected();
        if (picked.empty()) throw std::runtime_error(T("DriverGroupAddPackagesDialog", "TickPackagesAdd.Message"));
        if (api_) co_await api_->post("api/driver-groups/" + seg(group_) + "/packages", Json::object({{"packageIds", ids_of(picked)}}));
        close(true);
    }
};

class AddToGroupDialog : public Dialog {
    ClientPtr api_;
    std::vector<Json> packages_;
    Combo group_;

public:
    AddToGroupDialog(ClientPtr api, std::vector<Json> p, const std::vector<std::string> &groups)
        : Dialog(p.size() == 1 ? T("DriverAddToGroupDialog", "AddGroup.Label", {package_name(p[0])}) : T("DriverAddToGroupDialog", "AddPackagesGroup.Label", {p.size()}),
                 T("DriverAddToGroupDialog", "btnOk.Text"), 460), api_(std::move(api)), packages_(std::move(p)) {
        std::vector<Choice> c;
        for (auto &g : groups) c.push_back({g, g});
        group_ = combo(T("DriverAddToGroupDialog", "lblGroup.Text"), c);
        content(pref_page({group("", "", {group_.row})}));
    }
    Task<> accept() override {
        co_await api_->post("api/driver-groups/" + seg(group_.value()) + "/packages", Json::object({{"packageIds", ids_of(packages_)}}));
        close(true);
    }
};

// ---- Properties of a group ----

class DriverGroupDialog : public TabDialog {
    ClientPtr api_;
    bool editable_;
    Json before_;
    Entry name_, description_;
    Combo apply_;
    Switch enabled_;
    FilterList filters_;
    GtkWidget *packages_group_, *add_;
    std::vector<GtkWidget *> rows_;
    std::vector<Json> saved_packages_, packages_;
    bool loaded_ = false;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("DriverGroupPropertiesDialog", k, a); }
    static std::string C(const char *k) { return L("DriverGroupPropertiesDialog", k); }

    Json request() const {
        return Json::object({{"name", name_.trimmed()}, {"description", or_null(description_.trimmed())}, {"enabled", enabled_.active()}, {"applicability", apply_.value()}, {"filters", filters_.value()}});
    }
    void show_packages() {
        for (auto *r : rows_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(packages_group_), r);
        rows_.clear();
        std::ranges::sort(packages_, {}, [](const Json &p) { return lower(package_name(p)); });
        adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(packages_group_), escape(L("DriverGroupPropertiesDialog", "PackagesInGroup.Message", {packages_.size()})).c_str());
        for (auto &p : packages_) {
            std::string id = p["id"].str();
            GtkWidget *r = item_row(package_name(p), package_details(p), C("btnRemovePackage.Text"), editable_, [this, id] {
                std::erase_if(packages_, [&](const Json &i) { return i["id"].str() == id; });
                on_main([this, keep = Ref<GtkWidget>::keep(root)] { show_packages(); });
            });
            add(packages_group_, r);
            rows_.push_back(r);
        }
    }
    void pick() {
        launch([this]() -> Task<> {
            auto all = (co_await api_->get("api/drivers")).arr();
            size_t total = all.size();
            std::set<std::string> in;
            for (auto &p : packages_) in.insert(p["id"].str());
            std::erase_if(all, [&](const Json &p) { return in.contains(p["id"].str()); });
            if (all.empty()) throw std::runtime_error(S(total ? "EveryPackageInGroup.Message" : "NoDriverPackages.Message"));
            auto d = make<PickPackagesDialog>(nullptr, name, all);
            if (!co_await d->run(root)) co_return;
            packages_.insert(packages_.end(), d->picked.begin(), d->picked.end());
            show_packages();
        });
    }

public:
    std::string name;
    bool saved = false;
    DriverGroupDialog(ClientPtr api, const Json &g, bool editable)
        : TabDialog(S("Properties.Label", {g["name"].str()}), editable ? T("DriverGroupEditDialog", "btnOk.Text") : "", 720, 640), api_(std::move(api)), editable_(editable),
          filters_("DriverGroupPropertiesDialog", S("lblFiltersIntro.Text"), editable), name(g["name"].str()) {
        name_ = entry(T("DriverGroupEditDialog", "lblName.Text"), name);
        description_ = entry(C("lblDescriptionCaption.Text"), g["description"].str());
        gtk_editable_set_editable(GTK_EDITABLE(name_.row), editable);
        gtk_editable_set_editable(GTK_EDITABLE(description_.row), editable);
        apply_ = applicability(g["applicability"].str());
        enabled_ = switch_row(C("chkEnabled.Text"), "", g["enabled"].b());
        gtk_widget_set_sensitive(apply_.row, editable);
        gtk_widget_set_sensitive(enabled_.row, editable);
        for (auto &f : g["filters"].arr()) filters_.add_row(f);
        tab(S("tpGeneral.Text"), "document-properties-symbolic",
            pref_page({group("", "", {name_.row, description_.row, apply_.row, enabled_.row}),
                       group("", "", {info_row(C("lblPackagesCaption.Text"), g["packageCount"].str()), info_row(C("lblCreatedCaption.Text"), format_date(g["createdUtc"].str())), info_row(C("lblIdCaption.Text"), g["id"].str())})}));
        tab(S("tpFilters.Text"), "edit-find-symbolic", pref_page({filters_.group}));
        packages_group_ = group(C("lblPackagesIntro.Text"));
        add_ = icon_button("list-add-symbolic", C("btnAddPackage.Text"), [this] { pick(); });
        gtk_widget_add_css_class(add_, "flat");
        gtk_widget_set_visible(add_, editable);
        gtk_widget_set_sensitive(add_, FALSE);
        adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(packages_group_), add_);
        tab(S("tpPackages.Text"), "package-x-generic-symbolic", pref_page({packages_group_}));
        json_tab("DriverGroupPropertiesDialog", g);
        before_ = request();
    }
    void opened() override {
        launch([this]() -> Task<> {
            try {
                saved_packages_ = packages_ = (co_await api_->get("api/driver-groups/" + seg(name) + "/packages")).arr();
                loaded_ = true;
                gtk_widget_set_sensitive(add_, TRUE);
                show_packages();
            } catch (const std::exception &e) {
                adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(packages_group_), escape(S("PackagesCouldNotRead.Message", {describe_error(e)})).c_str());
            }
        });
    }
    Task<> accept() override {
        if (name_.trimmed().empty()) { name_.error(true); throw std::runtime_error(S("EnterNameDriverGroup.Message")); }
        Json now = request();
        if (!(now == before_)) {
            Json g = co_await api_->put("api/driver-groups/" + seg(name), now);
            saved = true;
            name = g["name"].str().empty() ? name_.trimmed() : g["name"].str(); // the packages are saved under the new name
            before_ = now;
        }
        if (loaded_) {
            auto difference = [](const std::vector<Json> &a, const std::vector<Json> &b) {
                std::vector<Json> r;
                for (auto &i : a) if (std::ranges::none_of(b, [&](auto &j) { return j["id"].str() == i["id"].str(); })) r.push_back(i);
                return r;
            };
            auto added = difference(packages_, saved_packages_), removed = difference(saved_packages_, packages_);
            std::string base = "api/driver-groups/" + seg(name) + "/packages";
            if (!added.empty()) { co_await api_->post(base, Json::object({{"packageIds", ids_of(added)}})); saved = true; }
            if (!removed.empty()) { co_await api_->post(base + "/remove", Json::object({{"packageIds", ids_of(removed)}})); saved = true; }
            saved_packages_ = packages_;
        }
        close(true);
    }
};

// ---- Properties of a package ----

class PackageDialog : public TabDialog {
    ClientPtr api_;
    Json package_;
    bool editable_;
    Entry name_;
    Switch enabled_;
    GtkWidget *groups_group_;
    std::vector<Check> checks_;
    std::vector<std::string> all_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("DriverPackagePropertiesDialog", k, a); }
    static std::string C(const char *k) { return L("DriverPackagePropertiesDialog", k); }
    bool member(const std::string &g) const {
        auto in = package_["groups"].strings();
        return std::find(in.begin(), in.end(), g) != in.end();
    }

public:
    bool saved = false;
    PackageDialog(ClientPtr api, Json p, bool editable)
        : TabDialog(S("Properties.Label", {package_name(p)}), editable ? T("DriverGroupEditDialog", "btnOk.Text") : "", 680, 640), api_(std::move(api)), package_(std::move(p)), editable_(editable) {
        const Json &d = package_;
        name_ = entry(T("DriverGroupEditDialog", "lblName.Text"), d["displayName"].str());
        gtk_editable_set_editable(GTK_EDITABLE(name_.row), editable);
        enabled_ = switch_row(C("chkEnabled.Text"), "", d["enabled"].b());
        gtk_widget_set_sensitive(enabled_.row, editable);
        auto yes = [](const Json &v) { return S(v.b() ? "Yes.Label" : "No.Label"); };
        std::string inf = d["folderName"].str().empty() ? d["infName"].str() : d["folderName"].str() + "\\" + d["infName"].str();
        tab(S("tpGeneral.Text"), "document-properties-symbolic",
            pref_page({group("", "", {name_.row, enabled_.row}),
                       group("", "", {info_row(C("lblProviderCaption.Text"), d["provider"].str()), info_row(C("lblClassCaption.Text"), d["className"].str()), info_row(C("lblClassGuidCaption.Text"), d["classGuid"].str()),
                                      info_row(C("lblVersionCaption.Text"), d["version"].str()), info_row(C("lblDateCaption.Text"), d["driverDate"].str()), info_row(C("lblArchitectureCaption.Text"), d["architecture"].str()),
                                      info_row(C("lblSignedCaption.Text"), yes(d["signed"])), info_row(C("lblBootCriticalCaption.Text"), yes(d["bootCritical"])),
                                      info_row(C("lblSizeCaption.Text"), S("Bytes.Label", {format_bytes(d["sizeBytes"].i64()), d["sizeBytes"].i64()})), info_row(C("lblImportedCaption.Text"), format_date(d["importedUtc"].str()))}),
                       group("", "", {info_row(C("lblIdCaption.Text"), d["id"].str()), info_row(C("lblInfCaption.Text"), inf), info_row(C("lblCatalogCaption.Text"), d["catalogFile"].str()), info_row(C("lblLocationCaption.Text"), d["uncPath"].str())})}));
        auto &ids = d["hardwareIds"].arr();
        // Can be thousands: a list that only makes the rows on the screen.
        GListStore *store = g_list_store_new(G_TYPE_OBJECT);
        for (auto &i : ids) {
            GObject *o = row_new(i);
            g_list_store_append(store, o);
            g_object_unref(o);
        }
        GtkListItemFactory *f = gtk_signal_list_item_factory_new();
        on(f, "setup", [](const GValue *v, GValue *) {
            GtkWidget *a = label("", "monospace"), *b = label("", "dim-label caption");
            selectable(a);
            GtkWidget *x = vbox(2, {a, b});
            margins(x, 6);
            gtk_list_item_set_child(GTK_LIST_ITEM(g_value_get_object(v)), x);
        });
        on(f, "bind", [](const GValue *v, GValue *) {
            GtkListItem *i = GTK_LIST_ITEM(g_value_get_object(v));
            const Json &j = row_json(gtk_list_item_get_item(i));
            GtkWidget *a = gtk_widget_get_first_child(gtk_list_item_get_child(i));
            gtk_label_set_text(GTK_LABEL(a), j["hardwareId"].str().c_str());
            gtk_label_set_text(GTK_LABEL(gtk_widget_get_next_sibling(a)), j["description"].str().c_str());
        });
        GtkWidget *list = gtk_list_view_new(GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(store))), f);
        gtk_list_view_set_show_separators(GTK_LIST_VIEW(list), TRUE);
        GtkWidget *s = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), list);
        gtk_widget_set_vexpand(s, TRUE);
        gtk_widget_add_css_class(s, "card");
        GtkWidget *b = vbox(12, {label(S("HardwareIDsPackageInstallsDrivers.Message", {ids.size()})), s});
        margins(b, 18);
        tab(S("tpDrivers.Text"), "application-x-firmware-symbolic", b);
        groups_group_ = group("", S("lblGroupsIntro.Text"));
        tab(S("tpGroups.Text"), "folder-symbolic", pref_page({groups_group_}));
        json_tab("DriverPackagePropertiesDialog", d);
    }
    void opened() override {
        launch([this]() -> Task<> {
            try {
                for (auto &g : (co_await api_->get("api/driver-groups")).arr()) {
                    std::string n = g["name"].str();
                    Check c = check_row(n, escape(g["description"].str()), member(n));
                    gtk_widget_set_sensitive(c.row, editable_);
                    add(groups_group_, c.row);
                    checks_.push_back(c);
                    all_.push_back(n);
                }
            } catch (const std::exception &e) {
                adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(groups_group_), escape(S("DriverGroupsCouldNotRead.Message", {describe_error(e)})).c_str());
            }
        });
    }
    Task<> accept() override {
        std::string name = name_.trimmed();
        if (name.empty()) { name_.error(true); throw std::runtime_error(S("EnterNameDriverPackage.Message")); }
        if (name != package_["displayName"].str() || enabled_.active() != package_["enabled"].b()) {
            Json groups = package_["groups"], p = co_await api_->patch("api/drivers/" + seg(package_["id"].str()), Json::object({{"displayName", name}, {"enabled", enabled_.active()}}));
            package_.set("displayName", name).set("enabled", enabled_.active());
            saved = true;
        }
        Json ids = Json::array({package_["id"].str()});
        for (size_t i = 0; i < checks_.size(); i++) {
            if (checks_[i].active() == member(all_[i])) continue;
            co_await api_->post("api/driver-groups/" + seg(all_[i]) + "/packages" + (checks_[i].active() ? "" : "/remove"), Json::object({{"packageIds", ids}}));
            saved = true;
        }
        close(true);
    }
};

// ---- Add drivers ----

class DriverWizard : public Wizard {
    enum { Welcome, Location, Groups, Settings, Review, Run, Done };
    ClientPtr api_;
    Check local_, server_, existing_, fresh_, none_, every_, some_;
    Source source_;
    Entry path_, new_name_, new_description_;
    std::vector<Json> groups_;
    std::vector<Check> picks_;
    std::vector<std::pair<std::string, Check>> architectures_;
    Switch enabled_;
    Source::Choice choice_;
    std::string created_;
    bool read_ = false, open_ = true;
    GtkWidget *picks_group_, *review_, *stage_, *bar_, *done_, *details_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("DriverAddWizard", k, a); }

    bool is_created(const std::string &n) const { return !created_.empty() && same(created_, n); }
    std::string server_path() const { return trim(replace_all(path_.text(), "\"", "")); }
    std::vector<std::string> targets() const {
        std::vector<std::string> r;
        if (fresh_.active()) r.push_back(is_created(new_name_.trimmed()) ? created_ : new_name_.trimmed());
        if (existing_.active())
            for (size_t i = 0; i < picks_.size(); i++) if (picks_[i].active()) r.push_back(groups_[i]["name"].str());
        return r;
    }
    std::vector<std::string> architectures() const {
        std::vector<std::string> r;
        for (auto &[n, c] : architectures_) if (c.active()) r.push_back(n);
        return r;
    }
    void update() {
        source_.show(local_.active(), false);
        gtk_widget_set_sensitive(path_.row, server_.active());
        for (auto &p : picks_) gtk_widget_set_sensitive(p.row, existing_.active());
        gtk_widget_set_sensitive(new_name_.row, fresh_.active());
        gtk_widget_set_sensitive(new_description_.row, fresh_.active());
        for (auto &[n, c] : architectures_) gtk_widget_set_sensitive(c.row, some_.active());
    }
    void show_groups() {
        std::set<std::string> on;
        if (read_) for (size_t i = 0; i < picks_.size(); i++) if (picks_[i].active()) on.insert(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(picks_[i].row)));
        for (auto &p : picks_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(picks_group_), p.row);
        picks_.clear();
        for (auto &g : groups_) {
            std::string n = g["name"].str(), title = g["enabled"].b() ? n : S("Disabled.Label", {n});
            picks_.push_back(check_row(title, escape(g["description"].str()), on.contains(title)));
            add(picks_group_, picks_.back().row);
        }
        gtk_widget_set_sensitive(existing_.row, !groups_.empty());
        if (groups_.empty() && existing_.active()) fresh_.set(true);
        read_ = true;
        update();
    }
    std::string describe() const {
        std::string s = (local_.active() ? S("FileComputer.Label", {source_.file()}) : S("PathServer.Label", {server_path()})) + "\n\n";
        auto g = targets();
        if (g.empty()) s += S("DriverGroupsNoneComputersDo.Message") + "\n";
        else if (fresh_.active()) {
            s += S("DriverGroup.Label", {g[0], is_created(g[0]) ? "" : S("New.Label")}) + "\n";
            if (auto d = new_description_.trimmed(); !d.empty()) s += S("Description.Label", {d}) + "\n";
        } else s += S(g.size() == 1 ? "DriverGroup2.Label" : "DriverGroups2.Label") + "\n    " + join(g, "\n    ") + "\n";
        s += "\n" + S("Architectures.Label", {every_.active() ? S("AllDriversSupport.Label") : join(architectures())}) + "\n";
        return s + S("Enabled.Label", {S(enabled_.active() ? "Yes.Label" : "No.Label")});
    }
    void show_job() {
        const Json &j = result.jobs[0];
        std::string from = local_.active() ? basename_of(source_.file()) : server_path();
        gtk_label_set_text(GTK_LABEL(stage_), S("AddingDrivers2.Label", {from, "\n", j["stage"].str().empty() ? value_text("JobStatus", j["status"].str()) : j["stage"].str(), j["progress"].i64()}).c_str());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), double(j["progress"].i64()) / 100);
    }
    void show_result() {
        const Json &job = result.jobs[0];
        Json r = job_result(job);
        auto &in = r["imported"].arr(), &had = r["duplicates"].arr(), &skipped = r["skipped"].arr();
        std::string text, list;
        bool bad = false;
        auto packages = [&](const std::string &caption, const Json::Array &p) {
            if (p.empty()) return;
            list += caption + " (" + std::to_string(p.size()) + "):\n";
            for (auto &i : p) list += "    " + i["displayName"].str() + " (" + i["className"].str() + ", " + i["architecture"].str() + ")\n";
            list += "\n";
        };
        if (job["status"].str() != "Succeeded") {
            bad = true;
            text = S("ServerStoppedAddingDrivers.Message", {job["error"].str().empty() ? S("ServerGaveNoReason.Message") : job["error"].str()});
        } else if (r.null()) text = S("ServerFinishedAddingDrivers.Message");
        else {
            packages(S("Added.Label"), in);
            packages(S("AlreadyServer.Label"), had);
            if (!skipped.empty()) {
                list += S("Skipped.Label", {skipped.size()}) + "\n";
                for (auto &k : skipped) list += "    " + (local_.active() ? basename_of(k["inf"].str()) : k["inf"].str()) + ": " + k["reason"].str() + "\n";
            }
            if (in.empty() && had.empty()) {
                bad = true;
                text = S(skipped.empty() ? "NoDriversWereFoundLocation.Message" : "NoDriversWereAddedList.Message");
            } else {
                text = in.empty() ? S("ServerAlreadyHadTheseDriver.Message") : in.size() == 1 ? S("1DriverPackageWasAdded.Message") : S("DriverPackagesWereAdded.Message", {in.size()});
                auto g = targets();
                text += g.empty() ? S("GiveNewPackagesComputersAdd.Message") : S(in.size() + had.size() == 1 ? "ItIsIn.Message" : "TheyAre.Message", {join(g)});
                if (!enabled_.active() && !in.empty()) text += S("NewPackagesAreDisabledEnable.Message");
                if (!skipped.empty()) text += S("SomeFilesWereSkippedList.Message");
            }
        }
        gtk_label_set_text(GTK_LABEL(done_), text.c_str());
        if (bad) gtk_widget_add_css_class(done_, "error");
        gtk_label_set_text(GTK_LABEL(details_), trim(list).empty() ? "" : list.c_str());
    }
    void follow() {
        launch([this]() -> Task<> {
            Json &job = result.jobs[0];
            show_job();
            while (open_ && !job_finished(job)) {
                co_await sleep_ms(1000);
                if (!open_) co_return;
                try {
                    Json latest = co_await api_->get("api/jobs/" + seg(job["id"].str()));
                    if (!latest.null()) job = latest;
                    show_error("");
                    show_job();
                } catch (const std::exception &e) { show_error(describe_error(e)); }
            }
            if (!open_) co_return;
            show_result();
            go(Done);
        });
    }

public:
    WizardResult result;
    DriverWizard(ClientPtr api, const std::string &file) : Wizard("DriverAddWizard"), api_(api), source_(api, "DriverAddWizard", Source::Local) {
        welcome();
        local_ = check_row(S("rbLocalSource.Text"), "", true);
        server_ = check_row(S("rbServerSource.Text"), "", false, &local_);
        path_ = entry(S("lblServerPath.Text"));
        GtkWidget *a = group("", S("lblSourceIntro.Text"), {local_.row});
        for (auto *r : source_.rows) add(a, r);
        GtkWidget *p = step(S("DriverLocation.Label"), S("ChooseWhereDriversAre.Message"), pref_page({a, group("", "", {server_.row, path_.row})}));
        source_.accept_drops(p);
        existing_ = check_row(S("rbExistingGroups.Text"), "", true);
        fresh_ = check_row(S("rbNewGroup.Text"), "", false, &existing_);
        none_ = check_row(S("rbNoGroup.Text"), S("lblNoGroupNote.Text"), false, &existing_);
        new_name_ = entry(S("lblGroupName.Text"));
        new_description_ = entry(S("lblGroupDescription.Text"));
        picks_group_ = group("", S("lblGroupsIntro.Text"), {existing_.row});
        step(S("DriverGroups.Label"), S("ChooseWhichDriverGroupsGive.Message"), pref_page({picks_group_, group("", "", {fresh_.row, new_name_.row, new_description_.row}), group("", "", {none_.row})}));
        every_ = check_row(S("rbAllArchitectures.Text"), "", true);
        some_ = check_row(S("rbSomeArchitectures.Text"), "", false, &every_);
        architectures_ = {{"amd64", check_row(S("chkAmd64.Text"), "", true)}, {"arm64", check_row(S("chkArm64.Text"))}, {"x86", check_row(S("chkX86.Text"))}};
        GtkWidget *g = group("", S("lblSettingsIntro.Text"), {every_.row, some_.row});
        for (auto &[n, c] : architectures_) add(g, c.row);
        enabled_ = switch_row(S("chkEnabled.Text"), S("lblEnabledNote.Text"), true);
        step(S("DriverSettings.Label"), S("ChooseWhichDriversAddWhether.Message"), pref_page({g, group("", S("lblEnabled.Text"), {enabled_.row})}));
        review_ = label("");
        selectable(review_);
        step(S("ReadyAddDrivers.Label"), S("ReviewYourChoices.Message"), pref_page({label(S("lblReview.Text"), "dim-label"), review_}), S("Add.Label"));
        stage_ = label("");
        bar_ = gtk_progress_bar_new();
        step(S("AddingDrivers.Label"), S("ServerAddingDriversDriverStore.Message"), pref_page({stage_, bar_, label(S("lblRunNote.Text"), "dim-label")}));
        done_ = label("");
        details_ = label("", "caption");
        selectable(details_);
        step(S("lblDoneTitle.Text"), "", pref_page({done_, details_, label(S("lblDoneNext.Text"), "dim-label")}), S("Finish.Label"));
        for (auto *c : {&local_, &existing_, &fresh_, &every_}) c->changed([this] { update(); });
        if (!file.empty()) source_.set_file(file);
        update();
    }
    bool can_go_back(size_t n) override { return n > Welcome && n < Run; }
    void entered(size_t n) override {
        gtk_button_set_label(GTK_BUTTON(cancel_button), S(n == Run ? "Close.Label" : "btnCancel.Text").c_str());
        gtk_widget_set_visible(cancel_button, n != Done);
        if (n == Run) { set_next(S("Finish.Label"), false); follow(); }
    }
    Task<size_t> leave(size_t n) override {
        if (n == Location) {
            if (server_.active()) {
                if (server_path().empty()) { path_.error(true); throw std::runtime_error(S("EnterPathDriversServer.Message")); }
                choice_ = {server_path(), ""};
            } else {
                if (source_.file().empty()) throw std::runtime_error(S("ChooseZIPFileContainsDrivers.Message"));
                if (!lower(source_.file()).ends_with(".zip")) throw std::runtime_error(S("OnlyZIPFileCanSent.Message"));
                try { choice_ = co_await source_.resolve(root); }
                catch (const Cancelled &) { throw std::runtime_error(S("UploadWasCancelledServerTook.Message")); }
            }
            groups_ = (co_await api_->get("api/driver-groups")).arr();
            show_groups();
        } else if (n == Groups) {
            if (existing_.active() && targets().empty()) throw std::runtime_error(S("SelectLeastOneDriverGroup.Message"));
            if (fresh_.active()) {
                std::string name = new_name_.trimmed(), bad = name.empty() ? S("EnterNameGroup.Message") : "";
                for (auto &g : groups_) if (!is_created(name) && same(g["name"].str(), name)) bad = S("GroupAlreadyExistsSelectList.Message", {name});
                if (!bad.empty()) { new_name_.error(true); throw std::runtime_error(bad); }
            }
        } else if (n == Settings) {
            if (some_.active() && architectures().empty()) throw std::runtime_error(S("SelectLeastOneArchitecture.Message"));
            gtk_label_set_text(GTK_LABEL(review_), describe().c_str());
        } else if (n == Review) {
            auto g = targets();
            if (fresh_.active() && !is_created(g[0])) {
                // Without filters it applies to every computer, which then gets the drivers that match its hardware.
                co_await api_->post("api/driver-groups", Json::object({{"name", g[0]}, {"description", or_null(new_description_.trimmed())}, {"enabled", true}, {"applicability", "Matching"}, {"filters", Json(Json::Array{})}}));
                created_ = g[0];
                result.group_created = true;
            }
            result.jobs = {co_await api_->post("api/drivers/import" + query("uploadId", choice_.upload),
                                               Json::object({{"sourcePath", or_null(choice_.path)}, {"architectures", every_.active() ? Json() : Json::array(architectures())},
                                                             {"driverGroups", Json::array(g)}, {"enabled", enabled_.active()}}))};
            source_.keep_upload();
        }
        co_return n + 1;
    }
    void dismissed() override {
        open_ = false;
        source_.discard();
        result.done = !result.jobs.empty() || result.group_created;
    }
};
} // namespace

Task<bool> driver_properties(GtkWidget *parent, ClientPtr api, Json package, bool editable) {
    auto d = make<PackageDialog>(std::move(api), std::move(package), editable);
    (void)co_await d->run(parent);
    co_return d->saved;
}
Task<bool> add_to_driver_group(GtkWidget *parent, ClientPtr api, std::vector<Json> packages, std::vector<std::string> groups) {
    auto d = make<AddToGroupDialog>(std::move(api), std::move(packages), groups);
    co_return co_await d->run(parent);
}
Task<bool> new_driver_group(GtkWidget *parent, ClientPtr api) {
    auto d = make<NewGroupDialog>(std::move(api));
    co_return co_await d->run(parent);
}
Task<std::string> driver_group_properties(GtkWidget *parent, ClientPtr api, Json group, bool editable) {
    auto d = make<DriverGroupDialog>(std::move(api), group, editable);
    (void)co_await d->run(parent);
    co_return d->saved ? d->name : "";
}
Task<bool> add_packages(GtkWidget *parent, ClientPtr api, std::string group, std::vector<Json> packages) {
    auto d = make<PickPackagesDialog>(std::move(api), group, packages);
    co_return co_await d->run(parent);
}
Task<WizardResult> driver_add_wizard(GtkWidget *parent, ClientPtr api, std::string file) {
    auto d = make<DriverWizard>(std::move(api), file);
    (void)co_await d->run(parent);
    co_return d->result;
}

} // namespace sds
