// Dialogs and wizards of the driver pages.
#include "iris.h"
#include "driverpack.h"
#include "parts.h"
#include <Xm/XmAll.h>
#include <algorithm>
#include <filesystem>
#include <set>

using ui::Tone;

namespace {
std::string packageName(const Json &p) { return p.str("displayName").empty() ? p.str("infName") : p.str("displayName"); }
Options applicability() {
    return {{"Matching", tr("DriverGroupEditDialog", "Applicability.Matching.Label")}, {"All", tr("DriverGroupEditDialog", "Applicability.All.Label")}};
}
std::vector<ui::Column> packageColumns() {
    const char *s = "DriverGroupAddPackagesDialog";
    return {{tr(s, "colPackage.Text"), 40}, {tr(s, "colClass.Text"), 14}, {tr(s, "colVersion.Text"), 14}, {tr(s, "colArchitecture.Text"), 10}};
}
std::vector<ui::Row> packageRows(const std::vector<Json> &packages) {
    std::vector<ui::Row> rows;
    for (auto &p : packages) rows.push_back({p.str("id"), {packageName(p), p.str("className"), p.str("version"), p.str("architecture")}});
    std::sort(rows.begin(), rows.end(), [](auto &a, auto &b) { return lower(a.cells[0]) < lower(b.cells[0]); });
    return rows;
}
Json idsBody(const Strings &ids) { Json b; return b.set("packageIds", ids); }
std::string readOnlyPath(const std::string &group, const char *end = "") { return "api/driver-groups/" + seg(group) + end; }

// What an import did, collected from the results of its jobs.
struct Imported {
    std::vector<Json> added, duplicates, skipped;
    void read(const Json &result) {
        for (auto &[name, list] : {std::pair{"imported", &added}, {"duplicates", &duplicates}, {"skipped", &skipped}}) for (auto &i : result[name].items()) list->push_back(i);
    }
    std::string describe(bool uploaded) const {
        const char *s = "DriverAddWizard";
        std::string text;
        for (auto &[title, list] : {std::pair{"Added.Label", &added}, {"AlreadyServer.Label", &duplicates}}) {
            if (list->empty()) continue;
            text += tr(s, title) + " (" + std::to_string(list->size()) + "):\n";
            for (auto &p : *list) text += "    " + p.str("displayName") + " (" + p.str("className") + ", " + p.str("architecture") + ")\n";
            text += "\n";
        }
        if (!skipped.empty()) {
            text += trf(s, "Skipped.Label", skipped.size()) + "\n";
            for (auto &i : skipped) {
                std::string inf = i.str("inf");
                if (uploaded) inf = inf.substr(inf.find_last_of("\\/") == std::string::npos ? 0 : inf.find_last_of("\\/") + 1);
                text += "    " + inf + ": " + i.str("reason") + "\n";
            }
        }
        return trim(text);
    }
};
// Toggles of which one is set.
struct Radio {
    std::vector<Widget> buttons;
    std::function<void()> changed;
    Widget add(Widget parent, const std::string &text) {
        size_t n = buttons.size();
        buttons.push_back(ui::toggle(parent, text, n == 0, [this, n] { select(n); }, true));
        return buttons[n];
    }
    void select(size_t n) {
        for (size_t i = 0; i < buttons.size(); ++i) ui::setToggle(buttons[i], i == n);
        if (changed) changed();
    }
    size_t value() const { for (size_t i = 0; i < buttons.size(); ++i) if (ui::isSet(buttons[i])) return i; return 0; }
};
} // namespace

std::string describeFilters(const Json &filters) {
    Strings out;
    for (auto &f : filters.items()) out.push_back(describeValue("FilterType", f.str("type")) + " " + describeValue("FilterPolicy", f.str("policy")) + " " + join(f.strings("values")));
    return out.empty() ? tr("DriverGroupsPage", "None.Label") : join(out, "; ");
}

Task<bool> addDriversToGroup(ClientPtr api, std::vector<Json> packages, Strings groups) {
    const char *s = "DriverAddToGroupDialog";
    ui::Dialog d(packages.size() == 1 ? trf(s, "AddGroup.Label", packageName(packages[0])) : trf(s, "AddPackagesGroup.Label", packages.size()));
    ui::Fields f(d.body.form);
    Options o;
    for (auto &g : groups) o.emplace_back(g, g);
    f.choice("group", tr(s, "lblGroup.Text"), o, groups.empty() ? "" : groups[0]).done();
    d.body.add(f.form());
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 480;
    d.accept = [&]() -> Task<bool> {
        Strings ids;
        for (auto &p : packages) ids.push_back(p.str("id"));
        co_await api->post(readOnlyPath(f.str("group"), "/packages"), idsBody(ids));
        co_return true;
    };
    co_return co_await d.run();
}

static Task<Strings> pickPackages(std::string group, std::vector<Json> packages, std::function<Task<>(Strings)> save) {
    const char *s = "DriverGroupAddPackagesDialog";
    ui::Dialog d(trf(s, "AddPackages.Label", group), true);
    d.body.add(ui::label(d.body.form, tr(s, "TickPackagesAdd.Message"), ui::Font::Body, Tone::Muted, 90));
    ui::Table table(d.body.form, packageColumns(), true, true);
    table.setRows(packageRows(packages));
    d.body.add(table.widget, true);
    d.body.add(ui::buttonRow(d.body.form, {{tr("ImageAddWizard", "btnSelectAll.Text"), [&] { table.checkAll(true); }}, {tr("ImageAddWizard", "btnSelectNone.Text"), [&] { table.checkAll(false); }}}));
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 760;
    d.height = 540;
    Strings picked;
    d.accept = [&]() -> Task<bool> {
        picked = table.checkedKeys();
        if (picked.empty()) throw std::runtime_error(tr(s, "TickPackagesAdd.Message"));
        if (save) co_await save(picked);
        co_return true;
    };
    bool ok = co_await d.run();
    co_return ok ? picked : Strings();
}
Task<bool> addPackagesToGroup(ClientPtr api, std::string group, std::vector<Json> packages) {
    auto picked = co_await pickPackages(group, packages, [api, group](Strings ids) -> Task<> { co_await api->post(readOnlyPath(group, "/packages"), idsBody(ids)); });
    co_return !picked.empty();
}

Task<bool> newDriverGroup(ClientPtr api) {
    const char *s = "DriverGroupEditDialog";
    ui::Dialog d(tr(s, "Form.Text"), true);
    ui::Fields f(d.body.form);
    f.text("name", tr(s, "lblName.Text")).text("description", tr(s, "lblDescription.Text")).choice("applicability", tr(s, "lblApplicability.Text"), applicability(), "Matching").check("enabled", tr(s, "chkEnabled.Text"), true).done();
    d.body.add(f.form());
    d.body.add(ui::label(d.body.form, tr("DriverGroupPropertiesDialog", "tpFilters.Text") + ": " + tr("Motif", "FiltersHint"), ui::Font::Body, Tone::Muted, 80));
    FilterPanel filters(d.body.form, enums::driverFilterTypes, true);
    d.body.add(filters.form(), true);
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 700;
    d.height = 520;
    d.accept = [&]() -> Task<bool> {
        Json body;
        f.each([&](auto &k, Json v) { body.set(k, v); });
        co_await api->post("api/driver-groups", body.set("filters", filters.get()));
        co_return true;
    };
    co_return co_await d.run();
}

Task<Batch> deleteDriverGroups(ClientPtr api, std::string question, std::vector<Json> groups) {
    Batch b;
    auto chosen = [&](const std::string &name) { return std::any_of(groups.begin(), groups.end(), [&](auto &g) { return sameText(g.str("name"), name); }); };
    std::vector<Json> packages;
    Strings others; // groups that stay and would lose packages
    size_t shared = 0;
    for (auto &g : groups) {
        Json inside = co_await api->get("api/driver-groups/" + seg(g.str("name")) + "/packages");
        for (auto &p : inside.items()) {
            if (std::any_of(packages.begin(), packages.end(), [&](auto &x) { return x.str("id") == p.str("id"); })) continue;
            packages.push_back(p);
            bool elsewhere = false;
            for (auto &name : p.strings("groups")) {
                if (chosen(name)) continue;
                elsewhere = true;
                if (std::find(others.begin(), others.end(), name) == others.end()) others.push_back(name);
            }
            shared += elsewhere;
        }
    }
    ui::Dialog d("", false, ui::Kind::Warning);
    d.body.add(ui::label(d.body.form, question, ui::Font::Body, Tone::Normal, 78));
    std::string kept = tr("DriverGroupsPage", groups.size() == 1 ? "PackagesAreKept.Message" : "TheirPackagesAreKept.Message");
    std::string lost = shared ? trf("Motif", "SharedPackages", shared, others.size() > 4 ? join(Strings(others.begin(), others.begin() + 4)) + ", ..." : join(others)) : " ";
    Widget too = nullptr, note = nullptr;
    too = ui::toggle(d.body.form, trf("Motif", "AlsoPackages", packages.size()), false, [&] {
        ui::setLabel(note, ui::isSet(too) ? lost : kept, 78);
        ui::setTone(note, ui::isSet(too) ? Tone::Warn : Tone::Muted);
    });
    ui::enable(too, !packages.empty());
    d.body.add(too);
    note = d.body.add(ui::label(d.body.form, lost, ui::Font::Body, Tone::Muted, 78)); // the longer text decides the size
    d.buttons(tr("DriverGroupsPage", "btnDelete.Text"), tr("MessageBox", "Cancel.Button"));
    d.accept = [&]() -> Task<bool> {
        // The packages first: when one of them stays, so does its group, and this can be done again.
        if (ui::isSet(too)) co_await runAll(packages, b.changed, "displayName", [&](Json p) -> Task<> {
            try { co_await api->remove("api/drivers/" + seg(p.str("id"))); }
            catch (const ApiError &e) { if (e.status != 404) throw; }
        });
        co_await runAll(groups, b.changed, "name", [&](Json g) -> Task<> { co_await api->remove("api/driver-groups/" + seg(g.str("name"))); });
        co_return true;
    };
    d.show();
    ui::setLabel(note, kept, 78);
    b.ok = co_await d.run();
    co_return b;
}

Task<std::string> driverGroupProperties(ClientPtr api, Json group, bool admin) {
    const char *s = "DriverGroupPropertiesDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    std::vector<Json> packages;
    std::string problem, name = group.str("name");
    try { packages = (co_await api->get(readOnlyPath(name, "/packages"))).items(); } catch (const std::exception &e) { problem = describeError(e); }
    Strings before;
    for (auto &p : packages) before.push_back(p.str("id"));

    ui::Dialog d(trf(s, "Properties.Label", name), true);
    ui::Tabs tabs(d.body.form);
    d.body.add(tabs.widget, true);
    ui::Fields f(tabs.page(t("tpGeneral.Text")), 30);
    f.text("name", tr("DriverGroupEditDialog", "lblName.Text"), name).check("enabled", t("chkEnabled.Text"), group.flag("enabled")).text("description", t("lblDescriptionCaption.Text"), group.str("description"));
    f.choice("applicability", t("lblApplicabilityCaption.Text"), applicability(), group.str("applicability")).info(t("lblPackagesCaption.Text"), std::to_string(group.num("packageCount")));
    f.info(t("lblCreatedCaption.Text"), formatDate(group.str("createdUtc"), true)).info(t("lblIdCaption.Text"), group.str("id")).done();
    attachPage(f.form());
    ui::Box filterPage(tabs.page(t("tpFilters.Text")), true, 6, 8);
    filterPage.add(ui::label(filterPage.form, tr("Motif", "FiltersHint"), ui::Font::Body, Tone::Muted, 90));
    FilterPanel filters(filterPage.form, enums::driverFilterTypes, admin);
    filters.set(group["filters"]);
    filterPage.add(filters.form(), true);
    filterPage.done();
    ui::Box packagePage(tabs.page(t("tpPackages.Text")), true, 6, 8);
    Widget intro = packagePage.add(ui::label(packagePage.form, " ", ui::Font::Body, Tone::Normal, 90));
    ui::Table table(packagePage.form, packageColumns(), true);
    packagePage.add(table.widget, true);
    auto show = [&] {
        table.setRows(packageRows(packages));
        ui::setLabel(intro, problem.empty() ? trf(s, "PackagesInGroup.Message", packages.size()) : trf(s, "PackagesCouldNotRead.Message", problem), 90);
        if (!problem.empty()) ui::setTone(intro, Tone::Bad);
    };
    if (admin && problem.empty())
        packagePage.add(ui::buttonRow(packagePage.form, {{t("btnAddPackage.Text"), [&] {
            ui::start([&]() -> Task<> {
                Json all = co_await api->get("api/drivers");
                std::vector<Json> others;
                for (auto &p : all.items()) if (std::none_of(packages.begin(), packages.end(), [&](auto &x) { return x.str("id") == p.str("id"); })) others.push_back(p);
                if (others.empty()) throw std::runtime_error(t(all.size() ? "EveryPackageInGroup.Message" : "NoDriverPackages.Message"));
                for (auto &id : co_await pickPackages(name, others, {})) for (auto &p : others) if (p.str("id") == id) packages.push_back(p);
                show();
            });
        }}, {t("btnRemovePackage.Text"), [&] {
            auto keys = table.selected();
            std::erase_if(packages, [&](auto &p) { return std::find(keys.begin(), keys.end(), p.str("id")) != keys.end(); });
            table.select({});
            show();
        }}}));
    packagePage.done();
    show();
    jsonPage(tabs, group);
    if (!admin) {
        for (const char *k : {"name", "description"}) XtVaSetValues(f.input(k), XmNeditable, False, nullptr);
        for (const char *k : {"enabled", "applicability"}) f.setEnabled(k, false);
    }
    auto saved = std::make_shared<bool>(false);
    auto collect = [&] { Json b; f.each([&](auto &k, Json v) { b.set(k, v); }); return b.set("filters", filters.get()); };
    std::string old = collect().dump();
    applyButtons(d, admin, saved, [&]() -> Task<> {
        if (f.str("name").empty()) throw std::runtime_error(t("EnterNameDriverGroup.Message"));
        Json body = collect();
        if (std::string now = body.dump(); now != old) {
            Json made = co_await api->put(readOnlyPath(name), body);
            name = made.str("name").empty() ? f.str("name") : made.str("name");
            old = now;
            *saved = true;
        }
        Strings added, removed;
        for (auto &p : packages) if (std::find(before.begin(), before.end(), p.str("id")) == before.end()) added.push_back(p.str("id"));
        for (auto &id : before) if (std::none_of(packages.begin(), packages.end(), [&](auto &p) { return p.str("id") == id; })) removed.push_back(id);
        if (!added.empty()) { co_await api->post(readOnlyPath(name, "/packages"), idsBody(added)); before.insert(before.end(), added.begin(), added.end()); *saved = true; }
        if (!removed.empty()) { co_await api->post(readOnlyPath(name, "/packages/remove"), idsBody(removed)); for (auto &id : removed) std::erase(before, id); }
    });
    d.width = 780;
    d.height = 560;
    co_await d.run();
    co_return *saved ? name : std::string();
}

Task<bool> driverPackageProperties(ClientPtr api, Json package, bool admin) {
    const char *s = "DriverPackagePropertiesDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    std::string id = package.str("id"), problem;
    Json groups;
    try { groups = co_await api->get("api/driver-groups"); } catch (const std::exception &e) { problem = describeError(e); }
    auto yes = [&](bool b) { return t(b ? "Yes.Label" : "No.Label"); };

    ui::Dialog d(trf(s, "Properties.Label", packageName(package)), true);
    ui::Tabs tabs(d.body.form);
    d.body.add(tabs.widget, true);
    ui::Fields f(tabs.page(t("tpGeneral.Text")), 26);
    f.text("displayName", tr("DriverGroupEditDialog", "lblName.Text"), package.str("displayName")).check("enabled", t("chkEnabled.Text"), package.flag("enabled"));
    for (auto &[label, value] : {std::pair{"lblProviderCaption.Text", "provider"}, {"lblClassCaption.Text", "className"}, {"lblClassGuidCaption.Text", "classGuid"}, {"lblVersionCaption.Text", "version"}, {"lblDateCaption.Text", "driverDate"}, {"lblArchitectureCaption.Text", "architecture"}})
        f.info(t(label), package.str(value));
    f.info(t("lblSignedCaption.Text"), yes(package.flag("signed")), package.flag("signed") ? Tone::Normal : Tone::Warn).info(t("lblBootCriticalCaption.Text"), yes(package.flag("bootCritical")));
    f.info(t("lblSizeCaption.Text"), formatBytes(package.num("sizeBytes"))).info(t("lblImportedCaption.Text"), formatDate(package.str("importedUtc"), true)).info(t("lblIdCaption.Text"), id);
    f.info(t("lblInfCaption.Text"), package.str("folderName").empty() ? package.str("infName") : package.str("folderName") + "\\" + package.str("infName")).info(t("lblCatalogCaption.Text"), package.str("catalogFile")).info(t("lblLocationCaption.Text"), package.str("uncPath")).done();
    attachPage(f.form());

    ui::Box drivers(tabs.page(t("tpDrivers.Text")), true, 6, 8);
    auto &hardware = package["hardwareIds"].items();
    drivers.add(ui::label(drivers.form, trf(s, "HardwareIDsPackageInstallsDrivers.Message", hardware.size())));
    ui::Table ids(drivers.form, {{t("colHardwareId.Text"), 40}, {t("colHardwareDescription.Text"), 40}}, true);
    std::vector<ui::Row> rows;
    for (size_t i = 0; i < hardware.size(); ++i) rows.push_back({std::to_string(i), {hardware[i].str("hardwareId"), hardware[i].str("description")}});
    ids.setRows(std::move(rows));
    drivers.add(ids.widget, true);
    drivers.done();

    Strings before = package.strings("groups"), now = before;
    auto contains = [](const Strings &list, const std::string &n) { return std::any_of(list.begin(), list.end(), [&](auto &x) { return sameText(x, n); }); };
    ui::Box groupPage(tabs.page(t("tpGroups.Text")), true, 6, 8);
    groupPage.add(ui::label(groupPage.form, problem.empty() ? t("lblGroupsIntro.Text") : trf(s, "DriverGroupsCouldNotRead.Message", problem), ui::Font::Body, problem.empty() ? Tone::Normal : Tone::Bad, 90));
    ui::Table member(groupPage.form, {{t("colGroup.Text"), 30}, {t("colGroupDescription.Text"), 46}}, true);
    groupPage.add(member.widget, true);
    ui::Combo other;
    auto show = [&] {
        std::vector<ui::Row> r;
        Options free;
        for (auto &n : now) {
            std::string description;
            for (auto &g : groups.items()) if (sameText(g.str("name"), n)) description = g.str("description");
            r.push_back({n, {n, description}});
        }
        for (auto &g : groups.items()) if (!contains(now, g.str("name"))) free.emplace_back(g.str("name"), g.str("name"));
        member.setRows(std::move(r), tr("DriverGroupsPage", "None.Label"));
        if (other.widget) other.setOptions(free, free.empty() ? "" : free[0].first);
    };
    if (admin && problem.empty()) {
        ui::Box row = ui::Box::row(groupPage.form);
        other = ui::Combo(row.form, {}, "");
        row.add(other.widget, true);
        row.add(ui::button(row.form, t("btnAddGroup.Text"), [&] { if (auto v = other.value(); !v.empty()) { now.push_back(v); show(); } }));
        row.add(ui::button(row.form, t("btnRemoveGroup.Text"), [&] { for (auto &k : member.selected()) std::erase(now, k); member.select({}); show(); }));
        row.done();
        groupPage.add(row.form);
    }
    groupPage.done();
    show();
    jsonPage(tabs, package);
    if (!admin) { XtVaSetValues(f.input("displayName"), XmNeditable, False, nullptr); f.setEnabled("enabled", false); }

    auto saved = std::make_shared<bool>(false);
    applyButtons(d, admin, saved, [&]() -> Task<> {
        std::string name = f.str("displayName");
        if (name.empty()) throw std::runtime_error(t("EnterNameDriverPackage.Message"));
        Json body;
        if (name != package.str("displayName")) body.set("displayName", name);
        if (f.checked("enabled") != package.flag("enabled")) body.set("enabled", f.checked("enabled"));
        if (!body.isNull()) {
            co_await api->patch("api/drivers/" + seg(id), body);
            package.set("displayName", name).set("enabled", f.checked("enabled"));
            *saved = true;
        }
        for (auto &n : Strings(now)) if (!contains(before, n)) { co_await api->post(readOnlyPath(n, "/packages"), idsBody({id})); before.push_back(n); *saved = true; }
        for (auto &n : Strings(before)) if (!contains(now, n)) { co_await api->post(readOnlyPath(n, "/packages/remove"), idsBody({id})); std::erase(before, n); *saved = true; }
    });
    d.width = 740;
    d.height = 620;
    co_await d.run();
    co_return *saved;
}

// ---------------------------------------------------------------- Add drivers
Task<WizardResult> addDriversWizard(ClientPtr api) {
    const char *s = "DriverAddWizard";
    auto t = [s](const char *key) { return tr(s, key); };
    enum { Welcome, Source, Groups, Settings, Review, Run, Done };
    WizardResult result;
    Wizard w(t("Form.Text"));
    w.runPage = Run;
    w.donePage = Done;
    ui::Box &welcome = w.page(t("lblWelcomeTitle.Text"));
    welcome.add(ui::label(welcome.form, t("lblWelcome.Text"), ui::Font::Body, Tone::Normal, 95));
    welcome.add(ui::label(welcome.form, t("lblWelcomeNext.Text")));

    ui::Box &source = w.page(t("DriverLocation.Label"), t("ChooseWhereDriversAre.Message"));
    source.add(ui::label(source.form, t("lblSourceIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    Radio from;
    source.add(from.add(source.form, t("rbLocalSource.Text")));
    SourcePicker picker(source.form, api, "*.zip", t("srcSource.LocalCaption"));
    source.add(picker.form());
    source.add(from.add(source.form, t("rbServerSource.Text")));
    source.add(ui::label(source.form, t("lblServerPath.Text"), ui::Font::Body, Tone::Normal, 95));
    Widget serverPath = source.add(ui::textField(source.form));
    from.changed = [&] { ui::enable(picker.form(), from.value() == 0); ui::enable(serverPath, from.value() == 1); };
    from.select(0);

    ui::Box &groupPage = w.page(t("DriverGroups.Label"), t("ChooseWhichDriverGroupsGive.Message"));
    groupPage.add(ui::label(groupPage.form, t("lblGroupsIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    Radio which;
    groupPage.add(which.add(groupPage.form, t("rbExistingGroups.Text")));
    ui::Table list(groupPage.form, {{tr("DriverPackagePropertiesDialog", "colGroup.Text"), 60}}, false, true);
    list.setVisibleRows(6);
    groupPage.add(list.widget, true);
    groupPage.add(which.add(groupPage.form, t("rbNewGroup.Text")));
    ui::Fields fresh(groupPage.form);
    fresh.text("name", t("lblGroupName.Text")).text("description", t("lblGroupDescription.Text")).done();
    groupPage.add(fresh.form());
    groupPage.add(which.add(groupPage.form, t("rbNoGroup.Text")));
    groupPage.add(ui::label(groupPage.form, t("lblNoGroupNote.Text"), ui::Font::Body, Tone::Muted, 95));
    which.changed = [&] { ui::enable(list.widget, which.value() == 0); ui::enable(fresh.form(), which.value() == 1); };
    which.select(0);

    ui::Box &settings = w.page(t("DriverSettings.Label"), t("ChooseWhichDriversAddWhether.Message"));
    settings.add(ui::label(settings.form, t("lblSettingsIntro.Text"), ui::Font::Bold));
    Radio some;
    settings.add(some.add(settings.form, t("rbAllArchitectures.Text")));
    settings.add(some.add(settings.form, t("rbSomeArchitectures.Text")));
    std::vector<std::pair<std::string, Widget>> architectures;
    for (auto &[value, key] : {std::pair{"amd64", "chkAmd64.Text"}, {"arm64", "chkArm64.Text"}, {"x86", "chkX86.Text"}}) architectures.emplace_back(value, settings.add(ui::toggle(settings.form, t(key), std::string(value) == "amd64")));
    some.changed = [&] { for (auto &a : architectures) ui::enable(a.second, some.value() == 1); };
    some.select(0);
    settings.add(ui::label(settings.form, t("lblEnabled.Text"), ui::Font::Bold));
    Widget enabled = settings.add(ui::toggle(settings.form, t("chkEnabled.Text"), true));
    settings.add(ui::label(settings.form, t("lblEnabledNote.Text"), ui::Font::Body, Tone::Muted, 95));

    ui::Box &review = w.page(t("ReadyAddDrivers.Label"), t("ReviewYourChoices.Message"));
    review.add(ui::label(review.form, t("lblReview.Text")));
    Widget summary = ui::textArea(review.form, "", 14, false, false);
    review.add(XtParent(summary), true);
    ui::Box &running = w.page(t("AddingDrivers.Label"), t("ServerAddingDriversDriverStore.Message"));
    w.runPageWidgets(running, t("lblRunNote.Text"));
    ui::Box &done = w.page(t("lblDoneTitle.Text"));
    Widget outcome = done.add(ui::label(done.form, " ", ui::Font::Body, Tone::Normal, 95));
    Widget details = ui::textArea(done.form, "", 10, false, false);
    done.add(XtParent(details), true);
    done.add(ui::label(done.form, t("lblDoneNext.Text")));

    SourcePicker::Source chosen;
    Json groups;
    std::string createdGroup;
    auto local = [&] { return from.value() == 0; };
    auto path = [&] { std::string p = trim(ui::textOf(serverPath)); if (p.size() > 1 && p.front() == '"' && p.back() == '"') p = trim(p.substr(1, p.size() - 2)); return p; };
    auto targets = [&] { return which.value() == 0 ? list.checkedKeys() : which.value() == 1 ? Strings{fresh.str("name")} : Strings{}; };
    auto picked = [&] { Strings out; for (auto &a : architectures) if (ui::isSet(a.second)) out.push_back(a.first); return out; };
    w.nextText = [&](int page) { return page == Review ? t("Add.Label") : std::string(); };
    w.next = [&](int page) -> Task<int> {
        if (page == Welcome) co_return Source;
        if (page == Source) {
            if (local()) {
                if (picker.localFile().empty()) throw std::runtime_error(t("ChooseZIPFileContainsDrivers.Message"));
                if (!lower(picker.localFile()).ends_with(".zip")) throw std::runtime_error(t("OnlyZIPFileCanSent.Message"));
                bool cancelled = false;
                try { chosen = co_await picker.resolve(); } catch (const Cancelled &) { cancelled = true; }
                if (cancelled) throw std::runtime_error(t("UploadWasCancelledServerTook.Message"));
            } else {
                if (path().empty()) throw std::runtime_error(t("EnterPathDriversServer.Message"));
                chosen = {path(), ""};
            }
            auto ticked = list.checkedKeys();
            groups = co_await api->get("api/driver-groups");
            std::vector<ui::Row> rows;
            for (auto &g : groups.items()) {
                std::string n = g.str("name");
                rows.push_back({n, {g.flag("enabled") ? n : trf(s, "Disabled.Label", n)}, Tone::Normal, std::find(ticked.begin(), ticked.end(), n) != ticked.end()});
            }
            list.setRows(std::move(rows));
            ui::enable(which.buttons[0], groups.size() > 0);
            if (!groups.size() && which.value() == 0) which.select(1);
            co_return Groups;
        }
        if (page == Groups) {
            if (which.value() == 0 && list.checkedKeys().empty()) throw std::runtime_error(t("SelectLeastOneDriverGroup.Message"));
            if (which.value() == 1) {
                std::string name = fresh.str("name");
                if (name.empty()) throw std::runtime_error(t("EnterNameGroup.Message"));
                for (auto &g : groups.items()) if (sameText(g.str("name"), name) && !sameText(createdGroup, name)) throw std::runtime_error(trf(s, "GroupAlreadyExistsSelectList.Message", name));
            }
            co_return Settings;
        }
        if (page == Settings) {
            if (some.value() == 1 && picked().empty()) throw std::runtime_error(t("SelectLeastOneArchitecture.Message"));
            auto to = targets();
            std::string text = (local() ? trf(s, "FileComputer.Label", picker.localFile()) : trf(s, "PathServer.Label", path())) + "\n\n";
            if (to.empty()) text += t("DriverGroupsNoneComputersDo.Message") + "\n";
            else if (which.value() == 1) {
                text += trf(s, "DriverGroup.Label", to[0], sameText(createdGroup, to[0]) ? "" : t("New.Label")) + "\n";
                if (!fresh.str("description").empty()) text += trf(s, "Description.Label", fresh.str("description")) + "\n";
            } else {
                text += t(to.size() == 1 ? "DriverGroup2.Label" : "DriverGroups2.Label") + "\n";
                for (auto &n : to) text += "    " + n + "\n";
            }
            text += "\n" + trf(s, "Architectures.Label", some.value() == 0 ? t("AllDriversSupport.Label") : join(picked())) + "\n" + trf(s, "Enabled.Label", t(ui::isSet(enabled) ? "Yes.Label" : "No.Label"));
            ui::setText(summary, text);
            co_return Review;
        }
        auto to = targets();
        if (which.value() == 1 && !sameText(createdGroup, to[0])) {
            Json g;
            g.set("name", to[0]).set("description", fresh.value("description")).set("enabled", true).set("applicability", "Matching").set("filters", Json::array());
            co_await api->post("api/driver-groups", g);
            createdGroup = to[0];
            result.groupsCreated = true;
        }
        Json body;
        body.set("sourcePath", Json::orNull(chosen.path)).set("architectures", some.value() == 0 ? Json() : Json(picked())).set("driverGroups", to).set("enabled", ui::isSet(enabled));
        result.job = co_await api->post("api/drivers/import" + query({{"uploadId", chosen.uploadId}}), body);
        picker.keep();
        w.follow(api, &result.job, [&, to] {
            const Json &job = result.job;
            Json r = jobResult(job);
            Imported i;
            i.read(r);
            std::string text;
            bool good = false;
            if (job.str("status") != "Succeeded") text = trf(s, "ServerStoppedAddingDrivers.Message", job.str("error").empty() ? t("ServerGaveNoReason.Message") : job.str("error"));
            else if (r.isNull()) { good = true; text = t("ServerFinishedAddingDrivers.Message"); }
            else if (i.added.empty() && i.duplicates.empty()) text = t(i.skipped.empty() ? "NoDriversWereFoundLocation.Message" : "NoDriversWereAddedList.Message");
            else {
                good = true;
                text = i.added.empty() ? t("ServerAlreadyHadTheseDriver.Message") : i.added.size() == 1 ? t("1DriverPackageWasAdded.Message") : trf(s, "DriverPackagesWereAdded.Message", i.added.size());
                text += to.empty() ? t("GiveNewPackagesComputersAdd.Message") : trf(s, i.added.size() + i.duplicates.size() == 1 ? "ItIsIn.Message" : "TheyAre.Message", join(to));
                if (!ui::isSet(enabled) && !i.added.empty()) text += t("NewPackagesAreDisabledEnable.Message");
                if (!i.skipped.empty()) text += t("SomeFilesWereSkippedList.Message");
            }
            ui::setTone(outcome, good ? Tone::Normal : Tone::Bad);
            ui::setLabel(outcome, text, 95);
            ui::setText(details, i.describe(local()));
        });
        co_return Run;
    };
    co_await w.run();
    result.ok = !result.job.isNull() || result.groupsCreated;
    co_return result;
}

// ---------------------------------------------------------------- Driver packs
Task<WizardResult> driverPackWizard(ClientPtr api) {
    const char *s = "DriverPackWizard";
    auto t = [s](const char *key) { return tr(s, key); };
    enum { Welcome, Source, Model, Drivers, Review, Run, Done };
    WizardResult result;
    Wizard w(t("Form.Text"));
    w.runPage = Run;
    w.donePage = Done;
    ui::Box &welcome = w.page(t("lblWelcomeTitle.Text"));
    welcome.add(ui::label(welcome.form, t("lblWelcome.Text"), ui::Font::Body, Tone::Normal, 95));
    welcome.add(ui::label(welcome.form, t("lblWelcomeNext.Text")));

    ui::Box &source = w.page(t("PackSource.Label"), t("ChooseWherePackIs.Message"));
    source.add(ui::label(source.form, t("lblSourceIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    Radio from;
    source.add(from.add(source.form, t("rbFile.Text")));
    source.add(ui::label(source.form, t("lblFile.Text")));
    Widget file = nullptr;
    Widget fileRow = source.add(ui::fileRow(source.form, &file, t("btnBrowse.Text"), [&] {
        ui::start([&]() -> Task<> { std::string p = co_await ui::openFile(t("PackSource.Label"), "*.dtdrvpak"); if (!p.empty()) ui::setText(file, p); });
    }));
    source.add(from.add(source.form, t("rbCatalog.Text")));
    ui::Fields catalogFields(source.form);
    catalogFields.choice("maker", t("lblMaker.Text"), {{"Dell", "Dell"}, {"HP", "HP"}, {"Lenovo", "Lenovo"}}, "Dell").done();
    source.add(catalogFields.form());
    source.add(ui::label(source.form, t("lblCatalogNote.Text"), ui::Font::Body, Tone::Muted, 95));
    from.changed = [&] { ui::enable(fileRow, from.value() == 0); ui::enable(catalogFields.form(), from.value() == 1); };
    from.select(0);

    ui::Box &modelPage = w.page(t("ComputerModel.Label"), t("ChooseModelPack.Message"));
    modelPage.add(ui::label(modelPage.form, t("lblModelIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    modelPage.add(ui::label(modelPage.form, t("SearchModel.Message")));
    Widget search = modelPage.add(ui::textField(modelPage.form));
    ui::Table models(modelPage.form, {{t("colModel.Text"), 40}, {t("colSystem.Text"), 28}, {t("colSize.Text"), 10, true}});
    modelPage.add(models.widget, true);
    Widget modelNote = modelPage.add(ui::label(modelPage.form, " ", ui::Font::Body, Tone::Muted, 95));

    ui::Box &drivers = w.page(t("Drivers.Label"), t("ChooseDriversAdd.Message"));
    Widget driversIntro = drivers.add(ui::label(drivers.form, " ", ui::Font::Body, Tone::Normal, 95));
    ui::Table items(drivers.form, {{t("Computers.Label") + " / " + t("Category.Label"), 60}, {"INF", 8, true}}, false, true);
    drivers.add(items.widget, true);
    drivers.add(ui::buttonRow(drivers.form, {{tr("ImageAddWizard", "btnSelectAll.Text"), [&] { items.checkAll(true); }}, {tr("ImageAddWizard", "btnSelectNone.Text"), [&] { items.checkAll(false); }}}));
    Widget x86 = drivers.add(ui::toggle(drivers.form, t("chkX86.Text"), false)), enabled = drivers.add(ui::toggle(drivers.form, t("chkEnabled.Text"), true));

    ui::Box &review = w.page(t("ReadyAddDrivers.Label"), t("ReviewYourChoices.Message"));
    review.add(ui::label(review.form, t("lblReview.Text")));
    Widget summary = ui::textArea(review.form, "", 14, false, false);
    review.add(XtParent(summary), true);
    ui::Box &running = w.page(t("AddingDrivers.Label"), t("DriversAreAdded.Message"));
    w.runPageWidgets(running, t("KeepOpen.Message") + "\n ");
    ui::Box &done = w.page(t("lblDoneTitle.Text"));
    Widget outcome = done.add(ui::label(done.form, " ", ui::Font::Body, Tone::Normal, 95));
    Widget details = ui::textArea(done.form, "", 10, false, false);
    done.add(XtParent(details), true);
    done.add(ui::label(done.form, t("lblDoneNext.Text")));

    static std::map<std::string, std::vector<CatalogPack>> catalogs; // of this run
    const std::vector<CatalogPack> *catalog = nullptr;
    std::unique_ptr<TemporaryFolder> folder;
    DriverPackContent content;
    std::string contentKey;
    std::vector<Json> groups;
    CancelFlag sending;
    auto fillModels = [&] {
        if (!catalog) return;
        Strings words = splitList(lower(ui::textOf(search)), " ");
        std::vector<ui::Row> rows;
        for (size_t i = 0; i < catalog->size(); ++i) {
            const auto &p = (*catalog)[i];
            std::string all = lower(p.model + " " + p.system + " " + p.ids);
            if (std::all_of(words.begin(), words.end(), [&](auto &x) { return all.find(x) != std::string::npos; }))
                rows.push_back({std::to_string(i), {p.model, p.system, p.size > 0 ? formatBytes(p.size) : ""}, Tone::Normal, false, {{2, double(p.size)}}});
        }
        models.setRows(std::move(rows));
    };
    auto searches = std::make_shared<int>(0);
    ui::on(search, XmNvalueChangedCallback, [&, searches](XtPointer) {
        int n = ++*searches;
        runLater(250, [&, searches, n, gone = w.dialog.gone()] { if (!*gone && *searches == n) fillModels(); });
    });
    models.onActivate = [&] { w.dialog.press(); };
    auto checked = [&] { std::vector<DriverPackItem> out; for (auto &k : items.checkedKeys()) out.push_back(content.items[size_t(atoi(k.c_str()))]); return out; };
    auto findGroup = [&](const std::string &name) { for (auto &g : groups) if (sameText(g.str("name"), name)) return g.str("name"); return std::string(); };
    auto use = [&](DriverPackContent c, const std::string &key, bool only32) {
        content = std::move(c);
        contentKey = key;
        ui::setToggle(x86, only32);
        ui::setLabel(driversIntro, from.value() == 0 ? trf(s, "SelectComputers.Message", content.name) : trf(s, "SelectCategories.Message", content.items[0].target->groupName), 95);
        std::vector<ui::Row> rows;
        for (size_t i = 0; i < content.items.size(); ++i) rows.push_back({std::to_string(i), {content.items[i].name, std::to_string(content.items[i].infFiles.size())}, Tone::Normal, true, {{1, double(content.items[i].infFiles.size())}}});
        items.setRows(std::move(rows));
        items.checkAll(true);
    };
    auto cancelled = [&](bool finished) { if (!finished) throw std::runtime_error(t("Cancelled.Message")); };

    // Closing the wizard while the drivers are sent stops that.
    w.dialog.mayClose = [&] {
        if (!sending) return true;
        *sending = true;
        ui::enable(w.dialog.cancel, false);
        return false;
    };
    // Sends the drivers in one archive for each set of groups, then follows the jobs.
    auto send = [&](std::vector<DriverBatch> batches, bool with32, bool enable) -> Task<> {
        auto gone = w.dialog.gone();
        std::string failure;
        Strings usedGroups;
        auto stage = [&](const char *key, size_t i, int percent) { w.setProgress(trf(s, key, percent) + (batches.size() > 1 ? "\n" + trf(s, "PartOf.Label", i + 1, batches.size()) : "\n "), percent); };
        // Shows how far a step is, until the flag that it returns is set.
        auto watch = [&](const char *key, size_t i, Progress progress) {
            auto over = std::make_shared<bool>(false);
            spawn([&stage, key, i, progress, over]() -> Task<> { // the frame of send() outlives this: over is set first
                auto finished = over;
                while (!*finished) { stage(key, i, std::max(0, int(*progress))); co_await delay(300); }
            });
            return over;
        };
        std::string pendingUpload;
        w.setNote(t("KeepOpen.Message") + "\n ");
        try {
            for (size_t i = 0; i < batches.size(); ++i) {
                TemporaryFolder part;
                std::string zip = part.path + "/drivers.zip", root = content.root;
                Strings files = batches[i].infFiles;
                CancelFlag cancel = sending;
                std::exception_ptr error;
                auto progress = std::make_shared<std::atomic<int>>(0);
                auto over = watch("Packing.Label", i, progress);
                try { co_await background([=] { packDrivers(root, files, zip, progress, cancel); return true; }); } catch (...) { error = std::current_exception(); }
                *over = true;
                if (error) std::rethrow_exception(error);
                progress = std::make_shared<std::atomic<int>>(0);
                over = watch("Sending.Label", i, progress);
                Json uploaded;
                try { uploaded = co_await api->upload(zip, progress, cancel); } catch (...) { error = std::current_exception(); }
                *over = true;
                if (error) std::rethrow_exception(error);
                pendingUpload = uploaded.str("uploadId");
                Strings names;
                for (auto &target : batches[i].targets) {
                    std::string name = findGroup(target->groupName);
                    if (name.empty()) {
                        Json made = co_await api->post("api/driver-groups", target->group(trf(s, "GroupDescription.Message", content.name)));
                        groups.push_back(made);
                        result.groupsCreated = true;
                        name = made.str("name").empty() ? target->groupName : made.str("name");
                    }
                    names.push_back(name);
                }
                Json body;
                body.set("sourcePath", Json()).set("architectures", with32 ? Strings{"amd64", "arm64", "x86"} : Strings{"amd64", "arm64"}).set("driverGroups", names).set("enabled", enable);
                result.jobs.push_back(co_await api->post("api/drivers/import" + query({{"uploadId", pendingUpload}}), body));
                pendingUpload.clear();
                for (auto &n : names) if (std::find(usedGroups.begin(), usedGroups.end(), n) == usedGroups.end()) usedGroups.push_back(n);
            }
        } catch (const Cancelled &) { failure = t("Cancelled.Message"); }
        catch (const std::exception &e) { failure = describeError(e); }
        if (!pendingUpload.empty()) try { co_await api->remove("api/uploads/" + seg(pendingUpload), true); } catch (const std::exception &) {}
        sending = nullptr;
        if (*gone) co_return;
        w.setNote(t("lblRunNote.Text")); // the server goes on by itself
        ui::enable(w.dialog.cancel, true);
        ui::setLabel(w.dialog.cancel, tr("ImageAddWizard", "Close.Label"));
        while (std::any_of(result.jobs.begin(), result.jobs.end(), [](auto &j) { return !jobFinished(j); })) {
            int64_t sum = 0;
            std::string now;
            for (auto &j : result.jobs) {
                sum += jobFinished(j) ? 100 : j.num("progress");
                if (now.empty() && !jobFinished(j)) now = j.str("stage").empty() ? describeValue("JobStatus", j.str("status")) : j.str("stage");
            }
            int percent = int(sum / int64_t(result.jobs.size()));
            w.setProgress(trf(s, "ServerAdding.Label", now, percent) + "\n ", percent);
            co_await delay(1000);
            if (*gone) co_return;
            for (size_t i = 0; i < result.jobs.size(); ++i) {
                if (jobFinished(result.jobs[i])) continue;
                std::string problem;
                Json latest;
                try { latest = co_await api->get("api/jobs/" + seg(result.jobs[i].str("id"))); } catch (const std::exception &e) { problem = describeError(e); }
                if (*gone) co_return;
                if (!latest.isNull()) result.jobs[i] = latest;
                w.dialog.setStatus(problem, Tone::Bad);
            }
        }
        Imported all;
        Strings lines;
        if (!failure.empty()) lines.push_back(failure);
        for (auto &j : result.jobs) {
            if (j.str("status") != "Succeeded") lines.push_back(trf(s, "ServerStoppedAddingDrivers.Message", j.str("error").empty() ? describeValue("JobStatus", j.str("status")) : j.str("error")));
            else all.read(jobResult(j));
        }
        bool any = !all.added.empty() || !all.duplicates.empty(), good = lines.empty() && any;
        std::string text = any ? trf(s, "DriversAdded.Message", all.added.size(), all.duplicates.size()) : t("NoDriversWereAdded.Message");
        if (any && !usedGroups.empty()) text += " " + trf(s, "GroupsUsed.Message", usedGroups.size() > 4 ? std::to_string(usedGroups.size()) : join(usedGroups));
        if (!enable && !all.added.empty()) text += " " + t("NewPackagesAreDisabled.Message");
        if (!all.skipped.empty()) text += " " + t("SomeFilesWereSkipped.Message");
        lines.push_back(text);
        ui::setTone(outcome, good ? Tone::Normal : Tone::Bad);
        ui::setLabel(outcome, join(lines, "\n"), 95);
        ui::setText(details, all.describe(true));
        w.go(Done);
    };

    w.nextText = [&](int page) { return page == Review ? t("Add.Label") : std::string(); };
    w.next = [&](int page) -> Task<int> {
        if (page == Welcome) co_return Source;
        if (page == Source && from.value() == 0) {
            std::string path = trim(ui::textOf(file));
            if (path.empty()) throw std::runtime_error(t("ChoosePackFile.Message"));
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec)) throw std::runtime_error(trf(s, "FileDoesNotExist.Message", path));
            std::string key = path + "|" + std::to_string(std::filesystem::last_write_time(path, ec).time_since_epoch().count()) + "|" + std::to_string(std::filesystem::file_size(path, ec));
            if (key != contentKey) {
                contentKey.clear();
                folder = std::make_unique<TemporaryFolder>();
                auto read = std::make_shared<DriverPackContent>();
                std::string name = std::filesystem::path(path).filename().string(), to = folder->path + "/p";
                cancelled(co_await transfer(t("Unpacking.Label"), trf(s, "UnpackingFile.Message", name), [=](Progress p, CancelFlag c) { unpackDrivers(path, to, "", p, c); *read = readDriverPack(to, name); }));
                use(*read, key, false);
            }
            co_return Drivers;
        }
        if (page == Source) {
            std::string maker = catalogFields.str("maker");
            if (!catalogs.count(maker)) {
                auto read = std::make_shared<std::vector<CatalogPack>>();
                cancelled(co_await transfer(t("Downloading.Label"), trf(s, "DownloadingCatalog.Message", maker), [=](Progress p, CancelFlag c) { *read = loadCatalog(maker, p, c); }));
                catalogs[maker] = *read;
            }
            if (catalog != &catalogs[maker]) {
                catalog = &catalogs[maker];
                ui::setText(search, "");
                models.select({});
                fillModels();
            }
            ui::setLabel(modelNote, maker == "Lenovo" ? tr("Motif", "LenovoNote") : " ", 95);
            co_return Model;
        }
        if (page == Model) {
            if (models.current().empty()) throw std::runtime_error(t("SelectModel.Message"));
            CatalogPack pack = (*catalog)[size_t(atoi(models.current().c_str()))];
            std::string key = pack.url + "|" + pack.model;
            if (key != contentKey) {
                contentKey.clear();
                folder = std::make_unique<TemporaryFolder>();
                std::string base = pack.url.substr(pack.url.rfind('/') + 1);
                base = base.substr(0, base.find_first_of("?#"));
                std::string archive = folder->path + "/" + (base.empty() || base[0] == '.' ? "pack" : base), to = folder->path + "/p";
                auto read = std::make_shared<DriverPackContent>();
                std::string group = DriverTarget(pack.maker, pack.model).groupName;
                cancelled(co_await transfer(t("Downloading.Label"), trf(s, "DownloadingPack.Message", group, pack.size > 0 ? " (" + formatBytes(pack.size) + ")" : ""), [=](Progress p, CancelFlag c) { downloadPublic(pack.url, archive, pack.sha256, pack.md5, p, c); }));
                cancelled(co_await transfer(t("Unpacking.Label"), trf(s, "UnpackingFile.Message", base), [=](Progress p, CancelFlag c) {
                    unpackDrivers(archive, to, pack.maker, p, c);
                    std::filesystem::remove(archive);
                    *read = readDriverFolder(to, pack);
                }));
                use(*read, key, pack.only32Bit);
            }
            co_return Drivers;
        }
        auto chosen = checked();
        if (page == Drivers) {
            if (chosen.empty()) throw std::runtime_error(t("SelectLeastOneItem.Message"));
            groups = (co_await api->get("api/driver-groups")).items();
            std::vector<TargetPtr> targets;
            bool loose = false, created = false, noModel = false;
            size_t count = 0;
            for (auto &i : chosen) {
                if (!i.target) loose = true;
                else if (std::find(targets.begin(), targets.end(), i.target) == targets.end()) targets.push_back(i.target);
            }
            for (auto &b : createBatches(chosen)) count += b.infFiles.size();
            std::string text = from.value() == 0 ? trf(s, "PackFile.Label", trim(ui::textOf(file))) : trf(s, "PackOf.Label", chosen[0].target->groupName, (*catalog)[size_t(atoi(models.current().c_str()))].system);
            text += "\n" + trf(s, "DriverCount.Label", count) + "\n" + trf(s, "Architectures.Label", ui::isSet(x86) ? "x64, ARM64, x86" : "x64, ARM64") + "\n" + trf(s, "Enabled.Label", t(ui::isSet(enabled) ? "Yes.Label" : "No.Label")) + "\n\n";
            if (!targets.empty()) {
                text += t("DriverGroups.Label") + "\n";
                for (auto &x : targets) {
                    bool fresh = findGroup(x->groupName).empty();
                    created = created || fresh;
                    noModel = noModel || (fresh && x->models.empty());
                    text += "    " + x->groupName + (fresh ? t("New.Label") : "") + "\n";
                }
                text += "\n";
            }
            if (created) text += t("GroupsOnlyApply.Message") + "\n";
            if (noModel) text += t("GroupsWithoutModel.Message") + "\n";
            if (loose) text += t("DriversWithoutGroup.Message") + "\n";
            ui::setText(summary, trim(text));
            co_return Review;
        }
        sending = newCancel();
        spawn([&send, batches = createBatches(chosen), a = bool(ui::isSet(x86)), b = bool(ui::isSet(enabled))]() -> Task<> { co_await send(batches, a, b); });
        co_return Run;
    };
    // A catalog pack has a page that a file does not: skip it on the way back too.
    int last = Welcome;
    w.shown = [&](int page) {
        bool back = page < last;
        last = page;
        if (page == Model && back && from.value() == 0) w.go(Source);
        if (page == Run && sending) ui::setLabel(w.dialog.cancel, tr("ImageAddWizard", "btnCancel.Text")); // it stops the sending
    };
    co_await w.run();
    result.ok = !result.jobs.empty() || result.groupsCreated;
    co_return result;
}
