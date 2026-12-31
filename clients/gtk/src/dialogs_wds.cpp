// SPDX-License-Identifier: GPL-3.0-or-later
// Brings a Windows Deployment Services server that runs next to SDS over to it, through the SDS server.
#include "dialogs.hpp"
#include "page.hpp"
#include <algorithm>
#include <set>

namespace sds {
namespace {

struct Options {
    bool settings = false, unattend = false, stop_wds = false;
    struct Group { Json group; std::vector<Json> images; };
    std::vector<Group> groups;
    Json boot;
    std::vector<Json> driver_groups, packages, clients, transmissions;
};

enum class Level { Info, Good, Note, Error };

class Migrator {
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("WdsMigrator", k, a); }
    ClientPtr api_;
    Json inventory_;
    Options o_;
    size_t stage_ = 0, stages_ = 1;
    std::set<std::string> driver_groups_; // in lower case: those that SDS has

    void log(Level l, const std::string &t) const { message(l, t); }
    void good(const std::string &t) { migrated++; log(Level::Good, t); }
    void skip(const std::string &t) { skipped++; log(Level::Note, t); }
    void fail(const std::string &what, const std::string &why) { failed++; log(Level::Error, what + ": " + why); }
    void percent(int64_t p) const { progress(int((int64_t(stage_) * 100 + std::clamp<int64_t>(p, 0, 100)) / int64_t(stages_))); }
    void check_stop() const { if (stop) throw Cancelled(); }

    static std::string architecture(const std::string &wds) {
        std::string a = lower(wds);
        return a == "x86" ? "x86" : a == "x64" || a == "amd64" ? "amd64" : a == "arm64" ? "arm64" : "";
    }
    static std::string known(const std::string &type, const std::vector<std::string> &types) {
        for (auto &t : types) if (same(t, type)) return t;
        return "";
    }
    Task<Json> wait(Json job, std::function<void(int64_t)> tell = {}) {
        while (!job.null() && !job_finished(job)) {
            co_await sleep_ms(1000);
            job = co_await api_->get("api/jobs/" + seg(job["id"].str()));
            if (tell) tell(job["progress"].i64());
        }
        co_return job;
    }
    static void need_success(const Json &job, const char *key) {
        if (job["status"].str() == "Succeeded") return;
        throw std::runtime_error(job["error"].str().empty() ? S(key, {value_text("JobStatus", job["status"].str())}) : job["error"].str());
    }

    Task<> settings() {
        const Json s = inventory_["settings"];
        auto text = [&](const char *k) { return trim(s[k].str()); };
        try {
            Json n = co_await api_->get("api/server/settings");
            n.set("responsePolicy", !s["answerClients"].b(true) ? "RespondToNone" : s["answerOnlyKnownClients"].b() ? "KnownOnly" : "All");
            n.set("requireApprovalForUnknown", s["requireApproval"].b());
            n.set("pendingPollIntervalSeconds", s["pollIntervalSeconds"].i64(10));
            n.set("pendingMaxRetries", s["pollMaxRetry"].i64(2160));
            if (!text("pendingMessage").empty()) n.set("pendingMessage", s["pendingMessage"]);
            n.set("pendingRecordRetentionDays", s["approvedRetentionDays"].i64(30));
            if (!text("namingPolicy").empty()) n.set("namingPolicy", s["namingPolicy"]);
            std::string type = lower(text("ouType")), ou = text("newMachineOU"), place = "ServerDomain";
            if (type == "userdomain") place = "UserDomain";
            else if (type == "userou") place = "UserOrganizationalUnit";
            else if (type != "serverdomain" && !ou.empty()) { // a type that could not be read with an OU can only be the custom one
                place = "Specific";
                n.set("organizationalUnit", s["newMachineOU"]);
            } else if (type == "custom") log(Level::Note, S("WDSUsesCustomComputerAccount.Message"));
            n.set("accountLocation", place);
            n.set("joinDomain", s["joinDomain"].b(true));
            n.set("defaultJoinRights", s["defaultJoinRights"]);
            if (!text("defaultJoinUser").empty()) n.set("defaultJoinUser", s["defaultJoinUser"]);
            n.set("clientLoggingEnabled", s["clientLoggingEnabled"].b());
            const char *levels[] = {"None", "Errors", "Warnings", "Info"};
            n.set("clientLoggingLevel", levels[std::clamp<int64_t>(s["clientLogLevel"].i64(3), 0, 3)]);
            if (!text("defaultBootProgram").empty()) n.set("defaultBootProgram", s["defaultBootProgram"]);
            if (!text("multicastStart").empty() && !text("multicastEnd").empty()) {
                n.set("multicastAddressStart", s["multicastStart"]);
                n.set("multicastAddressEnd", s["multicastEnd"]);
            }
            if (s["udpStartPort"].i64() > 0 && s["udpEndPort"].i64() >= s["udpStartPort"].i64()) {
                n.set("multicastPortStart", s["udpStartPort"]);
                n.set("multicastPortEnd", s["udpEndPort"]);
            }
            std::string policy = text("slowClientPolicy");
            n.set("multicastTransferMode", !contains(policy, "Multistream") ? "SingleSession" : s["multistreamCount"].i64(2) >= 3 ? "ThreeStreams" : "TwoStreams");
            n.set("multicastSlowClientThresholdKbps", contains(policy, "AutoDisconnect") ? s["autoDisconnectKbps"].i64() : int64_t{0});
            n.set("multicastFallbackToUnicast", s["slowClientFallback"].b(true));
            if (int64_t ttl = s["multicastTtl"].i64(); ttl > 0) n.set("multicastTimeToLive", std::min<int64_t>(255, ttl));
            co_await api_->put("api/server/settings", n);
            good(S("ServerSettingsMigratedAnswerPolicy.Message"));
            log(Level::Info, S("WDSSettingsWithoutSDSCounterpart.Message"));
        } catch (const Cancelled &) { throw; }
        catch (const std::exception &e) { fail(S("ServerSettings.Label"), describe_error(e)); }
    }

    Task<> unattend() {
        // SDS has one file per architecture; the UEFI variants of WDS share it.
        std::vector<Json::Member> files = inventory_["clientUnattend"].obj();
        std::ranges::stable_sort(files, {}, [](auto &f) { return lower(f.first).ends_with("uefi"); });
        std::vector<std::pair<std::string, std::string>> done;
        for (auto &[name, xml] : files) {
            std::string arch = architecture(replace_all(lower(name), "uefi", "")), from;
            for (auto &[a, n] : done) if (a == arch) from = n;
            if (arch.empty()) { skip(S("ClientUnattendSDSHasNo.Message", {name})); continue; }
            if (!from.empty()) { skip(S("ClientUnattendSDSAlreadyGets.Message", {name, from, arch})); continue; }
            done.emplace_back(arch, name);
            check_stop();
            try {
                co_await api_->set_optional_xml("api/server/client-unattend/" + arch, xml.str());
                good(S("ClientUnattendSetFile.Message", {arch, name}));
            } catch (const std::exception &e) { fail(S("ClientUnattend.Label", {name}), describe_error(e)); }
        }
    }

    Json image_filters(const Json &image, const std::string &label) {
        Json r(Json::Array{});
        for (auto &f : image["filters"].arr()) {
            std::string type = known(f["type"].str(), {"Manufacturer", "Model", "ChassisType", "BiosVendor", "BiosVersion", "Uuid"});
            if (type.empty()) log(Level::Note, S("SDSHasNoImageFilter.Message", {label, f["type"].str()}));
            else if (f["values"].arr().empty()) log(Level::Note, S("ImageFilterHasNoValues.Message", {label, f["type"].str()}));
            else r.push(Json::object({{"type", type}, {"policy", f["policy"]}, {"values", f["values"]}}));
        }
        return r;
    }
    Task<bool> copy_group(const Options::Group &g, int64_t before, int64_t total) {
        std::string name = g.group["name"].str(), label = S("ImageGroup.Label", {name});
        int64_t bytes = g.group["bytes"].i64();
        try {
            std::vector<std::string> files;
            for (auto &i : g.images) files.push_back(i["fileName"].str());
            log(Level::Info, S("ServerCopyingImageGroup.Message", {name, format_bytes(bytes)}));
            Json job = co_await api_->post("api/server/wds/image-groups/" + seg(name) + "/copy", Json::object({{"images", Json::array(files)}}));
            // A copy that runs is waited for even when the user stops: the server cannot leave it halfway.
            job = co_await wait(job, [=, this](int64_t p) { percent(total == 0 ? p : (before + bytes * p / 100) * 100 / total); });
            need_success(job, "CopyJobEndedStatus.Message");
            for (auto &w : job_result(job)["warnings"].strings()) log(Level::Note, w);
            co_return true;
        } catch (const ApiError &e) {
            // 409: the folder exists, or WDS stopped meanwhile; the server says which.
            if (e.status == 409) skip(label + ": " + describe_error(e));
            else fail(label, describe_error(e));
        } catch (const std::exception &e) { fail(label, describe_error(e)); }
        co_return false;
    }
    Task<> finish_group(const Options::Group &g) {
        std::string name = g.group["name"].str();
        try {
            if (!g.group["acl"].null()) co_await api_->put("api/image-groups/" + seg(name) + "/acl", g.group["acl"]);
        } catch (const std::exception &e) { fail(S("PermissionsImageGroup.Label", {name}), describe_error(e)); }
        auto registered = (co_await api_->get("api/images" + query("group", name))).arr();
        for (auto &i : g.images) {
            std::string label = name + "\\" + i["fileName"].str();
            auto it = std::ranges::find_if(registered, [&](auto &r) { return same(r["fileName"].str(), i["fileName"].str()); });
            if (it == registered.end()) { fail(label, S("SDSDidNotRegisterCopied.Message")); continue; }
            std::string base = "api/images/" + (*it)["id"].str();
            try {
                Json body = Json::object({{"name", i["name"]}, {"description", i["description"].str()}, {"enabled", i["enabled"].b()}});
                if (!i["priorityDefaulted"].b()) body.set("priority", std::min<int64_t>(G_MAXINT32, i["priority"].i64()));
                co_await api_->patch(base, body);
                if (!i["acl"].null()) co_await api_->put(base + "/acl", i["acl"]);
                Json f = image_filters(i, label);
                if (!f.arr().empty()) co_await api_->put(base + "/filters", f);
                std::vector<std::string> extras;
                if (i["hasUnattend"].b()) extras.push_back(S("UnattendFile.Label"));
                if (!f.arr().empty()) extras.push_back(S("ImageFilterS.Label", {f.arr().size()}));
                std::string with = extras.empty() ? "" : S("With.Label", {extras.size() == 2 ? S("And.Label", {extras[0], extras[1]}) : extras[0]});
                good(S("InstallImage.Message", {i["name"].str(), label, with}));
            } catch (const std::exception &e) { fail(label, describe_error(e)); }
        }
        if (g.images.empty()) good(S("ImageGroupEmpty.Message", {name}));
        else if (g.images.size() < g.group["images"].arr().size()) {
            // Res.RWM still holds the files of the images left out; compacting drops them.
            try {
                Json job = co_await wait(co_await api_->post("api/image-groups/" + seg(name) + "/compact"));
                log(job["status"].str() == "Succeeded" ? Level::Info : Level::Note, S("ResRWMCompacted.Message", {name, value_text("JobStatus", job["status"].str())}));
            } catch (const std::exception &e) { log(Level::Note, S("ResRWMCouldNotCompacted.Message", {name, describe_error(e)})); }
        }
    }
    Task<> images() {
        auto existing = (co_await api_->get("api/image-groups")).arr();
        int64_t total = 0, before = 0;
        for (auto &g : o_.groups) total += g.group["bytes"].i64();
        for (auto &g : o_.groups) {
            check_stop();
            std::string name = g.group["name"].str();
            if (std::ranges::any_of(existing, [&](auto &e) { return same(e["name"].str(), name); })) skip(S("ImageGroupAlreadyExistsSDS.Message", {name}));
            else if (co_await copy_group(g, before, total)) co_await finish_group(g);
            before += g.group["bytes"].i64();
            percent(total == 0 ? 100 : before * 100 / total);
        }
    }
    Task<> boot_image() {
        try {
            std::string file = o_.boot["fileName"].str(), arch = o_.boot["architecture"].str();
            log(Level::Info, S("ServerCopyingBootImage.Message", {file, arch}));
            Json job = co_await api_->post("api/server/wds/boot-image", Json::object({{"architecture", arch}, {"fileName", file}}));
            job = co_await wait(job, [this](int64_t p) { percent(p); });
            need_success(job, "CopyJobEndedStatus.Message");
            good(S("BootImageNowSDSBoot.Message", {o_.boot["name"].str()}));
        } catch (const std::exception &e) { fail(S("BootImage.Label"), describe_error(e)); }
    }

    Json driver_filter(const std::string &group, const Json &f) {
        std::string type = known(f["type"].str(), {"Manufacturer", "Model", "ChassisType", "BiosVendor", "BiosVersion", "InstallImage", "OsVersion", "OsEdition", "OsLanguage"}), policy = f["policy"].str();
        if (type.empty()) { log(Level::Note, S("DriverGroupSDSHasNo.Message", {group, f["type"].str()})); return {}; }
        if (policy != "Include" && policy != "Exclude") { log(Level::Note, S("DriverGroupFilterUsesWDS.Message", {group, f["type"].str(), policy})); return {}; }
        std::vector<std::string> values;
        for (auto &v : f["values"].strings()) {
            if (type != "InstallImage") { values.push_back(v); continue; }
            std::string name; // WDS keeps the id of the image, SDS its name
            for (auto &g : inventory_["imageGroups"].arr()) for (auto &i : g["images"].arr()) if (same(i["id"].str(), v)) name = i["name"].str();
            if (name.empty()) log(Level::Note, S("DriverGroupInstallImageFilter.Message", {group, v}));
            else if (std::ranges::find(values, name) == values.end()) values.push_back(name);
        }
        if (values.empty()) { log(Level::Note, S("DriverGroupFilterHasNo.Message", {group, f["type"].str()})); return {}; }
        return Json::object({{"type", type}, {"policy", policy}, {"values", Json::array(values)}});
    }
    Task<> read_driver_groups() { for (auto &g : (co_await api_->get("api/driver-groups")).arr()) driver_groups_.insert(lower(g["name"].str())); }
    Task<> driver_groups() {
        co_await read_driver_groups();
        for (auto &g : o_.driver_groups) {
            check_stop();
            std::string name = g["name"].str();
            if (driver_groups_.contains(lower(name))) { skip(S("DriverGroupAlreadyExistsSDS.Message", {name})); continue; }
            try {
                Json filters(Json::Array{});
                for (auto &f : g["filters"].arr()) if (Json n = driver_filter(name, f); !n.null()) filters.push(n);
                co_await api_->post("api/driver-groups", Json::object({{"name", name}, {"enabled", g["enabled"].b(true)}, {"applicability", same(g["applicability"].str(), "All") ? "All" : "Matching"}, {"filters", filters}}));
                driver_groups_.insert(lower(name));
                good(S("DriverGroupFilterS.Message", {name, filters.arr().size()}));
            } catch (const std::exception &e) { fail(S("DriverGroup.Label", {name}), describe_error(e)); }
        }
    }
    Task<> driver_packages() {
        if (driver_groups_.empty()) co_await read_driver_groups();
        auto existing = (co_await api_->get("api/drivers")).arr();
        for (size_t n = 0; n < o_.packages.size(); n++) {
            check_stop();
            percent(int64_t(n * 100 / o_.packages.size()));
            const Json &p = o_.packages[n];
            std::string name = p["name"].str(), arch = architecture(p["architecture"].str());
            std::vector<std::string> groups;
            for (auto &g : p["groups"].strings()) if (driver_groups_.contains(lower(g))) groups.push_back(g);
            try {
                auto it = std::ranges::find_if(existing, [&](auto &d) {
                    return same(d["infName"].str(), basename_of(p["infPath"].str())) && same(d["version"].str(), p["version"].str()) && same(d["architecture"].str(), arch);
                });
                if (it != existing.end()) {
                    for (auto &g : groups) co_await api_->post("api/driver-groups/" + seg(g) + "/packages", Json::object({{"packageIds", Json::array({(*it)["id"].str()})}}));
                    skip(S("DriverPackageAlreadySDS.Message", {name, groups.empty() ? "" : S("Added.Label", {join(groups)})}));
                    continue;
                }
                Json job = co_await api_->post("api/drivers/import", Json::object({{"sourcePath", p["infPath"]}, {"architectures", arch.empty() ? Json() : Json::array({arch})}, {"driverGroups", Json::array(groups)}, {"enabled", p["enabled"].b()}}));
                need_success(co_await wait(job), "ImportJobEndedStatus.Message");
                good(S("DriverPackage.Message", {name, groups.empty() ? "" : S("In.Label", {join(groups)})}));
            } catch (const std::exception &e) { fail(S("DriverPackage.Label", {name}), describe_error(e)); }
        }
    }
    Task<> clients() {
        auto existing = (co_await api_->get("api/computers")).arr();
        for (auto &c : o_.clients) {
            check_stop();
            std::string name = trim(c["name"].str()), device = c["deviceId"].str(), label = S("Device.Label", {name, device});
            std::string mac = clean_mac(device), guid = mac.empty() ? clean_guid(replace_all(replace_all(device, "{", ""), "}", "")) : "";
            if (name.empty() || (mac.empty() && guid.empty())) { skip(S("NoNameNoMACAddress.Message", {label})); continue; }
            if (std::ranges::any_of(existing, [&](auto &e) {
                    return same(e["name"].str(), name) || (!mac.empty() && clean_mac(e["macAddress"].str()) == mac) || (!guid.empty() && same(clean_guid(e["smbiosGuid"].str()), guid));
                })) { skip(S("AlreadyKnownComputerSDS.Message", {label})); continue; }
            try {
                if (c["unattendXml"].null() && !trim(c["unattendFile"].str()).empty()) log(Level::Note, S("ClientUnattendFileCouldNot.Message", {label, c["unattendFile"].str()}));
                co_await api_->post("api/computers", Json::object({{"name", name}, {"macAddress", or_null(mac)}, {"smbiosGuid", or_null(guid)}, {"description", "Migrated from WDS"}, {"joinDomain", c["joinDomain"].b(true)},
                    {"domain", c["domain"]}, {"organizationalUnit", c["organizationalUnit"]}, {"user", c["user"]}, {"joinRights", c["joinRights"]}, {"referralServer", c["referralServer"]}, {"bootProgram", c["bootProgram"]},
                    {"bootImagePath", c["bootImagePath"]}, {"imageGroup", c["group"]}, {"clientUnattend", c["unattendXml"]}}));
                good(label + ".");
            } catch (const std::exception &e) { fail(label, describe_error(e)); }
        }
    }
    Task<> transmissions() {
        auto images = (co_await api_->get("api/images")).arr();
        for (auto &t : o_.transmissions) {
            check_stop();
            std::string label = S("Transmission.Label", {t["name"].str()});
            auto it = std::ranges::find_if(images, [&](auto &i) { return same(i["groupName"].str(), t["imageGroup"].str()) && same(i["fileName"].str(), t["fileName"].str()); });
            if (it == images.end()) { skip(S("ImageNotSDS.Message", {label, t["imageGroup"].str(), t["fileName"].str()})); continue; }
            try {
                co_await api_->post("api/multicast", Json::object({{"name", t["name"]}, {"installImageId", (*it)["id"]}, {"type", t["type"]}, {"startClientThreshold", t["clientThreshold"]}, {"startTimeUtc", t["startTime"]}}));
                good(label + ".");
            } catch (const std::exception &e) { fail(label, describe_error(e)); }
        }
    }
    Task<> stop_service() {
        try {
            Json r = co_await api_->send("POST", "api/server/wds/stop", {}, {}, 300);
            good(S("WDSServiceStoppedDisabledWDS.Message"));
            if (r["pxeServerRestarted"].b()) good(S("SharpPXEServiceWasRestartedCan.Message"));
            if (!r["warning"].str().empty()) fail(S("RestartingSharpPXEServiceRestartHand.Message"), r["warning"].str());
        } catch (const std::exception &e) { fail(S("StoppingWDSService.Label"), describe_error(e)); }
    }

public:
    std::function<void(Level, const std::string &)> message;
    std::function<void(const std::string &)> stage;
    std::function<void(int)> progress;
    size_t migrated = 0, skipped = 0, failed = 0;
    bool stop = false, stopped = false;
    Migrator(ClientPtr api, Json inventory, Options o) : api_(std::move(api)), inventory_(std::move(inventory)), o_(std::move(o)) {}

    Task<> run() {
        std::vector<std::pair<const char *, Task<> (Migrator::*)()>> work;
        if (o_.settings) work.push_back({"ServerSettings.Label", &Migrator::settings});
        if (o_.unattend) work.push_back({"ClientUnattendFiles.Label", &Migrator::unattend});
        if (!o_.groups.empty()) work.push_back({"ImageGroupsInstallImages.Label", &Migrator::images});
        if (!o_.boot.null()) work.push_back({"BootImage.Label", &Migrator::boot_image});
        if (!o_.driver_groups.empty()) work.push_back({"DriverGroups.Label", &Migrator::driver_groups});
        if (!o_.packages.empty()) work.push_back({"DriverPackages.Label", &Migrator::driver_packages});
        if (!o_.clients.empty()) work.push_back({"PrestagedDevices.Label", &Migrator::clients});
        if (!o_.transmissions.empty()) work.push_back({"MulticastTransmissions.Label", &Migrator::transmissions});
        if (o_.stop_wds) work.push_back({"WDSService.Label", &Migrator::stop_service});
        stages_ = std::max<size_t>(1, work.size());
        try {
            for (stage_ = 0; stage_ < work.size(); stage_++) {
                check_stop();
                stage(S(work[stage_].first));
                log(Level::Info, S(work[stage_].first));
                percent(0);
                auto step = work[stage_].second;
                Task<> running = (this->*step)(); // in one expression GCC 15 crashes
                co_await std::move(running);
            }
        } catch (const Cancelled &) { stopped = true; }
        if (stopped) log(Level::Note, S("MigrationStoppedWhatWasMigrated.Message"));
        else progress(100);
    }
};

std::string filters_text(const Json &filters) {
    std::vector<std::string> r;
    for (auto &f : filters.arr()) {
        std::string p = f["policy"].str();
        r.push_back(value_text("FilterType", f["type"].str()) + (p == "Exclude" ? " <> " : p == "Include" ? " = " : " " + p + " ") + join(f["values"].strings()));
    }
    return r.empty() ? "" : T("WdsMigrationWizard", "Filters.Label", {join(r, "; ")});
}

class WdsWizard : public Wizard {
    enum { Welcome, Inventory, Settings, Confirm, Run, Done };
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("WdsMigrationWizard", k, a); }
    ClientPtr api_;
    bool admin_, ready_ = false, running_ = false;
    Json inventory_;
    std::set<std::string> existing_;
    GtkWidget *checks_, *lists_, *notes_, *summary_, *stage_, *bar_, *result_, *done_, *save_, *boot_note_;
    GtkTextBuffer *log_;
    struct Group { Json group; Check check; std::vector<std::pair<Json, Check>> images; };
    std::vector<std::shared_ptr<Group>> groups_;
    using Items = std::vector<std::pair<Json, Check>>;
    Items driver_groups_, packages_, clients_, transmissions_;
    Check settings_, unattend_;
    Combo boot_;
    std::vector<Json> boots_;
    Switch stop_wds_;
    Options options_;
    std::unique_ptr<Migrator> migrator_;

    void check_note(const std::string &text, const char *css) {
        for (auto *c : {"dim-label", "success", "error"}) gtk_widget_remove_css_class(checks_, c);
        gtk_widget_add_css_class(checks_, css);
        gtk_label_set_text(GTK_LABEL(checks_), text.c_str());
    }
    // An expander with a check box for all of its rows.
    GtkWidget *section(const std::string &title, const std::string &subtitle, Items &into, const Json &list, std::function<Check(const Json &)> make_row) {
        GtkWidget *e = adw_expander_row_new();
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(e), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(e), title.c_str());
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(e), subtitle.c_str());
        into.clear();
        GtkWidget *all = gtk_check_button_new();
        gtk_check_button_set_active(GTK_CHECK_BUTTON(all), TRUE);
        gtk_widget_set_valign(all, GTK_ALIGN_CENTER);
        gtk_accessible_update_property(GTK_ACCESSIBLE(all), GTK_ACCESSIBLE_PROPERTY_LABEL, title.c_str(), -1);
        for (auto &i : list.arr()) {
            into.emplace_back(i, make_row(i));
            adw_expander_row_add_row(ADW_EXPANDER_ROW(e), into.back().second.row);
        }
        on(all, "toggled", [&into, all] { for (auto &[j, c] : into) c.set(gtk_check_button_get_active(GTK_CHECK_BUTTON(all))); });
        adw_expander_row_add_prefix(ADW_EXPANDER_ROW(e), all);
        return e;
    }
    void show_inventory() {
        while (GtkWidget *w = gtk_widget_get_first_child(lists_)) gtk_box_remove(GTK_BOX(lists_), w);
        auto put = [&](const std::string &title, std::vector<GtkWidget *> rows) {
            GtkWidget *g = group(title);
            for (auto *r : rows) add(g, r);
            if (rows.empty()) adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(g), escape(S("NoneWDS.Label")).c_str());
            gtk_box_append(GTK_BOX(lists_), g);
        };
        const Json &s = inventory_["settings"];
        settings_ = check_row(S("ServerSettings.Label"), escape(S("AnswerNamingLoggingMulticast.Label", {S(!s["answerClients"].b(true) ? "NoClients.Label" : s["answerOnlyKnownClients"].b() ? "KnownClients.Label" : "AllClients.Label"),
            s["namingPolicy"].str(S("Default.Label")), S(s["clientLoggingEnabled"].b() ? "On.Label" : "Off.Label"), s["multicastStart"].str(), s["multicastEnd"].str()})), true);
        unattend_ = {};
        std::vector<GtkWidget *> rows = {settings_.row};
        if (auto &u = inventory_["clientUnattend"].obj(); !u.empty()) {
            std::vector<std::string> n;
            for (auto &[k, v] : u) n.push_back(k);
            unattend_ = check_row(S("ClientUnattendFiles.Label"), escape(join(n)), true);
            rows.push_back(unattend_.row);
        }
        put(S("Server.Label"), rows);
        rows.clear();
        groups_.clear();
        for (auto &g : inventory_["imageGroups"].arr()) {
            auto p = std::make_shared<Group>();
            p->group = g;
            bool there = existing_.contains(lower(g["name"].str()));
            GtkWidget *e = adw_expander_row_new();
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(e), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(e), g["name"].str().c_str());
            adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(e), escape(there ? S("AlreadyExistsSDSSkipped.Label") : S("ImageSCopy.Label", {g["images"].arr().size(), format_bytes(g["bytes"].i64())})).c_str());
            p->check.check = gtk_check_button_new();
            p->check.set(!there);
            gtk_widget_set_sensitive(p->check.check, !there);
            gtk_widget_set_valign(p->check.check, GTK_ALIGN_CENTER);
            gtk_accessible_update_property(GTK_ACCESSIBLE(p->check.check), GTK_ACCESSIBLE_PROPERTY_LABEL, g["name"].str().c_str(), -1);
            adw_expander_row_add_prefix(ADW_EXPANDER_ROW(e), p->check.check);
            for (auto &i : g["images"].arr()) {
                std::string f = filters_text(i["filters"]);
                Check c = check_row(i["name"].str(), escape(i["fileName"].str() + ", " + i["architecture"].str() + (i["enabled"].b() ? "" : S("Disabled.Label")) + (i["hasUnattend"].b() ? S("Unattend.Label") : "") + (f.empty() ? "" : ", " + f)), !there);
                gtk_widget_set_sensitive(c.row, !there);
                Group *raw = p.get();
                c.changed([raw, c] { if (c.active()) raw->check.set(true); }); // an image needs its group
                adw_expander_row_add_row(ADW_EXPANDER_ROW(e), c.row);
                p->images.emplace_back(i, c);
            }
            p->check.changed([raw = p.get()] {
                if (!raw->check.active()) for (auto &[j, c] : raw->images) c.set(false);
                else if (std::ranges::none_of(raw->images, [](auto &i) { return i.second.active(); })) for (auto &[j, c] : raw->images) c.set(true);
            });
            groups_.push_back(p);
            rows.push_back(e);
        }
        put(S("ImageGroupsInstallImages.Label"), rows);
        rows.clear();
        auto count = [](const Json &l) { return std::to_string(l.arr().size()); };
        if (auto &l = inventory_["driverGroups"]; !l.arr().empty())
            rows.push_back(section(T("WdsMigrator", "DriverGroups.Label"), count(l), driver_groups_, l, [](const Json &g) {
                std::string f = filters_text(g["filters"]);
                return check_row(g["name"].str(), escape(S("PackageS.Label", {value_text("DriverApplicability", g["applicability"].str("Matched")), g["packageIds"].arr().size(), g["enabled"].b(true) ? "" : S("Disabled.Label"), f.empty() ? "" : ", " + f})), true);
            }));
        if (auto &l = inventory_["driverPackages"]; !l.arr().empty())
            rows.push_back(section(T("WdsMigrator", "DriverPackages.Label"), count(l), packages_, l, [](const Json &p) {
                auto g = p["groups"].strings();
                return check_row(p["name"].str(), escape(p["provider"].str() + " " + p["version"].str() + ", " + p["className"].str() + ", " + p["architecture"].str() + (g.empty() ? "" : S("In.Label", {join(g)}))), true);
            }));
        put(S("DriverGroupsDriverPackages.Label"), rows);
        rows.clear();
        if (auto &l = inventory_["clients"]; !l.arr().empty())
            rows.push_back(section(S("PrestagedDevices.Label"), count(l), clients_, l, [](const Json &c) {
                return check_row(c["name"].str(), escape(c["deviceId"].str() + (c["group"].str().empty() ? "" : S("Group2.Label", {c["group"].str()}))), true);
            }));
        put(S("PrestagedDevices.Label"), rows);
        rows.clear();
        if (auto &l = inventory_["transmissions"]; !l.arr().empty())
            rows.push_back(section(S("MulticastTransmissions.Label"), count(l), transmissions_, l, [](const Json &t) {
                return check_row(t["name"].str(), escape(t["imageGroup"].str() + "\\" + t["fileName"].str() + ", " + value_text("MulticastType", t["type"].str())), true);
            }));
        put(S("MulticastTransmissions.Label"), rows);
        auto notes = inventory_["warnings"].strings();
        notes.push_back(S("PendingDeviceRecordsAreNot.Message"));
        gtk_label_set_text(GTK_LABEL(notes_), ("•  " + join(notes, "\n•  ")).c_str());
        // Boot images, in the order that WDS shows them.
        boots_ = inventory_["bootImages"].arr();
        std::ranges::stable_sort(boots_, [](auto &a, auto &b) {
            auto key = [](const Json &x) { return std::tuple(!x["enabled"].b(), x["priority"].i64(), lower(x["name"].str())); };
            return key(a) < key(b);
        });
        std::vector<Choice> c = {{"", S("KeepCurrentSDSBootImage.Message")}};
        std::string preferred;
        for (size_t i = 0; i < boots_.size(); i++) {
            auto &b = boots_[i];
            c.push_back({std::to_string(i), b["name"].str() + "  (" + b["architecture"].str() + ", " + b["fileName"].str() + ", " + format_bytes(b["size"].i64()) + (b["enabled"].b() ? "" : S("Disabled.Label")) + ")"});
            if (preferred.empty() && b["enabled"].b() && b["architecture"].str() == "x64") preferred = std::to_string(i); // SDS boots x64 clients with it
        }
        boot_.fill(c);
        boot_.set(preferred);
        gtk_label_set_text(GTK_LABEL(boot_note_), (boots_.empty() ? S("WDSHasNoBootImages.Message") : S("SDSServesOneBootImage.Message", {boots_.size()})).c_str());
    }
    static std::vector<Json> chosen(const Items &items) {
        std::vector<Json> r;
        for (auto &[j, c] : items) if (c.active()) r.push_back(j);
        return r;
    }
    void read_options() {
        options_ = {};
        options_.settings = settings_.active();
        options_.unattend = unattend_.check && unattend_.active();
        options_.stop_wds = stop_wds_.active();
        for (auto &g : groups_) if (g->check.active()) options_.groups.push_back({g->group, chosen(g->images)});
        int64_t n;
        if (whole_number(boot_.value(), n)) options_.boot = boots_[size_t(n)];
        options_.driver_groups = chosen(driver_groups_);
        options_.packages = chosen(packages_);
        options_.clients = chosen(clients_);
        options_.transmissions = chosen(transmissions_);
    }
    std::string describe() const {
        const Options &o = options_;
        std::vector<std::string> l = {S(o.settings ? "ReplaceSDSServerSettingsWDS.Message" : "KeepSDSServerSettings.Message")};
        auto names = [](const std::vector<Json> &v) { std::vector<std::string> r; for (auto &i : v) r.push_back(i["name"].str()); return join(r); };
        if (o.unattend) {
            std::vector<std::string> n;
            for (auto &[k, v] : inventory_["clientUnattend"].obj()) n.push_back(k);
            l.push_back(S("SetClientUnattendFiles.Message", {join(n)}));
        }
        if (!o.groups.empty()) {
            int64_t bytes = 0;
            size_t images = 0;
            for (auto &g : o.groups) { bytes += g.group["bytes"].i64(); images += g.images.size(); }
            l.push_back(S("CopyImageGroupSInstall.Message", {o.groups.size(), images, format_bytes(bytes)}));
            for (auto &g : o.groups) l.push_back("      " + g.group["name"].str() + ": " + names(g.images));
        }
        l.push_back(o.boot.null() ? S("KeepSDSBootImage.Message") : S("MakeSDSBootImage.Message", {o.boot["name"].str()}));
        if (!o.driver_groups.empty()) l.push_back(S("CreateDriverGroupSTheir.Message", {o.driver_groups.size(), names(o.driver_groups)}));
        if (!o.packages.empty()) l.push_back(S("ImportDriverPackageSInto.Message", {o.packages.size()}));
        if (!o.clients.empty()) l.push_back(S("AddPrestagedDeviceSAs.Message", {o.clients.size()}));
        if (!o.transmissions.empty()) l.push_back(S("CreateMulticastTransmissionS.Message", {o.transmissions.size()}));
        if (o.stop_wds) l.push_back(S("StopWDSServiceSetDisabled.Message"));
        return join(l, "\n");
    }
    void append_log(Level level, const std::string &text) {
        GDateTime *n = g_date_time_new_now_local();
        char *t = g_date_time_format(n, "%H:%M:%S  ");
        const char *key = level == Level::Good ? "OK.Label" : level == Level::Note ? "NOTE.Label" : level == Level::Error ? "ERROR.Label" : nullptr;
        std::string prefix = key ? S(key) + " " : "";
        while (g_utf8_strlen(prefix.c_str(), -1) < 9) prefix += " ";
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(log_, &end);
        gtk_text_buffer_insert(log_, &end, (t + prefix + text + "\n").c_str(), -1);
        g_free(t);
        g_date_time_unref(n);
    }
    std::string log_text() const {
        GtkTextIter a, z;
        gtk_text_buffer_get_bounds(log_, &a, &z);
        char *t = gtk_text_buffer_get_text(log_, &a, &z, FALSE);
        std::string s = t;
        g_free(t);
        return s;
    }
    void migrate() {
        running_ = ran = true;
        gtk_button_set_label(GTK_BUTTON(cancel_button), S("Stop.Label").c_str());
        set_next(L("WdsMigrationWizard", "btnNext.Text"), false);
        migrator_ = std::make_unique<Migrator>(api_, inventory_, options_);
        migrator_->message = [this](Level l, const std::string &t) { append_log(l, t); };
        migrator_->stage = [this](const std::string &t) { gtk_label_set_text(GTK_LABEL(stage_), t.c_str()); };
        migrator_->progress = [this](int p) { gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), p / 100.0); };
        launch([this]() -> Task<> {
            std::string problem;
            try { co_await migrator_->run(); }
            catch (const std::exception &e) { problem = describe_error(e); }
            running_ = false;
            Migrator &m = *migrator_;
            const char *css = "success";
            std::string text;
            if (!problem.empty()) {
                append_log(Level::Error, S("MigrationStopped.Label", {problem}));
                gtk_label_set_text(GTK_LABEL(stage_), S("MigrationFailed.Label").c_str());
                text = S("MigrationStoppedErrorSeeLog.Message");
                css = "error";
            } else {
                gtk_label_set_text(GTK_LABEL(stage_), S(m.stopped ? "MigrationStopped2.Label" : "MigrationFinished.Label").c_str());
                text = S("ItemSMigratedSkippedFailed.Message", {m.migrated, m.skipped, m.failed});
                if (m.failed) css = "error";
                else if (m.skipped || m.stopped) css = "warning";
            }
            for (auto *w : {result_, done_}) {
                gtk_label_set_text(GTK_LABEL(w), text.c_str());
                gtk_widget_add_css_class(w, css);
            }
            gtk_widget_set_visible(save_, TRUE);
            gtk_widget_set_visible(cancel_button, FALSE); // nothing is left to cancel
            set_next(L("WdsMigrationWizard", "btnNext.Text"));
        });
    }

public:
    bool ran = false;
    WdsWizard(ClientPtr api, bool admin) : Wizard("WdsMigrationWizard", 720, 680), api_(std::move(api)), admin_(admin) {
        checks_ = label("", "dim-label");
        step(S("lblWelcomeTitle.Text"), "", pref_page({label(S("lblWelcome.Text")), checks_}));
        lists_ = vbox(24);
        notes_ = label("", "dim-label");
        step(S("ChooseWhatMigrate.Label"), S("ChooseWhichPartsWDSServer.Message"), pref_page({label(S("lblInventory.Text")), lists_, notes_}));
        boot_ = combo(L("WdsMigrationWizard", "lblBootImage.Text"), {});
        boot_note_ = label("", "dim-label");
        stop_wds_ = switch_row(S("chkStopWds.Text"));
        step(S("Options.Label"), S("ChooseBootImageWhatHappens.Message"), pref_page({group("", "", {boot_.row}), boot_note_, group("", "", {stop_wds_.row}), label(S("lblStopWdsNote.Text"), "dim-label")}));
        summary_ = label("");
        selectable(summary_);
        step(S("ReadyMigrate.Label"), S("ReviewChangesWizardAboutMake.Message"), pref_page({label(S("lblConfirm.Text"), "dim-label"), summary_}), S("Migrate.Label"));
        stage_ = label("", "heading");
        bar_ = gtk_progress_bar_new();
        result_ = label("");
        GtkWidget *text = gtk_text_view_new();
        log_ = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
        gtk_text_view_set_editable(GTK_TEXT_VIEW(text), FALSE);
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(text), TRUE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
        margins(text, 6);
        // New lines stay in view.
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(log_, &end);
        GtkTextMark *mark = gtk_text_buffer_create_mark(log_, nullptr, &end, FALSE);
        on(log_, "changed", [text, mark] { gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(text), mark); });
        GtkWidget *s = scrolled(text), *box = vbox(12, {stage_, bar_, s, result_});
        gtk_widget_add_css_class(s, "card");
        margins(box, 18);
        step(S("Migrating.Label"), S("WizardBringingWDSServerOver.Message"), box);
        done_ = label("");
        save_ = text_button(S("btnSaveLog.Text"), [this] {
            launch([this]() -> Task<> {
                GDateTime *n = g_date_time_new_now_local();
                char *t = g_date_time_format(n, "WDS migration %Y-%m-%d %H%M.txt");
                std::string name = t;
                g_free(t);
                g_date_time_unref(n);
                std::string to = co_await save_file(root, S("SaveMigrationLog.Label"), name, filters(S("TextFilesTxtTxtAll.Message")));
                if (!to.empty()) write_file(to, std::string(gtk_label_get_text(GTK_LABEL(done_))) + "\n\n" + log_text(), 0644);
            });
        });
        gtk_widget_set_visible(save_, FALSE);
        gtk_widget_set_halign(save_, GTK_ALIGN_START);
        step(S("lblDoneTitle.Text"), "", pref_page({done_, save_, label(S("lblDoneNext.Text"), "dim-label")}), S("Finish.Label"));
    }
    void entered(size_t n) override {
        if (n == Welcome) {
            set_next(L("WdsMigrationWizard", "btnNext.Text"), ready_);
            if (!ready_) launch([this]() -> Task<> {
                std::string host = api_->endpoint.host;
                check_note(S("Checking.Message", {host}), "dim-label");
                std::vector<std::string> problems;
                if (!admin_) problems.push_back(S("YourSDSAccountNotSDS.Message"));
                try {
                    Json w = co_await api_->get("api/server/wds");
                    if (!w["running"].b()) problems.push_back(S(w["installed"].b() ? "WDSServiceWDSServerNotRunning.Message" : "HasNoWindowsDeploymentServices.Message", {host}));
                } catch (const ApiError &e) { problems.push_back(e.status == 404 ? S("SDSServerTooOldMigrate.Message", {host}) : describe_error(e)); }
                ready_ = problems.empty();
                if (ready_) check_note(S("RunsWDSSDSYouAre.Message", {host}), "success");
                else check_note(S("MigrationCannotStart.Label", {"•  " + join(problems, "\n•  ")}), "error");
                set_next(L("WdsMigrationWizard", "btnNext.Text"), ready_);
            });
        }
        if (n == Run) migrate();
    }
    bool can_go_back(size_t n) override { return n > Welcome && n < Run; }
    Task<size_t> leave(size_t n) override {
        if (n == Welcome) {
            check_note(S("ReadingWDSServerCanTake.Message"), "dim-label");
            try {
                inventory_ = co_await api_->send("GET", "api/server/wds/inventory", {}, {}, 300);
                existing_.clear();
                for (auto &g : (co_await api_->get("api/image-groups")).arr()) existing_.insert(lower(g["name"].str()));
            } catch (const std::exception &e) {
                check_note("", "dim-label");
                throw std::runtime_error(S("WDSServerCouldNotRead.Message", {describe_error(e)}));
            }
            show_inventory();
            check_note(S("WDSServerWasRead.Message"), "success");
        } else if (n == Settings) {
            read_options();
            gtk_label_set_text(GTK_LABEL(summary_), describe().c_str());
        }
        co_return n + 1;
    }
    bool may_close() override {
        if (!running_) return Wizard::may_close();
        // It cannot be left halfway: stop it, and wait for the current step.
        if (!migrator_->stop) launch([this]() -> Task<> {
            if (!co_await ask(root, S("StopMigration.Label"), S("StopMigrationAfterCurrentStep.Message"), S("Stop.Label"), true) || !running_) co_return;
            migrator_->stop = true;
            gtk_label_set_text(GTK_LABEL(stage_), S("StoppingAfterCurrentStep.Message").c_str());
        });
        return false;
    }
};
} // namespace

Task<bool> wds_migration_wizard(GtkWidget *parent, ClientPtr api, bool admin) {
    auto d = make<WdsWizard>(std::move(api), admin);
    (void)co_await d->run(parent);
    co_return d->ran;
}

} // namespace sds
