// SPDX-License-Identifier: GPL-3.0-or-later
#include "dialogs.hpp"
#include "page.hpp"
#include <algorithm>

namespace sds {
namespace {

std::string names_of(const std::vector<Json> &items) {
    std::vector<std::string> n;
    for (auto &i : items) n.push_back(i["name"].str());
    return join(n);
}

// ---- Image groups ----

class GroupDialog : public Dialog {
    ClientPtr api_;
    Json group_;
    Entry name_, description_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImageGroupEditDialog", k, a); }

public:
    GroupDialog(ClientPtr api, Json g)
        : Dialog(g.null() ? S("Form.Text") : S("Edit.Label", {g["name"].str()}), g.null() ? S("btnOk.Text") : S("Save.Label"), 460), api_(std::move(api)), group_(std::move(g)) {
        name_ = entry(S(group_.null() ? "lblName.Text" : "NameRenamesFolder.Label"), group_["name"].str());
        description_ = entry(S("lblDescription.Text"), group_["description"].str());
        content(pref_page({group("", "", {name_.row, description_.row})}));
    }
    void opened() override { gtk_widget_grab_focus(name_.row); }
    Task<> accept() override {
        std::string name = name_.trimmed(), description = description_.trimmed();
        if (name.empty()) { name_.error(true); throw std::runtime_error(T("ImageAddWizard", "EnterNameGroup.Message")); }
        if (!valid_file_name(name)) { name_.error(true); throw std::runtime_error(T("ImageAddWizard", "GroupFolderServerNameCannot.Message")); }
        if (group_.null()) co_await api_->post("api/image-groups", Json::object({{"name", name}, {"description", or_null(description)}}));
        else // only a changed name renames; an empty description clears it
            co_await api_->patch("api/image-groups/" + seg(group_["name"].str()),
                                 Json::object({{"name", name == group_["name"].str() ? Json() : Json(name)}, {"description", description}}));
        close(true);
    }
};

// ---- Copy, move, export, replace ----

class CopyDialog : public Dialog {
    ClientPtr api_;
    std::vector<Json> items_;
    bool move_;
    Combo target_;
    Entry file_, name_, description_;
    GtkWidget *more_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImageCopyDialog", k, a); }

public:
    std::vector<Json> jobs;
    CopyDialog(ClientPtr api, std::vector<Json> images, bool move, std::vector<std::string> targets, const std::string &target)
        : Dialog(images.size() == 1 ? S(move ? "Move2.Label" : "Copy.Label", {images[0]["name"].str()}) : S(move ? "MoveImages.Label" : "CopyImages.Label", {images.size()}),
                 move ? S("Move.Label") : S("btnOk.Text"), 480),
          api_(std::move(api)), items_(std::move(images)), move_(move) {
        std::vector<Choice> c;
        for (auto &t : targets) c.push_back({t, t});
        target_ = combo(S("lblTargetGroup.Text"), c, target);
        bool one = items_.size() == 1;
        name_ = entry(S("lblImageName.Text"), one ? items_[0]["name"].str() : "");
        file_ = entry(S("lblFileName.Text") + " (" + S("DefaultsCurrentName.Label") + ")");
        description_ = entry(S("lblDescription.Text"), one ? items_[0]["description"].str() : "");
        more_ = adw_expander_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(more_), S("lnkMore.Text").c_str());
        for (auto *r : {name_.row, file_.row, description_.row}) adw_expander_row_add_row(ADW_EXPANDER_ROW(more_), r);
        GtkWidget *g = group("", "", {target_.row});
        if (one) add(g, more_); // several images keep their names
        else g_object_ref_sink(more_), g_object_set_data_full(G_OBJECT(root), "sds-more", more_, g_object_unref);
        content(pref_page({g}));
    }
    Task<> accept() override {
        Json body = Json::object({{"targetGroup", target_.value()}, {"fileName", or_null(file_.trimmed())}, {"name", or_null(name_.trimmed())}, {"description", or_null(description_.trimmed())}});
        co_await each(items_, "name", [&](const Json &i) -> Task<> {
            jobs.push_back(co_await api_->post("api/images/" + i["id"].str() + (move_ ? "/move" : "/copy"), body));
        });
        close(true);
    }
};

class ExportDialog : public Dialog {
    ClientPtr api_;
    Json image_;
    Check download_, server_;
    Entry path_, name_, description_;
    Switch append_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImageExportDialog", k, a); }

public:
    Json job;
    ExportDialog(ClientPtr api, Json i) : Dialog(S("Export.Label", {i["name"].str()}), S("btnOk.Text"), 480), api_(std::move(api)), image_(std::move(i)) {
        download_ = check_row(S("rbDownload.Text"), "", true);
        server_ = check_row(S("rbServer.Text"), "", false, &download_);
        path_ = entry(S("ExampleDExportsInstallWim.Message"));
        append_ = switch_row(S("chkAppend.Text"));
        name_ = entry(S("lblExportName.Text"), image_["name"].str());
        description_ = entry(S("lblExportDescription.Text"), image_["description"].str());
        GtkWidget *more = adw_expander_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(more), S("lnkMore.Text").c_str());
        adw_expander_row_add_row(ADW_EXPANDER_ROW(more), name_.row);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(more), description_.row);
        auto update = [this] {
            gtk_widget_set_visible(path_.row, server_.active());
            gtk_widget_set_visible(append_.row, server_.active());
        };
        server_.changed(update);
        update();
        content(pref_page({group("", "", {download_.row, server_.row, path_.row, append_.row}), group("", "", {more})}));
    }
    Task<> accept() override {
        bool server = server_.active();
        if (server && path_.trimmed().empty()) { path_.error(true); throw std::runtime_error(S("EnterWhereSaveFileServer.Message")); }
        job = co_await api_->post("api/images/" + image_["id"].str() + "/export",
                                  Json::object({{"destinationPath", server ? Json(path_.trimmed()) : Json()}, {"append", server && append_.active()},
                                                {"name", or_null(name_.trimmed())}, {"description", or_null(description_.trimmed())}}));
        close(true);
    }
};

class ReplaceDialog : public Dialog {
    ClientPtr api_;
    Json image_;
    Source source_;
    Entry index_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImageReplaceDialog", k, a); }

public:
    Json job;
    ReplaceDialog(ClientPtr api, Json i)
        : Dialog(S("Replace.Label", {i["name"].str()}), S("btnOk.Text"), 520), api_(api), image_(std::move(i)), source_(api, "ImageReplaceDialog", Source::Both) {
        index_ = entry(S("lblIndex.Text"), "1");
        GtkWidget *g = group("", S("lblLead.Text"));
        for (auto *r : source_.rows) add(g, r);
        source_.accept_drops(root);
        content(pref_page({g, group("", "", {index_.row})}));
    }
    Task<> accept() override {
        int64_t index = 1;
        if (!index_.trimmed().empty() && !whole_number(index_.text(), index)) { index_.error(true); throw std::runtime_error(S("EnterWholeNumber.Message", {S("lblIndex.Text")})); }
        auto src = co_await source_.resolve(root);
        job = co_await api_->post("api/images/" + image_["id"].str() + "/replace" + query("uploadId", src.upload), Json::object({{"sourcePath", or_null(src.path)}, {"index", index}}));
        source_.keep_upload();
        close(true);
    }
    void dismissed() override { source_.discard(); }
};

// ---- Filters of an image ----

const std::vector<std::string> Chassis = {
    "Advanced TCA", "All-in-One", "Bus Expansion Chassis", "Compact PCI", "Desktop", "Docking Station", "Expansion Chassis", "Handheld", "Laptop",
    "Low Profile Desktop", "Lunch Box", "Main System Chassis", "Mini Tower", "Multi System Chassis", "Notebook", "Other", "Peripheral Chassis", "Pizza Box",
    "Portable", "Rack Mount Chassis", "Sealed Case Computer", "Space Saving", "Storage Chassis", "Sub Chassis", "Sub-Notebook", "Tower", "Unknown Chassis"};

class FilterDialog : public Dialog {
    Combo type_, policy_, chassis_;
    Entry value_;
    GtkWidget *hint_, *list_, *values_group_, *add_chassis_;
    std::vector<std::string> values_;
    std::vector<GtkWidget *> rows_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImageFilterDialog", k, a); }
    bool uses_list() const { return type_.value() == "ChassisType"; }

    void update() {
        static const std::pair<const char *, const char *> hints[] = {
            {"Manufacturer", "ManufacturerComputersSMBIOSDataExample.Message"}, {"Model", "ModelComputersSMBIOSDataExample.Message"},
            {"ChassisType", "ChassisTypeComputerReportsPick.Message"}, {"BiosVendor", "BIOSVendorExampleAmericanMegatrends.Message"},
            {"BiosVersion", "BIOSVersionComputerReports.Message"}, {"Uuid", "ComputersSMBIOSUUIDAsGUID.Message"}};
        std::string hint;
        for (auto &[t, k] : hints) if (type_.value() == t) hint = S(k);
        gtk_label_set_text(GTK_LABEL(hint_), S("CaseIgnoredComputerDoesNot.Message", {hint}).c_str());
        gtk_widget_set_visible(chassis_.row, uses_list());
        gtk_widget_set_visible(value_.row, !uses_list());
        adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(values_group_),
                                        escape(L("ImageFilterDialog", policy_.value() == "Exclude" ? "ClientsValueMustNoneThese.Message" : "lblValues.Text")).c_str());
    }
    void show_values() {
        for (auto *r : rows_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(values_group_), r);
        rows_.clear();
        for (auto &v : values_) {
            GtkWidget *r = adw_action_row_new();
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), v.c_str());
            GtkWidget *x = icon_button("user-trash-symbolic", L("ImageFilterDialog", "btnRemoveValue.Text"), [this, v] {
                std::erase(values_, v);
                on_main([this, keep = Ref<GtkWidget>::keep(root)] { show_values(); }); // not from inside the button that goes away
            });
            gtk_widget_add_css_class(x, "flat");
            gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
            gtk_widget_set_visible(x, editable_);
            adw_action_row_add_suffix(ADW_ACTION_ROW(r), x);
            add(values_group_, r);
            rows_.push_back(r);
        }
    }
    void add_value(const std::string &v) {
        for (auto &i : values_) if (same(i, v)) return;
        values_.push_back(v);
        show_values();
    }
    void add_typed() {
        if (uses_list()) { add_value(chassis_.value()); return; }
        std::string v = value_.trimmed();
        if (v.empty()) return;
        if (type_.value() == "Uuid" && clean_guid(v).empty()) { value_.error(true); throw std::runtime_error(S("NotUUIDEnterAsGUID.Message", {v})); }
        add_value(v);
        value_.set("");
    }
    void try_add() {
        show_error("");
        try { add_typed(); }
        catch (const std::exception &e) { show_error(e.what()); }
    }
    bool editable_;

public:
    Json filter;
    FilterDialog(const Json &f, bool editable)
        : Dialog(f.null() ? S("Form.Text") : S(editable ? "EditFilter.Label" : "Filter.Label"), editable ? S("btnOk.Text") : "", 500, 560), editable_(editable) {
        type_ = combo(L("ImageFilterDialog", "lblType.Text"), value_choices("FilterType", {"Manufacturer", "Model", "ChassisType", "BiosVendor", "BiosVersion", "Uuid"}), f["type"].str());
        policy_ = combo(L("ImageFilterDialog", "lblOperator.Text"), value_choices("FilterOperator", {"Include", "Exclude"}), f["policy"].str());
        std::vector<Choice> c;
        for (auto &n : Chassis) c.push_back({n, n});
        chassis_ = combo(L("ImageFilterDialog", "ChassisType.Label"), c);
        add_chassis_ = icon_button("list-add-symbolic", L("ImageFilterDialog", "btnAddValue.Text"), [this] { try_add(); });
        gtk_widget_add_css_class(add_chassis_, "flat");
        gtk_widget_set_valign(add_chassis_, GTK_ALIGN_CENTER);
        adw_action_row_add_suffix(ADW_ACTION_ROW(chassis_.row), add_chassis_);
        value_ = entry(L("ImageFilterDialog", "lblValue.Text"));
        adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(value_.row), TRUE);
        on(value_.row, "apply", [this] { try_add(); });
        hint_ = label("", "dim-label caption");
        values_group_ = group();
        values_ = f["values"].strings();
        type_.changed([this] { show_error(""); update(); });
        policy_.changed([this] { update(); });
        for (auto *w : {type_.row, policy_.row, chassis_.row, value_.row}) gtk_widget_set_sensitive(w, editable);
        content(pref_page({group("", "", {type_.row, policy_.row}), vbox(6, {group("", "", {value_.row, chassis_.row}), hint_}), values_group_}));
        update();
        show_values();
    }
    Task<> accept() override {
        if (!uses_list() || values_.empty()) add_typed();
        if (values_.empty()) throw std::runtime_error(S("AddLeastOneValue.Message"));
        if (type_.value() == "Uuid")
            for (auto &v : values_) if (clean_guid(v).empty()) throw std::runtime_error(S("NotUUIDRemoveChooseAnother.Message", {v}));
        filter = Json::object({{"type", type_.value()}, {"policy", policy_.value()}, {"values", Json::array(values_)}});
        close(true);
        co_return;
    }
};

// ---- Properties of an image ----

const std::vector<std::string> Access = {"Read", "Modify", "FullControl"}; // each includes the ones before
int rank_of(const std::string &access) {
    for (size_t i = 0; i < Access.size(); i++) if (same(Access[i], access)) return int(i) + 1;
    return 0;
}

class ImageDialog : public TabDialog {
    ClientPtr api_;
    Json image_;
    bool editable_;
    Entry name_, description_, priority_;
    Switch unattend_;
    std::unique_ptr<UnattendRow> file_;
    // Filters
    std::vector<Json> filters_;
    bool filters_loaded_ = false, filters_dirty_ = false;
    GtkWidget *filters_group_, *add_filter_;
    std::vector<GtkWidget *> filter_rows_;
    // Permissions
    struct Identity { std::string name; int allow = 0, deny = 0, inherited_allow = 0, inherited_deny = 0; };
    std::vector<std::shared_ptr<Identity>> identities_;
    bool acl_loaded_ = false, acl_dirty_ = false, filling_ = false;
    Switch inherit_;
    Entry new_identity_;
    GtkWidget *who_group_, *acl_status_;
    std::vector<GtkWidget *> who_rows_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImagePropertiesDialog", k, a); }
    static std::string C(const char *k) { return L("ImagePropertiesDialog", k); }

    void show_filters() {
        for (auto *r : filter_rows_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(filters_group_), r);
        filter_rows_.clear();
        for (size_t i = 0; i < filters_.size(); i++) {
            const Json &f = filters_[i];
            GtkWidget *r = adw_action_row_new();
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), (value_text("FilterType", f["type"].str()) + " – " + value_text("FilterOperator", f["policy"].str())).c_str());
            adw_action_row_set_subtitle(ADW_ACTION_ROW(r), escape(join(f["values"].strings(), "; ")).c_str());
            GtkWidget *x = icon_button("user-trash-symbolic", C("btnRemoveFilter.Text"), [this, i] {
                filters_.erase(filters_.begin() + long(i));
                filters_dirty_ = true;
                on_main([this, keep = Ref<GtkWidget>::keep(root)] { show_filters(); });
            });
            gtk_widget_add_css_class(x, "flat");
            gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
            gtk_widget_set_visible(x, editable_);
            adw_action_row_add_suffix(ADW_ACTION_ROW(r), x);
            adw_action_row_add_suffix(ADW_ACTION_ROW(r), gtk_image_new_from_icon_name("go-next-symbolic"));
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), TRUE);
            on(r, "activated", [this, i] { edit_filter(i); });
            add(filters_group_, r);
            filter_rows_.push_back(r);
        }
    }
    void edit_filter(size_t i) {
        launch([this, i]() -> Task<> {
            auto d = make<FilterDialog>(i < filters_.size() ? filters_[i] : Json(), editable_);
            if (!co_await d->run(root) || !editable_) co_return;
            if (i < filters_.size()) filters_[i] = d->filter;
            else filters_.push_back(d->filter);
            filters_dirty_ = true;
            show_filters();
        });
    }

    void acl_note(const std::string &text, bool error = false) {
        gtk_label_set_text(GTK_LABEL(acl_status_), text.c_str());
        gtk_widget_set_visible(acl_status_, !text.empty());
        if (error) gtk_widget_add_css_class(acl_status_, "error");
        else gtk_widget_remove_css_class(acl_status_, "error");
    }
    void show_identities() {
        for (auto *r : who_rows_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(who_group_), r);
        who_rows_.clear();
        for (auto &p : identities_) {
            GtkWidget *r = adw_expander_row_new();
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), p->name.c_str());
            adw_expander_row_set_expanded(ADW_EXPANDER_ROW(r), identities_.size() == 1);
            struct Boxes { GtkWidget *row; std::vector<GtkWidget *> allow, deny; bool filling = false; };
            auto boxes = std::make_shared<Boxes>();
            boxes->row = r;
            auto show = [p, boxes] {
                boxes->filling = true;
                for (int i = 0; i < 3; i++) {
                    gtk_check_button_set_active(GTK_CHECK_BUTTON(boxes->allow[size_t(i)]), p->allow > i || p->inherited_allow > i);
                    gtk_check_button_set_active(GTK_CHECK_BUTTON(boxes->deny[size_t(i)]), p->deny > i || p->inherited_deny > i);
                }
                boxes->filling = false;
                std::vector<std::string> t;
                if (int a = std::max(p->allow, p->inherited_allow)) t.push_back(value_text("EntryType", "Allow") + ": " + value_text("Access", Access[size_t(a) - 1]));
                if (int d = std::max(p->deny, p->inherited_deny)) t.push_back(value_text("EntryType", "Deny") + ": " + value_text("Access", Access[size_t(d) - 1]));
                adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(boxes->row), escape(join(t)).c_str());
            };
            GtkWidget *grid = gtk_grid_new();
            gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
            gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
            margins(grid, 12);
            gtk_grid_attach(GTK_GRID(grid), label(S("colAllow.HeaderText"), "dim-label"), 1, 0, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), label(S("colDeny.HeaderText"), "dim-label"), 2, 0, 1, 1);
            for (int i = 0; i < 3; i++) {
                GtkWidget *n = label(value_text("Access", Access[size_t(i)]));
                gtk_widget_set_hexpand(n, TRUE);
                gtk_grid_attach(GTK_GRID(grid), n, 0, 3 - i, 1, 1);
                for (bool allow : {true, false}) {
                    GtkWidget *c = gtk_check_button_new();
                    std::string what = value_text("Access", Access[size_t(i)]) + ": " + value_text("EntryType", allow ? "Allow" : "Deny");
                    gtk_accessible_update_property(GTK_ACCESSIBLE(c), GTK_ACCESSIBLE_PROPERTY_LABEL, what.c_str(), -1);
                    gtk_widget_set_sensitive(c, editable_);
                    (allow ? boxes->allow : boxes->deny).push_back(c);
                    gtk_grid_attach(GTK_GRID(grid), c, allow ? 1 : 2, 3 - i, 1, 1);
                    on(c, "toggled", [this, p, boxes, show, i, allow] {
                        if (boxes->filling) return;
                        int rank = i + 1, &own = allow ? p->allow : p->deny, inherited = allow ? p->inherited_allow : p->inherited_deny;
                        acl_note("");
                        if (own >= rank) own = rank - 1;
                        else if (inherited >= rank) acl_note(S("PermissionInheritedImageGroupClear.Message"));
                        else {
                            // Allow and Deny always overlap, as each level includes the ones below: one clears the other.
                            own = rank;
                            (allow ? p->deny : p->allow) = 0;
                        }
                        acl_dirty_ = true;
                        show();
                    });
                }
            }
            GtkWidget *line = gtk_list_box_row_new();
            gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(line), grid);
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(line), FALSE);
            gtk_widget_set_focusable(line, FALSE);
            adw_expander_row_add_row(ADW_EXPANDER_ROW(r), line);
            GtkWidget *x = icon_button("user-trash-symbolic", C("btnRemoveIdentity.Text"), [this, p, show] {
                p->allow = p->deny = 0;
                acl_dirty_ = true;
                if (p->inherited_allow || p->inherited_deny) {
                    acl_note(S("KeepsPermissionsInheritsImageGroup.Message", {p->name}));
                    show();
                    return;
                }
                std::erase(identities_, p);
                on_main([this, keep = Ref<GtkWidget>::keep(root)] { show_identities(); });
            });
            gtk_widget_add_css_class(x, "flat");
            gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
            gtk_widget_set_visible(x, editable_);
            adw_expander_row_add_suffix(ADW_EXPANDER_ROW(r), x);
            show();
            add(who_group_, r);
            who_rows_.push_back(r);
        }
    }
    void fill_acl(const Json &acl) {
        identities_.clear();
        for (auto &e : acl["entries"].arr()) {
            std::shared_ptr<Identity> p;
            for (auto &i : identities_) if (same(i->name, e["identity"].str())) p = i;
            if (!p) identities_.push_back(p = std::make_shared<Identity>(Identity{e["identity"].str()}));
            int &r = e["inherited"].b() ? (e["allow"].b() ? p->inherited_allow : p->inherited_deny) : (e["allow"].b() ? p->allow : p->deny);
            r = std::max(r, rank_of(e["access"].str()));
        }
        filling_ = true;
        inherit_.set(acl["inheritFromParent"].b());
        filling_ = false;
        acl_dirty_ = false;
        show_identities();
    }
    void add_identity() {
        std::string n = new_identity_.trimmed();
        if (n.empty()) return;
        new_identity_.set("");
        for (auto &i : identities_) if (same(i->name, n)) return;
        identities_.push_back(std::make_shared<Identity>(Identity{n, 1})); // like Windows, a new name starts with Read
        acl_dirty_ = true;
        show_identities();
    }

public:
    ImageDialog(ClientPtr api, Json i, bool editable)
        : TabDialog(S("Properties.Label", {i["name"].str()}), editable ? T("ImageGroupEditDialog", "Save.Label") : ""), api_(std::move(api)), image_(std::move(i)), editable_(editable) {
        const Json &m = image_;
        // General
        name_ = entry(T("ImageCopyDialog", "lblImageName.Text"), m["name"].str());
        description_ = entry(C("lblDescriptionCaption.Text"), m["description"].str());
        priority_ = entry(C("lblPriorityCaption.Text"), m["priority"].str());
        for (auto &e : {name_, description_, priority_}) gtk_editable_set_editable(GTK_EDITABLE(e.row), editable);
        std::string status = m["status"].str(), state = S(m["enabled"].b() ? "Online.Label" : "Offline.Label");
        if (!status.empty() && status != "Ready") state += " (" + value_text("ImageStatus", status) + (m["statusMessage"].str().empty() ? "" : ": " + m["statusMessage"].str()) + ")";
        unattend_ = switch_row(C("chkUnattend.Text"), "", m["hasUnattend"].b());
        gtk_widget_set_sensitive(unattend_.row, editable);
        file_ = std::make_unique<UnattendRow>(C("lblUnattendFileCaption.Text"), m["unattendUnc"].str(), S("SelectUnattendFile.Label"), "ImagePropertiesDialog", editable);
        file_->problem = [this](const std::string &p) { show_error(p); };
        file_->changed = [this] { if (!file_->xml.empty()) unattend_.set(true); };
        g_object_bind_property(unattend_.row, "active", file_->row, "sensitive", G_BINDING_SYNC_CREATE);
        if (editable) accept_files(root, {"xml"}, [this](std::string f) { file_->load(f); });
        char grouped[32];
        g_snprintf(grouped, sizeof grouped, "%'" G_GINT64_FORMAT, gint64(m["totalBytes"].i64()));
        tab(S("tpGeneral.Text"), "document-properties-symbolic",
            pref_page({group("", "", {name_.row, description_.row, priority_.row}), group("", "", {unattend_.row, file_->row}),
                       group("", "", {info_row(C("lblStateCaption.Text"), state), info_row(C("lblImageTypeCaption.Text"), S("lblImageType.Text")), info_row(C("lblArchitectureCaption.Text"), m["architecture"].str()),
                                      info_row(C("lblGroupCaption.Text"), m["groupName"].str()), info_row(C("lblFileNameCaption.Text"), m["fileName"].str()), info_row(C("lblFormatCaption.Text"), "WIM"),
                                      info_row(C("lblSizeCaption.Text"), S("MBBytes.Label", {m["totalBytes"].i64() / 1048576, grouped})), info_row(C("lblHalCaption.Text"), m["hal"].str()),
                                      info_row(C("lblCreatedCaption.Text"), format_date(m["createdUtc"].str())), info_row(C("lblModifiedCaption.Text"), format_date(m["modifiedUtc"].str()))})}));
        // Filters
        filters_group_ = group("", S("lblFiltersIntro.Text"));
        add_filter_ = icon_button("list-add-symbolic", C("btnAddFilter.Text"), [this] { edit_filter(filters_.size()); });
        gtk_widget_add_css_class(add_filter_, "flat");
        gtk_widget_set_visible(add_filter_, editable);
        adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(filters_group_), add_filter_);
        tab(S("tpFilters.Text"), "edit-find-symbolic", pref_page({filters_group_}));
        if (!m["filters"].null()) {
            filters_ = m["filters"].arr();
            filters_loaded_ = true;
            show_filters();
        }
        // Permissions
        inherit_ = switch_row(C("chkInherit.Text"));
        on(inherit_.row, "notify::active", [this] { if (!filling_) acl_dirty_ = true; });
        new_identity_ = entry(S("DOMAINUserGroup.Label"));
        adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(new_identity_.row), TRUE);
        on(new_identity_.row, "apply", [this] { add_identity(); });
        who_group_ = group(C("lblIdentities.Text"));
        acl_status_ = label(S("lblPermissionsStatus.Text"), "dim-label");
        GtkWidget *g = group("", "", {inherit_.row});
        if (editable) add(g, new_identity_.row);
        else g_object_ref_sink(new_identity_.row), g_object_set_data_full(G_OBJECT(root), "sds-new", new_identity_.row, g_object_unref);
        gtk_widget_set_sensitive(g, FALSE);
        g_object_set_data(G_OBJECT(who_group_), "sds-edit", g);
        tab(S("tpPermissions.Text"), "system-users-symbolic", pref_page({acl_status_, g, who_group_}));
        json_tab("ImagePropertiesDialog", image_);
    }
    void opened() override {
        launch([this]() -> Task<> {
            std::string base = "api/images/" + image_["id"].str();
            if (!filters_loaded_) {
                try {
                    filters_ = (co_await api_->get(base + "/filters")).arr();
                    filters_loaded_ = true;
                    show_filters();
                } catch (const std::exception &e) {
                    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(filters_group_), escape(S("FiltersCouldNotRead.Message", {describe_error(e)})).c_str());
                    gtk_widget_set_sensitive(add_filter_, FALSE);
                }
            }
            try {
                fill_acl(co_await api_->get(base + "/acl"));
                acl_loaded_ = true;
                acl_note("");
                gtk_widget_set_sensitive(GTK_WIDGET(g_object_get_data(G_OBJECT(who_group_), "sds-edit")), editable_);
            } catch (const std::exception &e) { acl_note(S("PermissionsCouldNotRead.Message", {describe_error(e)}), true); }
        });
    }
    Task<> accept() override {
        std::string base = "api/images/" + image_["id"].str(), name = name_.trimmed(), description = description_.trimmed();
        int64_t priority = 0;
        if (name.empty()) { name_.error(true); throw std::runtime_error(S("EnterNameImage.Message")); }
        if (!whole_number(priority_.text(), priority)) { priority_.error(true); throw std::runtime_error(S("PriorityEnterWholeNumber.Message")); }
        add_identity(); // one that was typed but not added
        if (unattend_.active() && file_->xml.empty() && !image_["hasUnattend"].b()) throw std::runtime_error(S("SelectUnattendFileImageInstalls.Message"));
        saved_ = true; // from here on, part of it may be
        if (name != image_["name"].str() || description != image_["description"].str() || priority != image_["priority"].i64())
            image_ = co_await api_->patch(base, Json::object({{"name", name}, {"description", description}, {"priority", priority}}));
        if (!unattend_.active()) {
            if (image_["hasUnattend"].b()) co_await api_->set_optional_xml(base + "/unattend", "");
        } else if (!file_->xml.empty()) co_await api_->set_optional_xml(base + "/unattend", file_->xml);
        if (filters_dirty_ && filters_loaded_) {
            co_await api_->put(base + "/filters", Json(filters_));
            filters_dirty_ = false;
        }
        if (acl_dirty_ && acl_loaded_) {
            Json entries(Json::Array{});
            for (auto &p : identities_) {
                if (p->allow) entries.push(Json::object({{"identity", p->name}, {"access", Access[size_t(p->allow) - 1]}, {"allow", true}}));
                if (p->deny) entries.push(Json::object({{"identity", p->name}, {"access", Access[size_t(p->deny) - 1]}, {"allow", false}}));
            }
            co_await api_->put(base + "/acl", Json::object({{"inheritFromParent", inherit_.active()}, {"entries", entries}}));
        }
        close(true);
    }
    bool saved_ = false;
};

// ---- Add images ----

class ImageWizard : public Wizard {
    enum { Welcome, Group, File, Images, Settings, Review, Run, Done };
    ClientPtr api_;
    std::string wanted_, created_;
    std::vector<Json> groups_, found_;
    std::vector<Check> picks_;
    Check existing_, fresh_;
    Combo group_;
    Entry new_name_, new_description_, name_, description_, file_name_, priority_;
    Source source_;
    std::string upload_, described_;
    GtkWidget *images_group_, *selection_, *review_, *stage_, *bar_, *done_;
    Switch enabled_;
    std::unique_ptr<UnattendRow> unattend_;
    bool open_ = true;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ImageAddWizard", k, a); }

    bool is_created(const std::string &n) const { return !created_.empty() && same(created_, n); }
    std::string target() const { return existing_.active() ? group_.value() : is_created(new_name_.trimmed()) ? created_ : new_name_.trimmed(); }
    std::vector<Json> picked() const {
        std::vector<Json> r;
        for (size_t i = 0; i < picks_.size(); i++) if (picks_[i].active()) r.push_back(found_[i]);
        return r;
    }
    static std::string image_name(const Json &i) { return i["name"].str().empty() ? S("Image.Label", {i["index"].i64()}) : i["name"].str(); }
    void count() { gtk_label_set_text(GTK_LABEL(selection_), S("Selected.Label", {picked().size(), picks_.size()}).c_str()); }
    void show_images() {
        for (auto &p : picks_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(images_group_), p.row);
        picks_.clear();
        for (auto &i : found_) {
            std::string sub = join({i["architecture"].str(), i["version"].str(), join(i["languages"].strings()), format_bytes(i["totalBytes"].i64())}, "  ·  ");
            Check c = check_row(image_name(i), escape(sub), true);
            c.changed([this] { count(); });
            add(images_group_, c.row);
            picks_.push_back(c);
        }
        count();
    }
    void prepare_settings() {
        auto p = picked();
        bool one = p.size() == 1;
        gtk_widget_set_sensitive(name_.row, one);
        gtk_widget_set_sensitive(description_.row, one);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(name_.row), S(one ? "lblImageName.Text" : "ImageNameOnlySingleImage.Message").c_str());
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(description_.row), S(one ? "lblDescription.Text" : "DescriptionOnlySingleImage.Message").c_str());
        std::string id = one ? upload_ + "/" + p[0]["index"].str() : "";
        if (!one || id != described_) {
            name_.set(one ? p[0]["name"].str() : "");
            description_.set(one ? p[0]["description"].str() : "");
        }
        described_ = id;
    }
    std::string describe() const {
        auto p = picked();
        std::string s = S("ImageGroup2.Label", {target(), fresh_.active() && !is_created(target()) ? S("New.Label") : ""}) + "\n" + S("Source.Label", {source_.file()}) + "\n\n";
        s += (p.size() == 1 ? S("Image2.Label") : S("Images.Label", {p.size()})) + "\n";
        for (auto &i : p)
            s += "    " + (p.size() == 1 && !name_.trimmed().empty() ? name_.trimmed() : image_name(i)) + " (" + join({i["architecture"].str(), i["version"].str(), format_bytes(i["totalBytes"].i64())}) + ")\n";
        s += "\n";
        if (auto t = description_.trimmed(); !t.empty()) s += S("Description.Label", {t}) + "\n";
        if (auto t = file_name_.trimmed(); !t.empty()) s += S("FileName.Label", {t}) + "\n";
        if (auto t = priority_.trimmed(); !t.empty()) s += S("Priority.Label", {t}) + "\n";
        s += S("OfferedComputersRightAway.Label", {S(enabled_.active() ? "Yes.Label" : "No.Label")}) + "\n";
        return s + S("ImageUnattend.Label", {S(unattend_->xml.empty() ? "None.Label" : "Yes.Label")});
    }
    void show_job() {
        const Json &j = result.jobs[0];
        gtk_label_set_text(GTK_LABEL(stage_), (j["description"].str() + "\n" + value_text("JobStatus", j["status"].str()) + " (" + describe_progress(j) + ")").c_str());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), double(j["progress"].i64()) / 100);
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
            bool good = job["status"].str() == "Succeeded";
            std::string text = good ? S("ImagesWereAdded.Message", {target(), S(enabled_.active() ? "ComputersBootNetworkCanInstall.Message" : "TheyAreDisabledEnableThem.Message")})
                                    : S("ServerStoppedAddingImages.Message", {job["error"].str().empty() ? S("ServerGaveNoReason.Message") : job["error"].str()});
            gtk_label_set_text(GTK_LABEL(done_), text.c_str());
            if (!good) gtk_widget_add_css_class(done_, "error");
            go(Done);
        });
    }

public:
    WizardResult result;
    ImageWizard(ClientPtr api, const std::string &group_name, const std::string &file) : Wizard("ImageAddWizard"), api_(api), wanted_(group_name), source_(api, "ImageAddWizard", Source::Local) {
        welcome();
        existing_ = check_row(S("rbExistingGroup.Text"), "", true);
        group_ = combo(S("ImageGroup.Label"), {});
        fresh_ = check_row(S("rbNewGroup.Text"), "", false, &existing_);
        new_name_ = entry(S("lblGroupName.Text"));
        new_description_ = entry(S("lblGroupDescription.Text"));
        auto update = [this] {
            gtk_widget_set_sensitive(group_.row, existing_.active());
            gtk_widget_set_sensitive(new_name_.row, !existing_.active());
            gtk_widget_set_sensitive(new_description_.row, !existing_.active());
        };
        existing_.changed(update);
        update();
        step(S("ImageGroup.Label"), S("ChooseGroupWillHoldImages.Message"),
             pref_page({group("", S("lblGroupIntro.Text"), {existing_.row, group_.row}), group("", "", {fresh_.row, new_name_.row, new_description_.row})}));
        GtkWidget *f = group("", S("lblSourceIntro.Text"));
        for (auto *r : source_.rows) add(f, r);
        if (!file.empty()) source_.set_file(file);
        GtkWidget *p = step(S("ImageFile.Label"), S("ChooseFileContainsImages.Message"), pref_page({f}));
        source_.accept_drops(p);
        images_group_ = group("", S("lblImagesIntro.Text"));
        selection_ = label("", "dim-label", false);
        gtk_widget_set_hexpand(selection_, TRUE);
        auto all = [this](bool on) { return [this, on] { for (auto &c : picks_) c.set(on); }; };
        step(S("AvailableImages.Label"), S("ChooseWhichImagesFileAdd.Message"),
             pref_page({images_group_, hbox(6, {selection_, text_button(S("btnSelectAll.Text"), all(true)), text_button(S("btnSelectNone.Text"), all(false))})}));
        name_ = entry(S("lblImageName.Text"));
        description_ = entry(S("lblDescription.Text"));
        file_name_ = entry(S("lblFileName.Text"));
        priority_ = entry(S("lblPriority.Text"));
        enabled_ = switch_row(S("chkEnabled.Text"), "", true);
        unattend_ = std::make_unique<UnattendRow>(S("lblUnattend.Text"), "", S("PrepareUnattendedAnswerFileImage.Message"), "ImageAddWizard");
        unattend_->problem = [this](const std::string &p) { show_error(p); };
        p = step(S("ImageSettings.Label"), S("ChooseHowImagesAreShown.Message"),
                 pref_page({group("", "", {name_.row, description_.row, file_name_.row, priority_.row}), group("", "", {enabled_.row, unattend_->row})}));
        accept_files(p, {"xml"}, [this](std::string f) { unattend_->load(f); });
        review_ = label("");
        selectable(review_);
        step(S("ReadyAddImages.Label"), S("ReviewYourChoices.Message"), pref_page({label(S("lblReview.Text"), "dim-label"), review_}), S("Add.Label"));
        stage_ = label("");
        bar_ = gtk_progress_bar_new();
        step(S("AddingImages.Label"), S("ServerCopyingImagesGroup.Message"), pref_page({stage_, bar_, label(S("lblRunNote.Text"), "dim-label")}));
        done_ = label("");
        step(S("lblDoneTitle.Text"), "", pref_page({done_, label(S("lblDoneNext.Text"), "dim-label")}), S("Finish.Label"));
    }
    bool can_go_back(size_t n) override { return n > Welcome && n < Run; }
    void entered(size_t n) override {
        gtk_button_set_label(GTK_BUTTON(cancel_button), S(n == Run ? "Close.Label" : "btnCancel.Text").c_str());
        gtk_widget_set_visible(cancel_button, n != Done);
        if (n == Run) { set_next(S("Finish.Label"), false); follow(); }
    }
    Task<size_t> leave(size_t n) override {
        switch (n) {
        case Welcome: {
            std::string now = group_.value().empty() ? wanted_ : group_.value();
            try { groups_ = (co_await api_->get("api/image-groups")).arr(); }
            catch (const std::exception &e) { throw std::runtime_error(S("ImageGroupsCouldNotRead.Message", {describe_error(e)})); }
            std::vector<Choice> c;
            for (auto &g : groups_) c.push_back({g["name"].str(), g["name"].str()});
            group_.fill(c);
            for (auto &g : c) if (same(g.value, now)) group_.set(g.value);
            if (groups_.empty()) fresh_.set(true);
            gtk_widget_set_sensitive(existing_.row, !groups_.empty());
            break;
        }
        case Group: {
            if (existing_.active()) {
                if (group_.value().empty()) throw std::runtime_error(S("ChooseImageGroup.Message"));
                break;
            }
            std::string name = new_name_.trimmed();
            std::string bad = name.empty() ? S("EnterNameGroup.Message") : !valid_file_name(name) ? S("GroupFolderServerNameCannot.Message") : "";
            for (auto &g : groups_) if (!is_created(name) && same(g["name"].str(), name)) bad = S("GroupAlreadyExistsChooseAbove.Message", {name});
            if (!bad.empty()) { new_name_.error(true); throw std::runtime_error(bad); }
            break;
        }
        case File: {
            Source::Choice c;
            try { c = co_await source_.resolve(root); }
            catch (const Cancelled &) { throw std::runtime_error(S("UploadWasCancelledServerTook.Message")); }
            if (c.upload == upload_ && !found_.empty()) break;
            auto images = (co_await api_->send("POST", "api/images/inspect" + query("uploadId", c.upload), Json::object({{"sourcePath", Json()}}), {}, 300)).arr();
            if (images.empty()) throw std::runtime_error(S("FileContainsNoImages.Message"));
            upload_ = c.upload;
            found_ = images;
            show_images();
            break;
        }
        case Images:
            if (picked().empty()) throw std::runtime_error(S("SelectLeastOneImage.Message"));
            prepare_settings();
            break;
        case Settings: {
            int64_t x;
            if (!valid_file_name(file_name_.trimmed())) { file_name_.error(true); throw std::runtime_error(S("FileNameCannotContain.Message")); }
            if (!priority_.trimmed().empty() && !whole_number(priority_.text(), x)) { priority_.error(true); throw std::runtime_error(S("PriorityMustWholeNumber.Message")); }
            gtk_label_set_text(GTK_LABEL(review_), describe().c_str());
            break;
        }
        case Review: {
            Json indexes(Json::Array{}), priority;
            for (auto &i : picked()) indexes.push(i["index"]);
            int64_t x;
            if (whole_number(priority_.text(), x)) priority = x;
            std::string to = target();
            if (fresh_.active() && !is_created(to)) {
                co_await api_->post("api/image-groups", Json::object({{"name", to}, {"description", or_null(new_description_.trimmed())}}));
                created_ = to;
                result.group_created = true;
            }
            result.jobs = {co_await api_->post("api/image-groups/" + seg(to) + "/images" + query("uploadId", upload_),
                                               Json::object({{"fileName", or_null(file_name_.trimmed())}, {"name", or_null(name_.trimmed())}, {"description", or_null(description_.trimmed())},
                                                             {"priority", priority}, {"enabled", enabled_.active()}, {"unattendXml", or_null(unattend_->xml)}, {"indexes", indexes}}))};
            source_.keep_upload(); // the job deletes it when it ends
            break;
        }
        default: break;
        }
        co_return n + 1;
    }
    void dismissed() override {
        open_ = false;
        source_.discard();
        result.done = !result.jobs.empty() || result.group_created;
    }
};

// A question with a switch, for things that are deleted with what belongs to them.
template <class D> Task<Outcome> outcome(Held<D> d, GtkWidget *parent) {
    Outcome o;
    o.done = co_await d->run(parent);
    o.changed = d->changed;
    co_return o;
}

class DeleteDialog : public Dialog {
    std::vector<Json> items_;
    Switch also_;
    std::function<Task<>(const Json &, bool)> work_;

public:
    bool changed = false;
    DeleteDialog(const std::string &title, const std::string &text, const std::string &also, const std::string &ok, std::vector<Json> items, std::function<Task<>(const Json &, bool)> work)
        : Dialog(title, ok, 460), items_(std::move(items)), work_(std::move(work)) {
        gtk_widget_remove_css_class(ok_button, "suggested-action");
        gtk_widget_add_css_class(ok_button, "destructive-action");
        adw_dialog_set_default_widget(dialog, cancel_button);
        also_ = switch_row(also);
        content(pref_page({label(text), group("", "", {also_.row})}));
    }
    Task<> accept() override {
        bool also = also_.active();
        co_await each(items_, "name", [&](const Json &i) { return work_(i, also); }, &changed);
        close(true);
    }
};
} // namespace

Task<bool> edit_image_group(GtkWidget *parent, ClientPtr api, Json g) {
    auto d = make<GroupDialog>(std::move(api), std::move(g));
    co_return co_await d->run(parent);
}

Task<Outcome> delete_image_groups(GtkWidget *parent, ClientPtr api, std::vector<Json> g) {
    auto S = [](const char *k, std::vector<Arg> a = {}) { return T("ImageGroupDeleteDialog", k, a); };
    int64_t images = 0;
    for (auto &i : g) images += i["imageCount"].i64();
    bool one = g.size() == 1;
    auto work = [api](const Json &i, bool force) { return api->del("api/image-groups/" + seg(i["name"].str()) + query("force", force ? "true" : "")); };
    std::string names = names_of(g);
    co_return co_await outcome(make<DeleteDialog>(one ? S("Delete.Label", {names}) : S("DeleteImageGroups.Label", {g.size()}),
                                                  S(one ? "DeleteImageGroupFolder.Message" : "DeleteTheseImageGroupsTheir.Message", {names}),
                                                  S(one ? "AlsoDeleteImageSContains.Message" : "AlsoDeleteImageSThey.Message", {images}), S("btnOk.Text"), g, work), parent);
}

Task<Outcome> delete_computers(GtkWidget *parent, ClientPtr api, std::vector<Json> c) {
    auto S = [](const char *k, std::vector<Arg> a = {}) { return T("ComputerDeleteDialog", k, a); };
    bool one = c.size() == 1;
    auto work = [api](const Json &i, bool ad) { return api->del("api/computers/" + i["id"].str() + query("deleteFromDirectory", ad ? "true" : "")); };
    std::string names = names_of(c);
    co_return co_await outcome(make<DeleteDialog>(one ? S("Delete.Label", {names}) : S("DeleteComputers.Label", {c.size()}),
                                                  one ? S("lblLead.Text") : S("DeletingTheseComputersRemovesTheir.Message", {names}),
                                                  S(one ? "chkDeleteFromDirectory.Text" : "AlsoDeleteActiveDirectoryObjects.Message"), S("btnOk.Text"), c, work), parent);
}

Task<Outcome> copy_images(GtkWidget *parent, ClientPtr api, std::vector<Json> images, bool move, std::vector<std::string> targets, std::string target) {
    auto d = make<CopyDialog>(std::move(api), std::move(images), move, std::move(targets), target);
    Outcome o;
    o.done = co_await d->run(parent);
    o.jobs = d->jobs; // cancelled after some were queued: those are followed all the same
    co_return o;
}
Task<Json> export_image(GtkWidget *parent, ClientPtr api, Json image) {
    auto d = make<ExportDialog>(std::move(api), std::move(image));
    co_return co_await d->run(parent) ? d->job : Json();
}
Task<Json> replace_image(GtkWidget *parent, ClientPtr api, Json image) {
    auto d = make<ReplaceDialog>(std::move(api), std::move(image));
    co_return co_await d->run(parent) ? d->job : Json();
}
Task<bool> image_properties(GtkWidget *parent, ClientPtr api, Json image, bool editable) {
    auto d = make<ImageDialog>(std::move(api), std::move(image), editable);
    bool ok = co_await d->run(parent);
    co_return ok || d->saved_;
}
Task<WizardResult> image_add_wizard(GtkWidget *parent, ClientPtr api, std::string group, std::string file) {
    auto d = make<ImageWizard>(std::move(api), group, file);
    (void)co_await d->run(parent);
    co_return d->result;
}

} // namespace sds
