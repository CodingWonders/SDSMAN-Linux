// Brings the Windows Deployment Services server that runs next to the SDS server over to SDS.
#include "parts.h"
#include <Xm/XmAll.h>
#include <algorithm>
#include <ctime>
#include <set>

using ui::Tone;

namespace {
enum class Level { Info, Good, Warning, Error };

struct Choices {
    bool settings = false, unattend = false, stopWds = false;
    std::vector<std::pair<Json, std::vector<Json>>> imageGroups; // with the images to copy
    Json bootImage;
    std::vector<Json> driverGroups, driverPackages, clients, transmissions;
};
struct Summary { int migrated = 0, skipped = 0, failed = 0; bool cancelled = false; };

bool has(const Strings &list, const std::string &v) { return std::any_of(list.begin(), list.end(), [&](auto &x) { return sameText(x, v); }); }
std::string sdsArchitecture(const std::string &wds) {
    std::string a = lower(wds);
    return a == "x86" ? "x86" : a == "x64" || a == "amd64" ? "amd64" : a == "arm64" ? "arm64" : "";
}
std::string known(const Strings &types, const std::string &type) {
    for (auto &t : types) if (sameText(t, type)) return t;
    return "";
}
std::string describeWdsFilters(const Json &filters) {
    Strings out;
    for (auto &f : filters.items()) out.push_back(describeValue("FilterType", f.str("type")) + " " + (f.str("policy") == "Exclude" ? "<>" : f.str("policy") == "Include" ? "=" : f.str("policy")) + " " + join(f.strings("values")));
    return out.empty() ? "" : trf("WdsMigrationWizard", "Filters.Label", join(out, "; "));
}

class Migrator {
public:
    Migrator(ClientPtr a, Json i, Choices c, CancelFlag f) : api(std::move(a)), inventory(std::move(i)), choices(std::move(c)), cancel(std::move(f)) {}
    std::function<void(Level, std::string)> log;
    std::function<void(std::string stage, int percent)> progress; // empty stage: the same one

    Task<Summary> run() {
        std::vector<std::pair<std::string, std::function<Task<>()>>> stages;
        auto add = [&](bool wanted, const char *key, Task<> (Migrator::*work)()) { if (wanted) stages.emplace_back(t(key), [this, work] { return (this->*work)(); }); };
        add(choices.settings, "ServerSettings.Label", &Migrator::settings);
        add(choices.unattend, "ClientUnattendFiles.Label", &Migrator::unattend);
        add(!choices.imageGroups.empty(), "ImageGroupsInstallImages.Label", &Migrator::images);
        add(!choices.bootImage.isNull(), "BootImage.Label", &Migrator::bootImage);
        add(!choices.driverGroups.empty(), "DriverGroups.Label", &Migrator::driverGroups);
        add(!choices.driverPackages.empty(), "DriverPackages.Label", &Migrator::driverPackages);
        add(!choices.clients.empty(), "PrestagedDevices.Label", &Migrator::clients);
        add(!choices.transmissions.empty(), "MulticastTransmissions.Label", &Migrator::transmissions);
        add(choices.stopWds, "WDSService.Label", &Migrator::stopWds);
        count_ = std::max<int>(1, int(stages.size()));
        try {
            for (stage_ = 0; stage_ < int(stages.size()); ++stage_) {
                check();
                progress(stages[size_t(stage_)].first, stage_ * 100 / count_);
                log(Level::Info, stages[size_t(stage_)].first);
                std::string problem;
                try { co_await stages[size_t(stage_)].second(); }
                catch (const Cancelled &) { throw; }
                catch (const std::exception &e) { problem = describeError(e); }
                if (!problem.empty()) failed(stages[size_t(stage_)].first, problem);
            }
        } catch (const Cancelled &) { summary_.cancelled = true; }
        if (summary_.cancelled) log(Level::Warning, t("MigrationStoppedWhatWasMigrated.Message"));
        else progress(t("Done.Label"), 100);
        co_return summary_;
    }

private:
    static constexpr const char *section = "WdsMigrator";
    static std::string t(const char *key) { return tr(section, key); }
    void check() { if (*cancel) throw Cancelled(); }
    void done(const std::string &m) { ++summary_.migrated; log(Level::Good, m); }
    void skipped(const std::string &m) { ++summary_.skipped; log(Level::Warning, m); }
    void failed(const std::string &what, const std::string &problem) { ++summary_.failed; log(Level::Error, what + ": " + problem); }
    void percent(int64_t p) { progress("", int((stage_ * 100 + std::clamp<int64_t>(p, 0, 100)) / count_)); }
    // Runs work; an error counts as a failure of the item, not of the migration.
    Task<bool> attempt(std::string what, std::function<Task<>()> work) {
        std::string problem;
        try { co_await work(); }
        catch (const Cancelled &) { throw; }
        catch (const std::exception &e) { problem = describeError(e); if (problem.empty()) problem = "?"; }
        if (!problem.empty()) failed(what, problem);
        co_return problem.empty();
    }
    static void mustSucceed(const Json &job, const char *key) {
        if (job.str("status") != "Succeeded") throw std::runtime_error(job.str("error").empty() ? trf(section, key, describeValue("JobStatus", job.str("status"))) : job.str("error"));
    }

    Task<> settings() {
        const Json &w = inventory["settings"];
        co_await attempt(t("ServerSettings.Label"), [&]() -> Task<> {
            Json s = co_await api->get("api/server/settings");
            auto copy = [&](const char *to, const char *from) { if (!trim(w.str(from)).empty()) s.set(to, w[from]); };
            s.set("responsePolicy", !w.flag("answerClients", true) ? "RespondToNone" : w.flag("answerOnlyKnownClients") ? "KnownOnly" : "All");
            s.set("requireApprovalForUnknown", w.flag("requireApproval")).set("pendingPollIntervalSeconds", w.num("pollIntervalSeconds", 10)).set("pendingMaxRetries", w.num("pollMaxRetry", 2160));
            copy("pendingMessage", "pendingMessage");
            s.set("pendingRecordRetentionDays", w.num("approvedRetentionDays", 30));
            copy("namingPolicy", "namingPolicy");
            std::string type = lower(w.str("ouType")), ou = trim(w.str("newMachineOU"));
            if (type == "userdomain") s.set("accountLocation", "UserDomain");
            else if (type == "userou") s.set("accountLocation", "UserOrganizationalUnit");
            else if (type == "serverdomain" || ou.empty()) {
                s.set("accountLocation", "ServerDomain");
                if (type == "custom") log(Level::Warning, t("WDSUsesCustomComputerAccount.Message"));
            } else s.set("accountLocation", "Specific").set("organizationalUnit", w["newMachineOU"]);
            s.set("joinDomain", w.flag("joinDomain", true)).set("defaultJoinRights", w["defaultJoinRights"]);
            copy("defaultJoinUser", "defaultJoinUser");
            s.set("clientLoggingEnabled", w.flag("clientLoggingEnabled")).set("clientLoggingLevel", enums::logLevels[size_t(std::clamp<int64_t>(w.num("clientLogLevel", 3), 0, 3))]);
            copy("defaultBootProgram", "defaultBootProgram");
            if (!trim(w.str("multicastStart")).empty() && !trim(w.str("multicastEnd")).empty()) s.set("multicastAddressStart", w["multicastStart"]).set("multicastAddressEnd", w["multicastEnd"]);
            if (w.num("udpStartPort") > 0 && w.num("udpEndPort") >= w.num("udpStartPort")) s.set("multicastPortStart", w["udpStartPort"]).set("multicastPortEnd", w["udpEndPort"]);
            std::string policy = lower(w.str("slowClientPolicy"));
            s.set("multicastTransferMode", policy.find("multistream") == std::string::npos ? "SingleSession" : w.num("multistreamCount", 2) >= 3 ? "ThreeStreams" : "TwoStreams");
            s.set("multicastSlowClientThresholdKbps", policy.find("autodisconnect") == std::string::npos ? int64_t(0) : w.num("autoDisconnectKbps")).set("multicastFallbackToUnicast", w.flag("slowClientFallback", true));
            if (w.num("multicastTtl") > 0) s.set("multicastTimeToLive", std::min<int64_t>(255, w.num("multicastTtl")));
            co_await api->put("api/server/settings", s);
            done(t("ServerSettingsMigratedAnswerPolicy.Message"));
            log(Level::Info, t("WDSSettingsWithoutSDSCounterpart.Message"));
        });
    }
    Task<> unattend() {
        auto files = inventory["clientUnattend"].members();
        std::stable_partition(files.begin(), files.end(), [](auto &f) { return !lower(f.first).ends_with("uefi"); });
        std::map<std::string, std::string> used;
        for (auto &[name, xml] : files) {
            check();
            std::string plain = lower(name);
            if (plain.ends_with("uefi")) plain.resize(plain.size() - 4);
            std::string arch = sdsArchitecture(plain);
            if (arch.empty()) skipped(trf(section, "ClientUnattendSDSHasNo.Message", name));
            else if (used.count(arch)) skipped(trf(section, "ClientUnattendSDSAlreadyGets.Message", name, used[arch], arch));
            else {
                used[arch] = name;
                std::string text = xml.text();
                if (co_await attempt(trf(section, "ClientUnattend.Label", name), [&]() -> Task<> { co_await api->setXml("api/server/client-unattend/" + arch, text); })) done(trf(section, "ClientUnattendSetFile.Message", arch, name));
            }
        }
    }
    Task<> images() {
        Json existing = co_await api->get("api/image-groups");
        int64_t total = 0, before = 0;
        for (auto &g : choices.imageGroups) total += g.first.num("bytes");
        for (auto &[group, picked] : choices.imageGroups) {
            check();
            std::string name = group.str("name");
            int64_t bytes = group.num("bytes");
            auto &all = existing.items();
            if (std::any_of(all.begin(), all.end(), [&](auto &e) { return sameText(e.str("name"), name); })) skipped(trf(section, "ImageGroupAlreadyExistsSDS.Message", name));
            else {
                bool conflict = false;
                std::string conflictText;
                bool good = co_await attempt(trf(section, "ImageGroup.Label", name), [&]() -> Task<> {
                    Strings files;
                    for (auto &i : picked) files.push_back(i.str("fileName"));
                    log(Level::Info, trf(section, "ServerCopyingImageGroup.Message", name, formatBytes(bytes)));
                    Json body, job;
                    try { job = co_await api->post("api/server/wds/image-groups/" + seg(name) + "/copy", body.set("images", files)); }
                    catch (const ApiError &e) { if (e.status != 409) throw; conflict = true; conflictText = describeError(e); }
                    if (conflict) co_return;
                    // The copy of a group is not cut short: half a group is of no use.
                    job = co_await waitForJob(api, job, nullptr, [&](int p) { percent(total ? (before + bytes * p / 100) * 100 / total : p); });
                    mustSucceed(job, "CopyJobEndedStatus.Message");
                    for (auto &w : jobResult(job).strings("warnings")) log(Level::Warning, w);
                });
                if (conflict) skipped(trf(section, "ImageGroup.Label", name) + ": " + conflictText);
                else if (good) co_await finishGroup(group, picked);
            }
            before += bytes;
            percent(total ? before * 100 / total : 100);
        }
    }
    Task<> finishGroup(Json group, std::vector<Json> picked) {
        std::string name = group.str("name");
        if (group.has("acl")) co_await attempt(trf(section, "PermissionsImageGroup.Label", name), [&]() -> Task<> { co_await api->put("api/image-groups/" + seg(name) + "/acl", group["acl"]); });
        Json registered = co_await api->get("api/images" + query({{"group", name}}));
        for (auto &image : picked) {
            std::string label = name + "\\" + image.str("fileName");
            Json sds;
            for (auto &r : registered.items()) if (sameText(r.str("fileName"), image.str("fileName"))) sds = r;
            if (sds.isNull()) { failed(label, t("SDSDidNotRegisterCopied.Message")); continue; }
            co_await attempt(label, [&]() -> Task<> {
                std::string path = "api/images/" + seg(sds.num("id"));
                Json body;
                body.set("name", image["name"]).set("description", image.str("description")).set("enabled", image.flag("enabled"));
                if (!image.flag("priorityDefaulted")) body.set("priority", std::min<int64_t>(INT32_MAX, image.num("priority")));
                co_await api->patch(path, body);
                if (image.has("acl")) co_await api->put(path + "/acl", image["acl"]);
                Json::Array filters;
                for (auto &f : image["filters"].items()) {
                    std::string type = known(enums::imageFilterTypes, f.str("type"));
                    if (type.empty()) log(Level::Warning, trf(section, "SDSHasNoImageFilter.Message", label, f.str("type")));
                    else if (!f["values"].size()) log(Level::Warning, trf(section, "ImageFilterHasNoValues.Message", label, f.str("type")));
                    else { Json x; filters.push_back(x.set("type", type).set("policy", f["policy"]).set("values", f["values"])); }
                }
                if (!filters.empty()) co_await api->put(path + "/filters", Json(filters));
                Strings extras;
                if (image.flag("hasUnattend")) extras.push_back(t("UnattendFile.Label"));
                if (!filters.empty()) extras.push_back(trf(section, "ImageFilterS.Label", filters.size()));
                done(trf(section, "InstallImage.Message", image.str("name"), label, extras.empty() ? "" : trf(section, "With.Label", extras.size() == 2 ? trf(section, "And.Label", extras[0], extras[1]) : extras[0])));
            });
        }
        if (picked.empty()) done(trf(section, "ImageGroupEmpty.Message", name));
        else if (picked.size() < group["images"].size()) { // the files of the images left out go
            std::string problem;
            try {
                Json job = co_await waitForJob(api, co_await api->post("api/image-groups/" + seg(name) + "/compact"), nullptr);
                log(job.str("status") == "Succeeded" ? Level::Info : Level::Warning, trf(section, "ResRWMCompacted.Message", name, describeValue("JobStatus", job.str("status"))));
            } catch (const std::exception &e) { problem = describeError(e); }
            if (!problem.empty()) log(Level::Warning, trf(section, "ResRWMCouldNotCompacted.Message", name, problem));
        }
    }
    Task<> bootImage() {
        const Json &boot = choices.bootImage;
        co_await attempt(t("BootImage.Label"), [&]() -> Task<> {
            log(Level::Info, trf(section, "ServerCopyingBootImage.Message", boot.str("fileName"), boot.str("architecture")));
            Json body;
            Json job = co_await api->post("api/server/wds/boot-image", body.set("architecture", boot["architecture"]).set("fileName", boot["fileName"]));
            mustSucceed(co_await waitForJob(api, job, nullptr, [&](int p) { percent(p); }), "CopyJobEndedStatus.Message");
            done(trf(section, "BootImageNowSDSBoot.Message", boot.str("name")));
        });
    }
    Task<> readDriverGroups() {
        Json groups = co_await api->get("api/driver-groups");
        for (auto &g : groups.items()) sdsGroups_.push_back(g.str("name"));
    }
    Task<> driverGroups() {
        co_await readDriverGroups();
        for (auto &group : choices.driverGroups) {
            check();
            std::string name = group.str("name");
            if (has(sdsGroups_, name)) { skipped(trf(section, "DriverGroupAlreadyExistsSDS.Message", name)); continue; }
            co_await attempt(trf(section, "DriverGroup.Label", name), [&]() -> Task<> {
                Json::Array filters;
                for (auto &f : group["filters"].items()) if (Json x = driverFilter(name, f); !x.isNull()) filters.push_back(x);
                Json body;
                body.set("name", name).set("enabled", group.flag("enabled", true)).set("applicability", sameText(group.str("applicability"), "All") ? "All" : "Matching").set("filters", Json(filters));
                co_await api->post("api/driver-groups", body);
                sdsGroups_.push_back(name);
                done(trf(section, "DriverGroupFilterS.Message", name, filters.size()));
            });
        }
    }
    Json driverFilter(const std::string &group, const Json &f) {
        std::string type = known(enums::driverFilterTypes, f.str("type")), policy = f.str("policy");
        if (type.empty()) { log(Level::Warning, trf(section, "DriverGroupSDSHasNo.Message", group, f.str("type"))); return {}; }
        if (policy != "Include" && policy != "Exclude") { log(Level::Warning, trf(section, "DriverGroupFilterUsesWDS.Message", group, f.str("type"), policy)); return {}; }
        Strings values;
        for (auto &v : f.strings("values")) {
            if (type != "InstallImage") { values.push_back(v); continue; }
            std::string name; // WDS names images by id
            for (auto &g : inventory["imageGroups"].items()) for (auto &i : g["images"].items()) if (sameText(i.str("id"), v)) name = i.str("name");
            if (name.empty()) log(Level::Warning, trf(section, "DriverGroupInstallImageFilter.Message", group, v));
            else if (!has(values, name)) values.push_back(name);
        }
        if (values.empty()) { log(Level::Warning, trf(section, "DriverGroupFilterHasNo.Message", group, f.str("type"))); return {}; }
        Json x;
        return x.set("type", type).set("policy", policy).set("values", values);
    }
    Task<> driverPackages() {
        if (sdsGroups_.empty()) co_await readDriverGroups();
        Json existing = co_await api->get("api/drivers");
        for (size_t n = 0; n < choices.driverPackages.size(); ++n) {
            check();
            percent(int64_t(n * 100 / choices.driverPackages.size()));
            const Json &p = choices.driverPackages[n];
            std::string arch = sdsArchitecture(p.str("architecture")), name = p.str("name"), inf = p.str("infPath");
            inf = inf.substr(inf.find_last_of("\\/") == std::string::npos ? 0 : inf.find_last_of("\\/") + 1);
            Strings groups;
            for (auto &g : p.strings("groups")) if (has(sdsGroups_, g)) groups.push_back(g);
            co_await attempt(trf(section, "DriverPackage.Label", name), [&]() -> Task<> {
                for (auto &e : existing.items()) {
                    if (!sameText(e.str("infName"), inf) || !sameText(e.str("version"), p.str("version")) || !sameText(e.str("architecture"), arch)) continue;
                    for (auto &g : groups) { Json b; co_await api->post("api/driver-groups/" + seg(g) + "/packages", b.set("packageIds", Strings{e.str("id")})); }
                    skipped(trf(section, "DriverPackageAlreadySDS.Message", name, groups.empty() ? "" : trf(section, "Added.Label", join(groups))));
                    co_return;
                }
                Json body;
                body.set("sourcePath", p["infPath"]).set("architectures", arch.empty() ? Json() : Json(Strings{arch})).set("driverGroups", groups).set("enabled", p.flag("enabled"));
                mustSucceed(co_await waitForJob(api, co_await api->post("api/drivers/import", body), cancel), "ImportJobEndedStatus.Message");
                done(trf(section, "DriverPackage.Message", name, groups.empty() ? "" : trf(section, "In.Label", join(groups))));
            });
        }
    }
    Task<> clients() {
        Json existing = co_await api->get("api/computers");
        for (auto &c : choices.clients) {
            check();
            std::string name = c.str("name"), label = trf(section, "Device.Label", name, c.str("deviceId")), id;
            for (char ch : c.str("deviceId")) if (!strchr("{}-: ", ch)) id += ch;
            std::string mac = id.size() == 12 ? normalizeMac(id) : "", guid;
            if (id.size() == 32) guid = normalizeGuid(id.substr(0, 8) + "-" + id.substr(8, 4) + "-" + id.substr(12, 4) + "-" + id.substr(16, 4) + "-" + id.substr(20));
            if (trim(name).empty() || (mac.empty() && guid.empty())) { skipped(trf(section, "NoNameNoMACAddress.Message", label)); continue; }
            auto &all = existing.items();
            if (std::any_of(all.begin(), all.end(), [&](auto &e) { return sameText(e.str("name"), name) || (!mac.empty() && normalizeMac(e.str("macAddress")) == mac) || (!guid.empty() && normalizeGuid(e.str("smbiosGuid")) == guid); })) {
                skipped(trf(section, "AlreadyKnownComputerSDS.Message", label));
                continue;
            }
            if (!c.has("unattendXml") && !trim(c.str("unattendFile")).empty()) log(Level::Warning, trf(section, "ClientUnattendFileCouldNot.Message", label, c.str("unattendFile")));
            co_await attempt(label, [&]() -> Task<> {
                Json body;
                body.set("name", name).set("macAddress", Json::orNull(mac)).set("smbiosGuid", Json::orNull(guid)).set("description", "Migrated from WDS").set("joinDomain", c.flag("joinDomain", true));
                for (const char *k : {"domain", "organizationalUnit", "user", "joinRights", "referralServer", "bootProgram", "bootImagePath"}) body.set(k, c[k]);
                body.set("imageGroup", c["group"]).set("clientUnattend", c["unattendXml"]);
                co_await api->post("api/computers", body);
                done(label + ".");
            });
        }
    }
    Task<> transmissions() {
        Json images = co_await api->get("api/images");
        for (auto &x : choices.transmissions) {
            check();
            std::string label = trf(section, "Transmission.Label", x.str("name"));
            Json image;
            for (auto &i : images.items()) if (sameText(i.str("groupName"), x.str("imageGroup")) && sameText(i.str("fileName"), x.str("fileName"))) image = i;
            if (image.isNull()) { skipped(trf(section, "ImageNotSDS.Message", label, x.str("imageGroup"), x.str("fileName"))); continue; }
            co_await attempt(label, [&]() -> Task<> {
                Json body, start;
                if (auto at = parseUtc(x.str("startTime"))) start = isoUtc(*at);
                body.set("name", x["name"]).set("installImageId", image["id"]).set("type", x["type"]).set("startClientThreshold", x["clientThreshold"]).set("startTimeUtc", start);
                co_await api->post("api/multicast", body);
                done(label + ".");
            });
        }
    }
    Task<> stopWds() {
        co_await attempt(t("StoppingWDSService.Label"), [&]() -> Task<> {
            Json r = co_await api->post("api/server/wds/stop");
            done(t("WDSServiceStoppedDisabledWDS.Message"));
            if (r.flag("pxeServerRestarted")) done(t("SharpPXEServiceWasRestartedCan.Message"));
            if (!r.str("warning").empty()) failed(t("RestartingSharpPXEServiceRestartHand.Message"), r.str("warning"));
        });
    }

    ClientPtr api;
    Json inventory;
    Choices choices;
    CancelFlag cancel;
    Summary summary_;
    Strings sdsGroups_;
    int stage_ = 0, count_ = 1;
};
} // namespace

Task<> migrateFromWds(ClientPtr api) {
    const char *s = "WdsMigrationWizard";
    auto t = [s](const char *key) { return tr(s, key); };
    enum { Welcome, Inventory, Options_, Confirm, Run, Done };
    const std::string host = api->endpoint.host;
    Wizard w(t("Form.Text"));
    w.runPage = Run;
    w.donePage = Done;
    ui::Box &welcome = w.page(t("lblWelcomeTitle.Text"));
    welcome.add(ui::label(welcome.form, t("lblWelcome.Text"), ui::Font::Body, Tone::Normal, 95));
    Widget checks = welcome.add(ui::label(welcome.form, trf(s, "Checking.Message", host), ui::Font::Body, Tone::Muted, 95));

    ui::Box &inventoryPage = w.page(t("ChooseWhatMigrate.Label"), t("ChooseWhichPartsWDSServer.Message"));
    inventoryPage.add(ui::label(inventoryPage.form, t("lblInventory.Text"), ui::Font::Body, Tone::Muted, 95));
    ui::Table table(inventoryPage.form, {{t("colItem.Text"), 40}, {t("colDetails.Text"), 60}}, false, true);
    inventoryPage.add(table.widget, true);
    Widget notes = ui::textArea(inventoryPage.form, "", 4, false, false);
    inventoryPage.add(XtParent(notes));

    ui::Box &optionPage = w.page(t("Options.Label"), t("ChooseBootImageWhatHappens.Message"));
    optionPage.add(ui::label(optionPage.form, t("lblBootImage.Text")));
    ui::Combo boot(optionPage.form, {{"", t("KeepCurrentSDSBootImage.Message")}}, "");
    optionPage.add(boot.widget);
    Widget bootNote = optionPage.add(ui::label(optionPage.form, " ", ui::Font::Body, Tone::Muted, 95));
    Widget stopWds = optionPage.add(ui::toggle(optionPage.form, t("chkStopWds.Text"), false));
    optionPage.add(ui::label(optionPage.form, t("lblStopWdsNote.Text"), ui::Font::Body, Tone::Muted, 95));

    ui::Box &confirm = w.page(t("ReadyMigrate.Label"), t("ReviewChangesWizardAboutMake.Message"));
    confirm.add(ui::label(confirm.form, t("lblConfirm.Text"), ui::Font::Body, Tone::Normal, 95));
    Widget summary = ui::textArea(confirm.form, "", 12, false, false);
    confirm.add(XtParent(summary), true);

    ui::Box &running = w.page(t("Migrating.Label"), t("WizardBringingWDSServerOver.Message"));
    w.runPageWidgets(running, " ");
    Widget log = ui::textArea(running.form, "", 12, false);
    running.add(XtParent(log), true);
    ui::Box &done = w.page(t("lblDoneTitle.Text"));
    Widget outcome = done.add(ui::label(done.form, " ", ui::Font::Body, Tone::Normal, 95));
    Widget finalLog = ui::textArea(done.form, "", 12, false);
    done.add(XtParent(finalLog), true);
    done.add(ui::label(done.form, t("lblDoneNext.Text")));
    std::string logText, resultText;
    done.add(ui::buttonRow(done.form, {{t("btnSaveLog.Text"), [&] {
        ui::start([&]() -> Task<> {
            char name[64];
            time_t now = time(nullptr);
            strftime(name, sizeof name, "WDS migration %Y-%m-%d %H%M.txt", localtime(&now));
            std::string path = co_await ui::saveFile(t("SaveMigrationLog.Label"), name, "*.txt");
            if (!path.empty()) writeFile(path, resultText + "\n\n" + logText);
        });
    }}}));

    Json inventory;
    Strings existing;
    Choices choices;
    CancelFlag cancel;
    bool filling = false, asking = false;
    std::set<std::string> before;
    std::string bootKey;
    auto groupExists = [&](size_t g) { return has(existing, inventory["imageGroups"].items()[g].str("name")); };
    auto comma = [](const std::string &x) { return x.empty() ? x : ", " + x; };
    // The images of a group follow it, and a picked image needs its group.
    table.onCheck = [&] {
        if (filling) return;
        filling = true;
        auto keys = table.checkedKeys();
        std::set<std::string> now(keys.begin(), keys.end());
        for (auto &row : Strings([&] { Strings k; for (auto &r : table.rows()) k.push_back(r.key); return k; }())) {
            bool on = now.count(row), was = before.count(row);
            if (on == was) continue;
            if (row.starts_with("none")) table.setChecked(row, false);
            else if (row.starts_with("g:")) {
                size_t g = size_t(atoi(row.c_str() + 2));
                if (groupExists(g)) { on = false; table.setChecked(row, false); }
                for (size_t i = 0; i < inventory["imageGroups"].items()[g]["images"].size(); ++i) table.setChecked("i:" + std::to_string(g) + ":" + std::to_string(i), on);
                break;
            } else if (row.starts_with("i:") && on) {
                size_t g = size_t(atoi(row.c_str() + 2));
                if (groupExists(g)) table.setChecked(row, false);
                else table.setChecked("g:" + std::to_string(g), true);
            }
        }
        keys = table.checkedKeys();
        before = {keys.begin(), keys.end()};
        filling = false;
    };
    auto fillInventory = [&] {
        std::vector<ui::Row> rows;
        auto add = [&](const std::string &key, const std::string &text, const std::string &details, bool on, Tone tone = Tone::Normal) { rows.push_back({key, {text, details}, tone, on}); };
        const Json &st = inventory["settings"];
        add("settings", t("Server.Label") + ": " + t("ServerSettings.Label"), trf(s, "AnswerNamingLoggingMulticast.Label", t(!st.flag("answerClients", true) ? "NoClients.Label" : st.flag("answerOnlyKnownClients") ? "KnownClients.Label" : "AllClients.Label"),
            st.str("namingPolicy").empty() ? t("Default.Label") : st.str("namingPolicy"), t(st.flag("clientLoggingEnabled") ? "On.Label" : "Off.Label"), st.str("multicastStart"), st.str("multicastEnd")), true);
        Strings files;
        for (auto &m : inventory["clientUnattend"].members()) files.push_back(m.first);
        if (!files.empty()) add("unattend", t("Server.Label") + ": " + t("ClientUnattendFiles.Label"), join(files), true);
        auto off = [&](const Json &x) { return x.flag("enabled", true) ? std::string() : t("Disabled.Label"); };
        auto &groups = inventory["imageGroups"].items();
        for (size_t g = 0; g < groups.size(); ++g) {
            bool there = groupExists(g);
            add("g:" + std::to_string(g), trf(s, "Group.Label", groups[g].str("name")), there ? t("AlreadyExistsSDSSkipped.Label") : trf(s, "ImageSCopy.Label", groups[g]["images"].size(), formatBytes(groups[g].num("bytes"))), !there);
            auto &images = groups[g]["images"].items();
            for (size_t i = 0; i < images.size(); ++i)
                add("i:" + std::to_string(g) + ":" + std::to_string(i), "      " + images[i].str("name"), images[i].str("fileName") + ", " + images[i].str("architecture") + off(images[i]) + (images[i].flag("hasUnattend") ? t("Unattend.Label") : "") + comma(describeWdsFilters(images[i]["filters"])), !there);
        }
        auto none = [&](const char *what) { add(std::string("none") + what, t(what) + " " + t("NoneWDS.Label"), "", false, Tone::Muted); };
        if (groups.empty()) none("ImageGroupsInstallImages.Label");
        auto &dg = inventory["driverGroups"].items();
        for (size_t i = 0; i < dg.size(); ++i)
            add("dg:" + std::to_string(i), trf(s, "Group.Label", dg[i].str("name")), trf(s, "PackageS.Label", describeValue("DriverApplicability", dg[i].str("applicability").empty() ? "Matched" : dg[i].str("applicability")), dg[i]["packageIds"].size(), off(dg[i]), comma(describeWdsFilters(dg[i]["filters"]))), true);
        auto &dp = inventory["driverPackages"].items();
        for (size_t i = 0; i < dp.size(); ++i)
            add("dp:" + std::to_string(i), dp[i].str("name"), dp[i].str("provider") + " " + dp[i].str("version") + ", " + dp[i].str("className") + ", " + dp[i].str("architecture") + (dp[i]["groups"].size() ? trf(s, "In.Label", join(dp[i].strings("groups"))) : ""), true);
        if (dg.empty() && dp.empty()) none("DriverGroupsDriverPackages.Label");
        auto &cl = inventory["clients"].items();
        for (size_t i = 0; i < cl.size(); ++i) add("c:" + std::to_string(i), cl[i].str("name"), cl[i].str("deviceId") + (cl[i].str("group").empty() ? "" : trf(s, "Group2.Label", cl[i].str("group"))), true);
        if (cl.empty()) none("PrestagedDevices.Label");
        auto &tx = inventory["transmissions"].items();
        for (size_t i = 0; i < tx.size(); ++i) add("t:" + std::to_string(i), tx[i].str("name"), tx[i].str("imageGroup") + "\\" + tx[i].str("fileName") + ", " + describeValue("MulticastType", tx[i].str("type")), true);
        if (tx.empty()) none("MulticastTransmissions.Label");
        filling = true;
        before.clear();
        for (auto &r : rows) if (r.checked) before.insert(r.key);
        table.setRows(rows);
        for (auto &r : rows) table.setChecked(r.key, r.checked);
        filling = false;
        Strings lines = inventory.strings("warnings");
        lines.push_back(t("PendingDeviceRecordsAreNot.Message"));
        for (auto &l : lines) l = "\u2022 " + l;
        ui::setText(notes, join(lines, "\n"));

        auto boots = inventory["bootImages"].items();
        std::vector<size_t> order(boots.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            bool x = boots[a].flag("enabled"), y = boots[b].flag("enabled");
            return x != y ? x : boots[a].num("priority") != boots[b].num("priority") ? boots[a].num("priority") < boots[b].num("priority") : lower(boots[a].str("name")) < lower(boots[b].str("name"));
        });
        Options o{{"", t("KeepCurrentSDSBootImage.Message")}};
        std::string preferred;
        for (size_t i : order) {
            const Json &b = boots[i];
            o.emplace_back(std::to_string(i), b.str("name") + "  (" + b.str("architecture") + ", " + b.str("fileName") + ", " + formatBytes(b.num("size")) + off(b) + ")");
            if (preferred.empty() && b.flag("enabled") && b.str("architecture") == "x64") preferred = std::to_string(i);
        }
        boot.setOptions(o, preferred);
        ui::setLabel(bootNote, boots.empty() ? t("WDSHasNoBootImages.Message") : trf(s, "SDSServesOneBootImage.Message", boots.size()), 95);
    };
    auto choose = [&] {
        Choices c;
        std::map<size_t, std::vector<Json>> images;
        for (auto &k : table.checkedKeys()) {
            size_t n = k.find(':') == std::string::npos ? 0 : size_t(atoi(k.c_str() + k.find(':') + 1));
            if (k == "settings") c.settings = true;
            else if (k == "unattend") c.unattend = true;
            else if (k.starts_with("g:")) images[n];
            else if (k.starts_with("i:")) images[n].push_back(inventory["imageGroups"].items()[n]["images"].items()[size_t(atoi(k.c_str() + k.rfind(':') + 1))]);
            else if (k.starts_with("dg:")) c.driverGroups.push_back(inventory["driverGroups"].items()[n]);
            else if (k.starts_with("dp:")) c.driverPackages.push_back(inventory["driverPackages"].items()[n]);
            else if (k.starts_with("c:")) c.clients.push_back(inventory["clients"].items()[n]);
            else if (k.starts_with("t:")) c.transmissions.push_back(inventory["transmissions"].items()[n]);
        }
        for (auto &[g, list] : images) c.imageGroups.emplace_back(inventory["imageGroups"].items()[g], list);
        if (!boot.value().empty()) c.bootImage = inventory["bootImages"].items()[size_t(atoi(boot.value().c_str()))];
        c.stopWds = ui::isSet(stopWds);
        return c;
    };
    auto describe = [&](const Choices &c) {
        Strings lines{t(c.settings ? "ReplaceSDSServerSettingsWDS.Message" : "KeepSDSServerSettings.Message")};
        if (c.unattend) { Strings n; for (auto &m : inventory["clientUnattend"].members()) n.push_back(m.first); lines.push_back(trf(s, "SetClientUnattendFiles.Message", join(n))); }
        if (!c.imageGroups.empty()) {
            int64_t bytes = 0;
            size_t count = 0;
            for (auto &[g, list] : c.imageGroups) { bytes += g.num("bytes"); count += list.size(); }
            lines.push_back(trf(s, "CopyImageGroupSInstall.Message", c.imageGroups.size(), count, formatBytes(bytes)));
            for (auto &[g, list] : c.imageGroups) {
                Strings n;
                for (auto &i : list) n.push_back(i.str("name") + (i["filters"].size() ? " (" + describeWdsFilters(i["filters"]) + ")" : ""));
                lines.push_back("      " + g.str("name") + ": " + join(n));
            }
        }
        lines.push_back(c.bootImage.isNull() ? t("KeepSDSBootImage.Message") : trf(s, "MakeSDSBootImage.Message", c.bootImage.str("name")));
        if (!c.driverGroups.empty()) { Strings n; for (auto &g : c.driverGroups) n.push_back(g.str("name")); lines.push_back(trf(s, "CreateDriverGroupSTheir.Message", n.size(), join(n))); }
        if (!c.driverPackages.empty()) lines.push_back(trf(s, "ImportDriverPackageSInto.Message", c.driverPackages.size()));
        if (!c.clients.empty()) lines.push_back(trf(s, "AddPrestagedDeviceSAs.Message", c.clients.size()));
        if (!c.transmissions.empty()) lines.push_back(trf(s, "CreateMulticastTransmissionS.Message", c.transmissions.size()));
        if (c.stopWds) lines.push_back(t("StopWDSServiceSetDisabled.Message"));
        return join(lines, "\n");
    };
    auto append = [&](Level level, const std::string &message) {
        char when[16];
        time_t now = time(nullptr);
        strftime(when, sizeof when, "%H:%M:%S  ", localtime(&now));
        std::string mark = level == Level::Good ? t("OK.Label") : level == Level::Warning ? t("NOTE.Label") : level == Level::Error ? t("ERROR.Label") : "";
        mark.resize(std::max<size_t>(9, mark.size() + 1), ' ');
        std::string line = when + mark + message + "\n";
        logText += line;
        ui::appendText(log, line);
    };
    auto migrate = [&]() -> Task<> { // the wizard cannot close before this ends
        Migrator m(api, inventory, choices, cancel);
        m.log = append;
        std::string stage;
        m.progress = [&](std::string now, int percent) { if (!now.empty()) stage = now; w.setProgress(stage, percent); };
        std::string problem;
        Summary r;
        try { r = co_await m.run(); } catch (const std::exception &e) { problem = describeError(e); }
        if (!problem.empty()) append(Level::Error, trf(s, "MigrationStopped.Label", problem));
        resultText = problem.empty() ? trf(s, "ItemSMigratedSkippedFailed.Message", r.migrated, r.skipped, r.failed) : t("MigrationStoppedErrorSeeLog.Message");
        ui::setTone(outcome, !problem.empty() || r.failed ? Tone::Bad : r.skipped || r.cancelled ? Tone::Warn : Tone::Good);
        ui::setLabel(outcome, resultText, 95);
        ui::setText(finalLog, logText);
        cancel = nullptr;
        w.go(Done);
    };
    w.dialog.mayClose = [&] {
        if (!cancel) return true;
        if (asking || *cancel) return false;
        asking = true;
        ui::start([&, c = cancel]() -> Task<> {
            bool yes = co_await ui::confirm(t("StopMigrationAfterCurrentStep.Message"), t("Stop.Label"));
            asking = false;
            if (!yes || !cancel) co_return;
            *c = true;
            ui::enable(w.dialog.cancel, false);
            w.dialog.setStatus(t("StoppingAfterCurrentStep.Message"));
        });
        return false;
    };
    w.nextText = [&](int page) { return page == Confirm ? t("Migrate.Label") : std::string(); };
    w.shown = [&](int page) {
        if (page == Run) ui::setLabel(w.dialog.cancel, t("Stop.Label"));
        if (page != Run) w.dialog.setStatus("");
    };
    w.next = [&](int page) -> Task<int> {
        if (page == Welcome) {
            Strings problems;
            Json status;
            try {
                bool admin = (co_await api->get("api/auth/me")).flag("isAdmin");
                if (!admin) problems.push_back(t("YourSDSAccountNotSDS.Message"));
                try { status = co_await api->get("api/server/wds"); } catch (const ApiError &e) { if (e.status != 404) throw; problems.push_back(trf(s, "SDSServerTooOldMigrate.Message", host)); }
                if (problems.empty() && !status.flag("running")) problems.push_back(trf(s, status.flag("installed") ? "WDSServiceWDSServerNotRunning.Message" : "HasNoWindowsDeploymentServices.Message", host));
            } catch (const std::exception &e) { problems.push_back(describeError(e)); }
            if (!problems.empty()) {
                for (auto &p : problems) p = "\u2022 " + p;
                ui::setTone(checks, Tone::Bad);
                ui::setLabel(checks, trf(s, "MigrationCannotStart.Label", join(problems, "\n")), 95);
                co_return Wizard::Stay;
            }
            ui::setTone(checks, Tone::Muted);
            ui::setLabel(checks, t("ReadingWDSServerCanTake.Message"), 95);
            std::string problem;
            try {
                Client::Request r;
                r.method = "GET";
                r.path = "api/server/wds/inventory";
                r.timeoutMs = 600000;
                inventory = co_await api->send(r);
                Json groups = co_await api->get("api/image-groups");
                existing.clear();
                for (auto &g : groups.items()) existing.push_back(g.str("name"));
            } catch (const std::exception &e) { problem = describeError(e); }
            ui::setTone(checks, problem.empty() ? Tone::Good : Tone::Bad);
            ui::setLabel(checks, problem.empty() ? t("WDSServerWasRead.Message") : trf(s, "WDSServerCouldNotRead.Message", problem), 95);
            if (!problem.empty()) co_return Wizard::Stay;
            fillInventory();
            co_return Inventory;
        }
        if (page == Inventory) co_return Options_;
        if (page == Options_) {
            choices = choose();
            ui::setText(summary, describe(choices));
            co_return Confirm;
        }
        cancel = newCancel();
        spawn([&migrate]() -> Task<> { co_await migrate(); });
        co_return Run;
    };
    ui::setLabel(checks, tr("ImageAddWizard", "lblWelcomeNext.Text"), 95);
    co_await w.run();
}
