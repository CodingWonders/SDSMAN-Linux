// Dialogs of computers, pending devices, multicast and jobs.
#include "parts.h"
#include <Xm/XmAll.h>
#include <algorithm>

using ui::Tone;

namespace {
Options architectureChoices(const std::string &any) {
    Options o{{"", any}};
    for (auto &a : enums::architectures) o.emplace_back(a, a);
    return o;
}
Options imageChoices(const Json &images, const std::string &group, const std::string &none) {
    Options o{{"", none}};
    for (auto &i : images.items())
        if (group.empty() || sameText(i.str("groupName"), group)) o.emplace_back(std::to_string(i.num("id")), group.empty() ? i.str("groupName") + ": " + i.str("name") : i.str("name"));
    std::sort(o.begin() + 1, o.end(), [](auto &a, auto &b) { return lower(a.second) < lower(b.second); });
    return o;
}
Json numberOrNull(const std::string &text) {
    auto n = parseInteger(text);
    return n ? Json(*n) : Json();
}
} // namespace

Task<bool> addComputerWizard(ClientPtr api) {
    const char *s = "ComputerAddWizard";
    auto t = [s](const char *key) { return tr(s, key); };
    enum { Welcome, Identity, Domain, Deployment, Unattend, Review, Done };
    Wizard w(t("Form.Text"));
    auto intro = [&](ui::Box &box, const char *key) { box.add(ui::label(box.form, t(key), ui::Font::Body, Tone::Muted, 95)); };

    ui::Box &welcome = w.page(t("lblWelcomeTitle.Text"));
    welcome.add(ui::label(welcome.form, t("lblWelcome.Text"), ui::Font::Body, Tone::Normal, 95));
    welcome.add(ui::label(welcome.form, t("lblWelcomeNext.Text")));

    ui::Box &identity = w.page(t("IdentifyComputer.Label"), t("ChooseNameHowSDSRecognizes.Message"));
    intro(identity, "lblIdentityIntro.Text");
    ui::Fields who(identity.form);
    who.text("name", t("lblName.Text")).choice("architecture", t("lblArchitecture.Text"), architectureChoices(t("Any.Label"))).text("macAddress", t("lblMacAddress.Text"), "", "00-11-22-33-44-55");
    who.text("smbiosGuid", t("SMBIOSGUID.Label"), "", "4C4C4544-0051-3510-8052-B4C04F4A3132").text("description", t("lblDescription.Text")).done();
    identity.add(who.form());

    ui::Box &domain = w.page(t("lblDomain.Text"), t("ChooseWhetherComputerJoinsDomain.Message"));
    ui::Fields where(domain.form);
    where.check("joinDomain", t("chkJoinDomain.Text"), false).text("domain", t("lblDomain.Text"), "", t("ExampleContosoCom.Label")).text("organizationalUnit", t("lblOrganizationalUnit.Text"), "", t("ExampleOUComputersDCContoso.Message"));
    where.text("user", t("lblUser.Text")).choice("joinRights", t("lblJoinRights.Text"), describeValues("JoinRights", enums::joinRights), "JoinOnly").note(t("lblDomainNote.Text")).done();
    where.setEnabled("domain", false);
    where.onChange("joinDomain", [&] { where.setEnabled("domain", where.checked("joinDomain")); });
    domain.add(where.form());

    ui::Box &deployment = w.page(t("BootInstallImages.Label"), t("ChooseWhatComputerBootsWhich.Message"));
    intro(deployment, "lblDeploymentNote.Text");
    ui::Fields boot(deployment.form);
    boot.text("referralServer", t("lblReferralServer.Text")).text("bootProgram", t("lblBootProgram.Text")).text("bootImagePath", t("lblBootImagePath.Text"));
    boot.choice("imageGroup", t("lblImageGroup.Text"), {{"", t("AllGroups.Label")}}).choice("installImageId", t("lblInstallImage.Text"), {{"", t("None.Label")}}).done();
    deployment.add(boot.form());
    Json images;
    boot.onChange("imageGroup", [&] { boot.setOptions("installImageId", imageChoices(images, boot.str("imageGroup"), t("None.Label")), boot.str("installImageId")); });

    ui::Box &unattendPage = w.page(t("ClientUnattend.Label"), t("AutomateWindowsSetupComputer.Message"));
    intro(unattendPage, "lblUnattendIntro.Text");
    UnattendField unattend(unattendPage.form, true);
    unattendPage.add(unattend.form());

    ui::Box &review = w.page(t("ReadyAddComputer.Label"), t("ReviewYourChoices.Message"));
    review.add(ui::label(review.form, t("lblReview.Text")));
    Widget summary = ui::textArea(review.form, "", 14, false, false);
    review.add(XtParent(summary), true);

    ui::Box &done = w.page(t("lblDoneTitle.Text"));
    Widget outcome = done.add(ui::label(done.form, " ", ui::Font::Body, Tone::Normal, 95));
    Widget another = done.add(ui::toggle(done.form, t("chkAddAnother.Text"), false));
    done.add(ui::label(done.form, t("lblDoneNext.Text")));

    bool added = false, listed = false;
    w.nextText = [&](int page) { return page == Review ? t("Add.Label") : page == Done ? t("Finish.Label") : std::string(); };
    w.shown = [&](int page) { if (page == Done) ui::enable(w.dialog.cancel, false); };
    w.next = [&](int page) -> Task<int> {
        if (page == Welcome) co_return Identity;
        if (page == Identity) {
            std::string name = who.str("name");
            if (name.empty()) throw std::runtime_error(t("EnterComputerName.Message"));
            bool good = name.size() <= 15 && std::all_of(name.begin(), name.end(), [](char c) { return isalnum(static_cast<unsigned char>(c)) || c == '-'; });
            if (!good || std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; })) throw std::runtime_error(t("ComputerNameCanHaveUp.Message"));
            std::string mac, guid;
            if (!who.str("macAddress").empty() && (mac = normalizeMac(who.str("macAddress"))).empty()) throw std::runtime_error(t("MACAddressMustHave12.Message"));
            if (!who.str("smbiosGuid").empty()) {
                guid = normalizeGuid(who.str("smbiosGuid"));
                if (guid.empty()) throw std::runtime_error(t("SMBIOSGUIDMustLookLike.Message"));
                if (guid.find_first_not_of("0-") == std::string::npos || guid.find_first_not_of("Ff-") == std::string::npos) throw std::runtime_error(t("SMBIOSGUIDDoesNotIdentify.Message"));
            }
            if (mac.empty() && guid.empty()) throw std::runtime_error(t("EnterMACAddressSMBIOSGUID.Message"));
            Json others = co_await api->get("api/computers");
            for (auto &o : others.items()) {
                if (sameText(o.str("name"), name)) throw std::runtime_error(trf(s, "SDSAlreadyHasComputerNamed.Message", o.str("name")));
                if (!mac.empty() && normalizeMac(o.str("macAddress")) == mac) throw std::runtime_error(trf(s, "AlreadyUsesMACAddress.Message", o.str("name")));
                if (!guid.empty() && normalizeGuid(o.str("smbiosGuid")) == guid) throw std::runtime_error(trf(s, "AlreadyUsesSMBIOSGUID.Message", o.str("name")));
            }
            co_return Domain;
        }
        if (page == Domain) {
            if (!listed) {
                std::string failure;
                try {
                    Json groups = co_await api->get("api/image-groups");
                    images = co_await api->get("api/images");
                    Options o{{"", t("AllGroups.Label")}};
                    for (auto &g : groups.items()) o.emplace_back(g.str("name"), g.str("name"));
                    boot.setOptions("imageGroup", o, "");
                    boot.setOptions("installImageId", imageChoices(images, "", t("None.Label")), "");
                    listed = true;
                } catch (const std::exception &e) { failure = describeError(e); }
                if (!failure.empty()) co_await ui::inform(trf(s, "ImageGroupsCouldNotRead.Message", failure), ui::Kind::Warning);
            }
            co_return Deployment;
        }
        if (page == Deployment) co_return Unattend;
        if (page == Unattend) {
            std::string text;
            auto line = [&](const std::string &label, const std::string &value) { if (!value.empty()) text += label + ": " + value + "\n"; };
            std::string name = who.str("name");
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(toupper(c)); });
            line(t("Name.Label"), name);
            line(t("lblMacAddress.Text"), who.str("macAddress"));
            line(t("SMBIOSGUID.Label"), who.str("smbiosGuid"));
            line(t("lblArchitecture.Text"), who.str("architecture").empty() ? t("Any2.Label") : who.str("architecture"));
            line(t("Description.Label"), who.str("description"));
            text += "\n";
            line(t("JoinDomain.Label"), !where.checked("joinDomain") ? t("No.Label") : where.str("domain").empty() ? t("YesDefaultDomainServer.Message") : where.str("domain"));
            line(t("OrganizationalUnit.Label"), where.str("organizationalUnit"));
            if (!where.str("user").empty()) line(t("MayDeployed.Label"), where.str("user") + " (" + describeValue("JoinRights", where.str("joinRights")) + ")");
            text += "\n";
            line(t("lblReferralServer.Text"), boot.str("referralServer"));
            line(t("lblBootProgram.Text"), boot.str("bootProgram"));
            line(t("BootImage.Label"), boot.str("bootImagePath"));
            line(t("ImageGroup.Label"), boot.str("imageGroup").empty() ? t("AllGroups2.Label") : boot.str("imageGroup"));
            for (auto &i : images.items()) if (std::to_string(i.num("id")) == boot.str("installImageId")) line(t("PreselectedImage.Label"), i.str("groupName") + ": " + i.str("name"));
            line(t("ClientUnattend.Label"), unattend.xml.empty() ? t("OneServer.Label") : t("SpecificComputer.Label"));
            ui::setText(summary, text);
            co_return Review;
        }
        if (page == Review) {
            Json body;
            who.each([&](auto &k, Json v) { body.set(k, v); });
            where.each([&](auto &k, Json v) { body.set(k, v); });
            boot.each([&](auto &k, Json v) { body.set(k, v); });
            if (!where.checked("joinDomain")) body.set("domain", Json());
            body.set("installImageId", numberOrNull(boot.str("installImageId"))).set("clientUnattend", Json::orNull(unattend.xml));
            Json made = co_await api->post("api/computers", body);
            added = true;
            std::string name = made.str("name").empty() ? who.str("name") : made.str("name"), sync = made.str("directorySync");
            bool failed = sync == "Failed";
            ui::setTone(outcome, failed ? Tone::Warn : Tone::Normal);
            ui::setLabel(outcome, failed ? trf(s, "WasAddedSDSButNot.Message", name, made.str("directoryError"), "\n") : trf(s, "WasAddedSDSWillRecognize.Message", name, sync == "InSync" ? t("SDSActiveDirectory.Label") : ""), 95);
            ui::setToggle(another, false);
            co_return Done;
        }
        if (!ui::isSet(another)) co_return Wizard::Finish;
        for (const char *k : {"name", "macAddress", "smbiosGuid", "description"}) who.set(k, "");
        co_return Identity;
    };
    co_await w.run();
    co_return added;
}

Task<bool> computerProperties(ClientPtr api, Json computer, bool admin, bool showUnattend) {
    const char *s = "ComputerPropertiesDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    Json images;
    std::string imagesProblem;
    try { images = co_await api->get("api/images"); } catch (const std::exception &e) { imagesProblem = describeError(e); }
    std::string path = "api/computers/" + seg(computer.num("id"));

    ui::Dialog d(trf(s, "Properties.Label", computer.str("name")), true);
    ui::Tabs tabs(d.body.form);
    d.body.add(tabs.widget, true);
    ui::Fields general(tabs.page(t("tpGeneral.Text")), 28), boot(tabs.page(t("tpBoot.Text")), 28);
    general.text("name", tr("ComputerAddWizard", "Name.Label"), computer.str("name")).text("macAddress", t("lblMacCaption.Text"), computer.str("macAddress")).text("smbiosGuid", t("lblGuidCaption.Text"), computer.str("smbiosGuid"));
    general.choice("architecture", t("lblArchitectureCaption.Text"), architectureChoices(t("Any.Label")), computer.str("architecture")).text("description", t("lblDescriptionCaption.Text"), computer.str("description"));
    std::string origin = computer.str("origin");
    general.info(t("lblOriginCaption.Text"), origin == "Prestaged" ? t("Prestaged.Label") : origin == "Approved" ? t("ApprovedPendingDevice.Label") : origin == "ActiveDirectory" ? t("ActiveDirectory.Label") : origin);
    general.info(t("lblLastSeenCaption.Text"), computer.str("lastSeenUtc").empty() ? t("Never.Label") : formatDate(computer.str("lastSeenUtc"), true));
    general.info(t("lblCreatedCaption.Text"), formatDate(computer.str("createdUtc"), true)).info(t("lblModifiedCaption.Text"), formatDate(computer.str("modifiedUtc"), true)).done();
    attachPage(general.form());

    Options choices = imageChoices(images, "", t("None.Label"));
    std::string current = computer.has("installImageId") ? std::to_string(computer.num("installImageId")) : "";
    if (!current.empty() && std::none_of(choices.begin(), choices.end(), [&](auto &c) { return c.first == current; })) choices.emplace_back(current, t("ImageNoLongerExists.Message"));
    boot.note(t("lblBootIntro.Text"), Tone::Muted, 95).text("referralServer", t("lblReferralCaption.Text"), computer.str("referralServer")).text("bootProgram", t("lblBootProgramCaption.Text"), computer.str("bootProgram"));
    boot.text("bootImagePath", t("lblBootImageCaption.Text"), computer.str("bootImagePath")).text("imageGroup", t("lblImageGroupCaption.Text"), computer.str("imageGroup")).choice("installImageId", t("lblInstallImageCaption.Text"), choices, current);
    if (!imagesProblem.empty()) boot.note(trf(s, "InstallImagesCouldNotRead.Message", imagesProblem), Tone::Bad, 95);
    boot.done();
    attachPage(boot.form());

    Widget unattendTab = tabs.page(t("tpUnattend.Text"));
    ui::Box unattendPage(unattendTab, true, 8, 8);
    unattendPage.add(ui::label(unattendTab, t("lblUnattendIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    UnattendField unattend(unattendTab, admin, [api, path] { return api->xml(path + "/unattend"); });
    unattend.show(computer.flag("hasClientUnattend"), t("StoredServer.Label"));
    unattendPage.add(unattend.form());
    unattendPage.done();

    ui::Fields domain(tabs.page(t("tpDomain.Text")), 28);
    domain.check("joinDomain", t("chkJoinDomain.Text"), computer.flag("joinDomain")).text("domain", t("lblDomainCaption.Text"), computer.str("domain")).text("organizationalUnit", t("lblOuCaption.Text"), computer.str("organizationalUnit")).text("user", t("lblUserCaption.Text"), computer.str("user"));
    domain.choice("joinRights", t("lblJoinRightsCaption.Text"), describeValues("JoinRights", enums::joinRights), computer.str("joinRights").empty() ? "JoinOnly" : computer.str("joinRights"));
    std::string sync = computer.str("directorySync");
    domain.info(t("lblSyncCaption.Text"), sync == "InSync" ? t("Sync.Label") : sync == "Failed" ? t("Failed.Label") : t("NotApplicable.Label"), sync == "Failed" ? Tone::Bad : Tone::Normal);
    domain.info(t("lblDnCaption.Text"), computer.str("distinguishedName"));
    if (!computer.str("directoryError").empty()) domain.info(t("lblDirectoryErrorCaption.Text"), computer.str("directoryError"), Tone::Bad);
    domain.done();
    attachPage(domain.form());
    auto update = [&] { for (const char *k : {"domain", "organizationalUnit", "user", "joinRights"}) domain.setEnabled(k, domain.checked("joinDomain") && admin); };
    domain.onChange("joinDomain", update);
    update();
    jsonPage(tabs, computer);
    if (!admin) {
        for (const char *k : {"name", "macAddress", "smbiosGuid", "description"}) XtVaSetValues(general.input(k), XmNeditable, False, nullptr);
        for (const char *k : {"referralServer", "bootProgram", "bootImagePath", "imageGroup"}) XtVaSetValues(boot.input(k), XmNeditable, False, nullptr);
        general.setEnabled("architecture", false);
        boot.setEnabled("installImageId", false);
        domain.setEnabled("joinDomain", false);
    }

    auto saved = std::make_shared<bool>(false);
    auto collect = [&] {
        Json body;
        general.each([&](auto &k, Json v) { body.set(k, v); });
        boot.each([&](auto &k, Json v) { body.set(k, v); });
        domain.each([&](auto &k, Json v) { body.set(k, v); });
        return body.set("installImageId", numberOrNull(boot.str("installImageId")));
    };
    std::string before = collect().dump();
    applyButtons(d, admin, saved, [&]() -> Task<> {
        if (general.str("name").empty()) throw std::runtime_error(t("EnterNameComputer.Message"));
        Json body = collect();
        std::string now = body.dump();
        if (now == before && !unattend.dirty) co_return;
        std::string xml = unattend.xml;
        if (xml.empty() && unattend.has) {
            auto stored = co_await api->xml(path + "/unattend");
            if (stored) xml = *stored;
        }
        body.set("clientUnattend", Json::orNull(xml));
        co_await api->put(path, body);
        before = now;
        unattend.dirty = false;
    });
    d.width = 720;
    d.height = 580;
    if (showUnattend) runLater(100, [gone = d.gone(), w = tabs.widget, unattendTab] { if (!*gone) XmTabStackSelectTab(unattendTab, True); (void)w; });
    co_await d.run();
    co_return *saved;
}

Task<Batch> deleteComputers(ClientPtr api, std::vector<Json> computers) {
    const char *s = "ComputerDeleteDialog";
    Batch b;
    Strings names;
    for (auto &c : computers) names.push_back(c.str("name"));
    bool one = names.size() == 1;
    ui::Dialog d(one ? trf(s, "Delete.Label", names[0]) : trf(s, "DeleteComputers.Label", names.size()), false, ui::Kind::Warning);
    if (one) d.body.add(ui::label(d.body.form, names[0], ui::Font::Bold));
    d.body.add(ui::label(d.body.form, one ? tr(s, "lblLead.Text") : trf(s, "DeletingTheseComputersRemovesTheir.Message", join(names)), ui::Font::Body, Tone::Normal, 80));
    Widget directory = d.body.add(ui::toggle(d.body.form, tr(s, one ? "chkDeleteFromDirectory.Text" : "AlsoDeleteActiveDirectoryObjects.Message"), false));
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.accept = [&]() -> Task<bool> {
        std::string end = ui::isSet(directory) ? "?deleteFromDirectory=true" : "";
        co_await runAll(computers, b.changed, "name", [&, end](Json c) -> Task<> { co_await api->remove("api/computers/" + seg(c.num("id")) + end); });
        co_return true;
    };
    b.ok = co_await d.run();
    co_return b;
}

Task<Batch> approveDevices(ClientPtr api, std::vector<Json> devices) {
    const char *s = "DeviceApproveDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    Batch b;
    bool all = devices.empty();
    size_t count = devices.size();
    ui::Dialog d(all ? t("ApproveEveryPendingDevice.Label") : count == 1 ? trf(s, "ApproveRequest.Label", devices[0].num("requestId")) : trf(s, "ApproveRequests.Label", count));
    std::string server = t("ServerDefault.Label");
    ui::Fields f(d.body.form);
    f.text("name", t("lblComputerName.Text"), "", t("NamedNamingPolicy.Label")).text("user", t("lblUser.Text"), "", t("ComputerNameJoinRights.Message")).choice("joinRights", t("lblJoinRights.Text"), describeValues("JoinRights", enums::joinRights, server.c_str()));
    f.choice("joinDomain", t("lblJoinDomain.Text"), {{"", server}, {"true", t("Yes.Label")}, {"false", t("No.Label")}}).text("domain", t("lblDomain.Text")).text("organizationalUnit", t("lblOrganizationalUnit.Text")).text("referralServer", t("lblReferralServer.Text"));
    f.text("bootProgram", t("lblBootProgram.Text")).text("bootImagePath", t("lblBootImagePath.Text")).text("imageGroup", t("lblImageGroup.Text")).text("message", t("lblMessage.Text")).done();
    f.setEnabled("name", count == 1);
    d.body.add(f.form());
    d.buttons(t("btnOk.Text"), t("btnCancel.Text"));
    d.width = 620;
    d.accept = [&]() -> Task<bool> {
        Json body;
        f.each([&](auto &k, Json v) { body.set(k, v); });
        std::string joins = f.str("joinDomain");
        body.set("joinDomain", joins.empty() ? Json() : Json(joins == "true"));
        if (all) {
            Json approved = co_await api->post("api/pending-devices/approve-all", body);
            b.message = trf(s, "ApprovedDeviceS.Message", approved.size());
        } else {
            co_await runAll(devices, b.changed, "requestId", [&, body](Json i) -> Task<> { co_await api->post("api/pending-devices/" + seg(i.num("requestId")) + "/approve", body); });
            b.message = count == 1 ? t("RequestApproved.Message") : trf(s, "RequestsApproved.Message", count);
        }
        co_return true;
    };
    b.ok = co_await d.run();
    co_return b;
}

Task<Batch> rejectDevices(ClientPtr api, std::vector<Json> devices) {
    const char *s = "DeviceRejectDialog";
    Batch b;
    bool one = devices.size() == 1;
    ui::Dialog d(one ? trf(s, "RejectRequest.Label", devices[0].num("requestId")) : trf(s, "RejectRequests.Label", devices.size()));
    ui::Fields f(d.body.form);
    f.text("message", tr(s, one ? "lblMessage.Text" : "MessageClients.Label")).done();
    d.body.add(f.form());
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 520;
    d.accept = [&]() -> Task<bool> {
        Json body;
        body.set("message", f.value("message"));
        co_await runAll(devices, b.changed, "requestId", [&, body](Json i) -> Task<> { co_await api->post("api/pending-devices/" + seg(i.num("requestId")) + "/reject", body); });
        co_return true;
    };
    b.ok = co_await d.run();
    co_return b;
}

Task<> pendingDeviceProperties(Json v) {
    const char *s = "PendingDevicePropertiesDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    ui::Dialog d(trf(s, "RequestProperties.Label", v.num("requestId")), true);
    ui::Tabs tabs(d.body.form);
    d.body.add(tabs.widget, true);
    ui::Fields general(tabs.page(t("tpGeneral.Text")), 30), approval(tabs.page(t("tpApproval.Text")), 30);
    general.info(t("lblRequestId.Text"), std::to_string(v.num("requestId"))).info(t("lblReportedName.Text"), v.str("reportedName")).info(t("lblMacAddress.Text"), v.str("macAddress")).info(t("lblSmbiosGuid.Text"), v.str("smbiosGuid"));
    general.info(t("lblArchitecture.Text"), v.str("architecture")).info(t("lblIpAddress.Text"), v.str("ipAddress")).info(t("lblFirstSeen.Text"), formatDate(v.str("firstSeenUtc"))).info(t("lblLastSeen.Text"), formatDate(v.str("lastSeenUtc"))).done();
    approval.info(t("lblStatus.Text"), describeValue("PendingStatus", v.str("status"))).info(t("lblDecided.Text"), formatDate(v.str("decidedUtc"))).info(t("lblDecidedBy.Text"), v.str("decidedBy")).info(t("lblMessage.Text"), v.str("message"));
    approval.info(t("lblComputerId.Text"), v.has("computerId") ? std::to_string(v.num("computerId")) : "").done();
    attachPage(general.form());
    attachPage(approval.form());
    jsonPage(tabs, v);
    d.buttons("", t("btnClose.Text"));
    d.width = 580;
    d.height = 420;
    co_await d.run();
}

Task<bool> newTransmission(ClientPtr api, std::vector<Json> images) {
    const char *s = "MulticastCreateDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    Options o;
    for (auto &i : images) o.emplace_back(std::to_string(i.num("id")), i.str("groupName") + " / " + i.str("name") + " (" + i.str("architecture") + ")");
    ui::Dialog d(t("Form.Text"));
    ui::Fields f(d.body.form, 30);
    std::string suggested = images[0].str("name");
    f.choice("installImageId", t("lblInstallImage.Text"), o, o[0].first).text("name", t("lblTransmissionName.Text"), suggested);
    f.choice("type", t("lblTransmissionType.Text"), {{"AutoCast", t("WhenFirstClientAsksImage.Message")}, {"ScheduledCast", t("NumberClientsTimeScheduledCast.Message")}}, "AutoCast");
    f.number("startClientThreshold", t("lblStartClientThreshold.Text")).date("startTimeUtc", t("lblStartTime.Text")).done();
    d.body.add(f.form());
    auto update = [&] { for (const char *k : {"startClientThreshold", "startTimeUtc"}) f.setEnabled(k, f.str("type") == "ScheduledCast"); };
    f.onChange("type", update);
    update();
    f.onChange("installImageId", [&] {
        if (f.str("name") != suggested) return;
        for (auto &i : images) if (std::to_string(i.num("id")) == f.str("installImageId")) suggested = i.str("name");
        f.set("name", suggested);
    });
    d.buttons(t("btnOk.Text"), t("btnCancel.Text"));
    d.width = 660;
    d.accept = [&]() -> Task<bool> {
        bool scheduled = f.str("type") == "ScheduledCast";
        Json body;
        body.set("name", f.value("name")).set("installImageId", numberOrNull(f.str("installImageId"))).set("type", f.value("type"));
        body.set("startClientThreshold", scheduled ? f.value("startClientThreshold") : Json()).set("startTimeUtc", scheduled ? f.value("startTimeUtc") : Json());
        co_await api->post("api/multicast", body);
        co_return true;
    };
    co_return co_await d.run();
}

// ---------------------------------------------------------------- Jobs
namespace {
std::string words(const std::string &name) {
    if (name.empty()) return tr("JobPropertiesDialog", "Job.Label");
    Strings parts{""};
    for (size_t i = 0; i < name.size(); ++i) {
        if (i && isupper(static_cast<unsigned char>(name[i])) && !isupper(static_cast<unsigned char>(name[i - 1]))) parts.push_back("");
        parts.back() += name[i];
    }
    Strings out;
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string p = lower(parts[i]);
        if (p == "utc") continue;
        if (p == "wds" || p == "id" || p == "guid" || p == "inf") for (auto &c : p) c = char(toupper(static_cast<unsigned char>(c)));
        else if (i == 0) p = std::string(1, char(toupper(static_cast<unsigned char>(parts[0][0])))) + parts[0].substr(1);
        out.push_back(p);
    }
    return join(out, " ");
}
std::string firstText(const Json &entry, std::initializer_list<const char *> names) {
    for (auto n : names) if (!entry.str(n).empty()) return entry.str(n);
    return "";
}
void append(std::string &text, const std::string &name, const Json &v, size_t level) {
    std::string indent(level * 4, ' ');
    if (v.isNull()) return;
    if (v.isArray()) {
        text += indent + (name.empty() ? tr("JobPropertiesDialog", "Items.Label") : words(name)) + ": " + std::to_string(v.size()) + "\n";
        for (auto &item : v.items()) {
            std::string title = item.isObject() ? firstText(item, {"displayName", "name", "inf", "file", "fileName", "path"}) : "";
            if (title.empty()) { append(text, "", item, level + 1); continue; }
            std::string detail = firstText(item, {"reason", "error", "folderName", "fileName"});
            text += indent + "    " + title + (detail.empty() || detail == title ? "" : " (" + detail + ")") + "\n";
        }
    } else if (v.isObject()) {
        if (!name.empty()) text += indent + words(name) + ":\n";
        for (auto &[k, x] : v.members()) append(text, k, x, name.empty() ? level : level + 1);
    } else {
        std::string value = v.isBool() ? tr("JobPropertiesDialog", v.text() == "true" ? "Yes.Label" : "No.Label") : v.isInt() && lower(name).find("bytes") != std::string::npos ? formatBytes(v.integer()) : lower(name).ends_with("utc") ? formatDate(v.text()) : v.text();
        text += indent + (name.empty() ? "" : words(name) + ": ") + value + "\n";
    }
}
std::string describeResult(const Json &job) {
    Json r = jobResult(job);
    if (r.isNull()) {
        if (!trim(job.str("resultJson")).empty() && trim(job.str("resultJson")) != "null") return job.str("resultJson");
        return tr("JobPropertiesDialog", job.str("status") == "Failed" ? "JobFailedHasNoResult.Message" : jobFinished(job) ? "JobReportedNoResult.Message" : "ResultAppearsWhenJobEnds.Message");
    }
    std::string text;
    append(text, "", r, 0);
    return trim(text);
}
std::string describeDuration(const Json &job) {
    const char *s = "JobPropertiesDialog";
    auto from = parseUtc(job.str("startedUtc")), to = parseUtc(job.str("completedUtc"));
    if (!from) return tr(s, "NotStarted.Label");
    double span = (to ? *to : nowSeconds()) - *from;
    int64_t n = int64_t(span);
    if (span < 1) return tr(s, "LessThanSecond.Label");
    if (n < 60) return std::to_string(n) + " s";
    return n < 3600 ? trf(s, "MinS.Label", n / 60, n % 60) : trf(s, "HMin.Label", n / 3600, n / 60 % 60);
}
} // namespace

Task<> jobProperties(ClientPtr api, std::vector<Json> jobs) {
    const char *s = "JobPropertiesDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    ui::Dialog d(t("Form.Text"), true);
    ui::Tabs tabs(d.body.form);
    d.body.add(tabs.widget, true);
    ui::Fields f(tabs.page(t("tpGeneral.Text")), 26);
    const std::vector<std::pair<const char *, const char *>> lines{{"type", "lblType.Text"}, {"description", "lblDescription.Text"}, {"status", "lblStatus.Text"}, {"stage", "lblStage.Text"}, {"requestedBy", "lblRequestedBy.Text"}, {"created", "lblCreated.Text"},
        {"started", "lblStarted.Text"}, {"completed", "lblCompleted.Text"}, {"duration", "lblDuration.Text"}, {"id", "lblJobId.Text"}};
    for (auto &[k, l] : lines) { f.text(k, t(l)); XtVaSetValues(f.input(k), XmNeditable, False, nullptr); }
    f.multiline("error", t("lblError.Text"), "", 4, false, false, false).done();
    attachPage(f.form());
    Widget result = ui::textArea(tabs.page(t("tpResult.Text")), "", 12, false, false);
    fill(XtParent(result));
    Widget details = ui::textArea(tabs.page(t("tpAllSettings.Text")), "", 12, false);
    fill(XtParent(details));
    size_t index = 0;
    Widget previous = nullptr, next = nullptr;
    std::string shown;
    auto show = [&] {
        const Json &j = jobs[index];
        std::string kind = hasText("Values", "JobType." + j.str("type")) ? describeValue("JobType", j.str("type")) : words(j.str("type"));
        std::string status = describeValue("JobStatus", j.str("status"));
        auto orNotYet = [&](const char *k) { return j.str(k).empty() ? t("NotYet.Label") : formatDate(j.str(k)); };
        f.set("type", kind);
        f.set("description", j.str("description"));
        f.set("status", jobFinished(j) ? status : status + ", " + describeJobProgress(j));
        f.set("stage", j.str("stage"));
        f.set("requestedBy", j.str("requestedBy"));
        f.set("created", formatDate(j.str("createdUtc")));
        f.set("started", orNotYet("startedUtc"));
        f.set("completed", orNotYet("completedUtc"));
        f.set("duration", describeDuration(j));
        f.set("id", j.str("id"));
        f.set("error", j.str("error"));
        if (std::string now = j.dump(); now != shown) {
            shown = now;
            Json all = j, r = jobResult(j);
            if (!r.isNull()) { all.remove("resultJson"); all.set("result", r); }
            ui::setText(result, describeResult(j));
            ui::setText(details, all.dump(2));
        }
        std::string title = jobs.size() > 1 ? trf(s, "Properties.Label", kind, index + 1, jobs.size()) : trf(s, "Properties2.Label", kind);
        d.setTitle(title);
        ui::enable(previous, index > 0);
        ui::enable(next, index + 1 < jobs.size());
    };
    if (jobs.size() > 1) {
        previous = d.extraButton(t("btnPrevious.Text"), [&] { if (index) { --index; show(); } });
        next = d.extraButton(t("btnNext.Text"), [&] { if (index + 1 < jobs.size()) { ++index; show(); } });
    }
    show();
    d.buttons("", t("btnClose.Text"));
    d.width = 680;
    d.height = 560;
    // Follows the job that is shown while it runs; ends with the dialog.
    auto ended = std::make_shared<bool>(false);
    spawn([&, api, ended]() -> Task<> {
        auto over = ended; // the captures by reference are gone after the dialog
        while (true) {
            co_await delay(2000);
            if (*over) co_return;
            if (jobFinished(jobs[index])) continue;
            std::string id = jobs[index].str("id");
            Json latest;
            try { latest = co_await api->get("api/jobs/" + seg(id)); } catch (const std::exception &) {}
            if (*over) co_return;
            if (latest.isNull()) continue;
            for (auto &j : jobs) if (j.str("id") == id) j = latest;
            show();
        }
    });
    co_await d.run();
    *ended = true;
}
