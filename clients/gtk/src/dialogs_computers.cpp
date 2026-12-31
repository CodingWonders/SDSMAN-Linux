// SPDX-License-Identifier: GPL-3.0-or-later
#include "dialogs.hpp"
#include "page.hpp"
#include <algorithm>

namespace sds {
namespace {

std::vector<Choice> any_architecture(const std::string &any) { return {{"", any}, {"x86", "x86"}, {"amd64", "amd64"}, {"arm64", "arm64"}}; }

// ---- Add a computer ----

class ComputerWizard : public Wizard {
    enum { Welcome, Identity, Domain, Deployment, Unattend, Review, Done };
    ClientPtr api_;
    Entry name_, mac_, guid_, description_, domain_, ou_, user_, referral_, program_, boot_image_;
    Combo architecture_, rights_, group_, image_;
    Switch join_, another_;
    std::unique_ptr<UnattendRow> unattend_;
    GtkWidget *review_, *done_, *done_next_;
    std::vector<Json> images_;
    bool loaded_ = false;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ComputerAddWizard", k, a); }

    [[noreturn]] static void refuse(const Entry &e, const std::string &text) {
        e.error(true);
        gtk_widget_grab_focus(e.row);
        throw std::runtime_error(text);
    }
    void fill_images() {
        std::string g = group_.value();
        std::vector<Choice> c = {{"", S("None.Label")}};
        for (auto &i : images_)
            if (g.empty() || same(i["groupName"].str(), g)) c.push_back({i["id"].str(), g.empty() ? i["groupName"].str() + ": " + i["name"].str() : i["name"].str()});
        std::string now = image_.value();
        bool there = std::ranges::any_of(c, [&](auto &x) { return x.value == now; });
        image_.fill(c);
        image_.set(there ? now : "");
    }
    Task<> check_identity() {
        std::string name = name_.trimmed(), mac, guid;
        if (name.empty()) refuse(name_, S("EnterComputerName.Message"));
        bool letters = std::ranges::all_of(name, [](char c) { return g_ascii_isalnum(c) || c == '-'; }), digits = std::ranges::all_of(name, [](char c) { return g_ascii_isdigit(c); });
        if (name.size() > 15 || !letters || digits) refuse(name_, S("ComputerNameCanHaveUp.Message"));
        if (!mac_.trimmed().empty() && (mac = clean_mac(mac_.text())).empty()) refuse(mac_, S("MACAddressMustHave12.Message"));
        if (!guid_.trimmed().empty()) {
            if ((guid = lower(clean_guid(guid_.text()))).empty()) refuse(guid_, S("SMBIOSGUIDMustLookLike.Message"));
            // Firmware reports these when it has no GUID; the server ignores them.
            if (guid.find_first_not_of("0-") == std::string::npos || guid.find_first_not_of("f-") == std::string::npos) refuse(guid_, S("SMBIOSGUIDDoesNotIdentify.Message"));
        }
        if (mac.empty() && guid.empty()) refuse(mac_, S("EnterMACAddressSMBIOSGUID.Message"));
        for (auto &o : (co_await api_->get("api/computers")).arr()) {
            std::string other = o["name"].str();
            if (same(other, name)) refuse(name_, S("SDSAlreadyHasComputerNamed.Message", {other}));
            if (!mac.empty() && clean_mac(o["macAddress"].str()) == mac) refuse(mac_, S("AlreadyUsesMACAddress.Message", {other}));
            if (!guid.empty() && lower(clean_guid(o["smbiosGuid"].str())) == guid) refuse(guid_, S("AlreadyUsesSMBIOSGUID.Message", {other}));
        }
    }
    std::string describe() const {
        std::string s;
        auto line = [&](const std::string &caption, const std::string &value) { if (!value.empty()) s += caption + ": " + value + "\n"; };
        char *upper = g_utf8_strup(name_.trimmed().c_str(), -1);
        line(S("Name.Label"), upper);
        g_free(upper);
        line(S("lblMacAddress.Text"), mac_.trimmed());
        line(S("SMBIOSGUID.Label"), guid_.trimmed());
        line(S("lblArchitecture.Text"), architecture_.value().empty() ? S("Any2.Label") : architecture_.value());
        line(S("Description.Label"), description_.trimmed());
        s += "\n";
        line(S("JoinDomain.Label"), !join_.active() ? S("No.Label") : domain_.trimmed().empty() ? S("YesDefaultDomainServer.Message") : domain_.trimmed());
        line(S("OrganizationalUnit.Label"), ou_.trimmed());
        if (!user_.trimmed().empty()) line(S("MayDeployed.Label"), user_.trimmed() + " (" + rights_.text() + ")");
        s += "\n";
        line(S("lblReferralServer.Text"), referral_.trimmed());
        line(S("lblBootProgram.Text"), program_.trimmed());
        line(S("BootImage.Label"), boot_image_.trimmed());
        line(S("ImageGroup.Label"), group_.value().empty() ? S("AllGroups2.Label") : group_.value());
        if (!image_.value().empty()) line(S("PreselectedImage.Label"), image_.text());
        line(S("ClientUnattend.Label"), S(unattend_->xml.empty() ? "OneServer.Label" : "SpecificComputer.Label"));
        return trim(s);
    }

public:
    int added = 0;
    explicit ComputerWizard(ClientPtr api) : Wizard("ComputerAddWizard"), api_(std::move(api)) {
        welcome();
        name_ = entry(S("lblName.Text"));
        mac_ = entry(S("lblMacAddress.Text"));
        guid_ = entry("SMBIOS GUID");
        architecture_ = combo(S("lblArchitecture.Text"), any_architecture(S("Any.Label")));
        description_ = entry(S("lblDescription.Text"));
        step(S("IdentifyComputer.Label"), S("ChooseNameHowSDSRecognizes.Message"),
             pref_page({group("", "", {name_.row}), group("", S("lblIdentityIntro.Text"), {mac_.row, guid_.row}), group("", "", {architecture_.row, description_.row})}));
        join_ = switch_row(S("chkJoinDomain.Text"), "", true);
        domain_ = entry(S("lblDomain.Text"));
        ou_ = entry(S("lblOrganizationalUnit.Text"));
        user_ = entry(S("lblUser.Text"));
        rights_ = combo(S("lblJoinRights.Text"), value_choices("JoinRights", {"JoinOnly", "Full"}), "JoinOnly");
        g_object_bind_property(join_.row, "active", domain_.row, "sensitive", G_BINDING_SYNC_CREATE);
        step(S("lblDomain.Text"), S("ChooseWhetherComputerJoinsDomain.Message"),
             pref_page({group("", S("lblDomainNote.Text"), {join_.row, domain_.row, ou_.row}), group("", "", {user_.row, rights_.row})}));
        referral_ = entry(S("lblReferralServer.Text"));
        program_ = entry(S("lblBootProgram.Text"));
        boot_image_ = entry(S("lblBootImagePath.Text"));
        group_ = combo(S("lblImageGroup.Text"), {{"", S("AllGroups.Label")}});
        image_ = combo(S("lblInstallImage.Text"), {{"", S("None.Label")}});
        group_.changed([this] { fill_images(); });
        step(S("BootInstallImages.Label"), S("ChooseWhatComputerBootsWhich.Message"),
             pref_page({group("", S("lblDeploymentNote.Text"), {referral_.row, program_.row, boot_image_.row}), group("", "", {group_.row, image_.row})}));
        unattend_ = std::make_unique<UnattendRow>(S("ClientUnattend.Label"), S("OneServer.Label"), S("SelectClientUnattend.Label"), "ComputerAddWizard");
        unattend_->problem = [this](const std::string &p) { show_error(p); };
        GtkWidget *p = step(S("ClientUnattend.Label"), S("AutomateWindowsSetupComputer.Message"), pref_page({group("", S("lblUnattendIntro.Text"), {unattend_->row})}));
        accept_files(p, {"xml"}, [this](std::string f) { unattend_->load(f); });
        review_ = label("");
        selectable(review_);
        step(S("ReadyAddComputer.Label"), S("ReviewYourChoices.Message"), pref_page({label(S("lblReview.Text"), "dim-label"), review_}), S("Add.Label"));
        done_ = label("");
        another_ = switch_row(S("chkAddAnother.Text"));
        done_next_ = label("", "dim-label");
        auto show = [this] {
            gtk_label_set_text(GTK_LABEL(done_next_), S(another_.active() ? "EnterNextComputerClickNext.Message" : "lblDoneNext.Text").c_str());
            if (at == Done) set_next(another_.active() ? L("ComputerAddWizard", "btnNext.Text") : S("Finish.Label"));
        };
        on(another_.row, "notify::active", show);
        show();
        step(S("lblDoneTitle.Text"), "", pref_page({done_, group("", "", {another_.row}), done_next_}), S("Finish.Label"));
    }
    bool can_go_back(size_t n) override { return n > Welcome && n < Done; }
    void entered(size_t n) override {
        gtk_widget_set_visible(cancel_button, n != Done);
        if (n != Deployment || loaded_) return;
        launch([this]() -> Task<> {
            try {
                auto groups = (co_await api_->get("api/image-groups")).arr();
                images_ = (co_await api_->get("api/images")).arr();
                std::vector<Choice> c = {{"", S("AllGroups.Label")}};
                for (auto &g : groups) c.push_back({g["name"].str(), g["name"].str()});
                group_.fill(c);
                group_.set("");
                fill_images();
                loaded_ = true;
            } catch (const std::exception &e) { show_error(S("ImageGroupsCouldNotRead.Message", {describe_error(e)})); }
        });
    }
    Task<size_t> leave(size_t n) override {
        if (n == Identity) co_await check_identity();
        else if (n == Unattend) gtk_label_set_text(GTK_LABEL(review_), describe().c_str());
        else if (n == Review) {
            int64_t id = 0;
            bool image = whole_number(image_.value(), id);
            Json c = co_await api_->post("api/computers", Json::object({{"name", name_.trimmed()}, {"macAddress", or_null(mac_.trimmed())}, {"smbiosGuid", or_null(guid_.trimmed())},
                {"architecture", or_null(architecture_.value())}, {"description", or_null(description_.trimmed())}, {"joinDomain", join_.active()},
                {"domain", join_.active() ? or_null(domain_.trimmed()) : Json()}, {"organizationalUnit", or_null(ou_.trimmed())}, {"user", or_null(user_.trimmed())}, {"joinRights", rights_.value()},
                {"referralServer", or_null(referral_.trimmed())}, {"bootProgram", or_null(program_.trimmed())}, {"bootImagePath", or_null(boot_image_.trimmed())},
                {"imageGroup", or_null(group_.value())}, {"installImageId", image ? Json(id) : Json()}, {"clientUnattend", or_null(unattend_->xml)}}));
            added++;
            std::string name = c["name"].str(name_.trimmed()), sync = c["directorySync"].str();
            gtk_widget_remove_css_class(done_, "warning");
            if (sync == "Failed") {
                gtk_widget_add_css_class(done_, "warning");
                gtk_label_set_text(GTK_LABEL(done_), S("WasAddedSDSButNot.Message", {name, c["directoryError"].str(), "\n"}).c_str());
            } else gtk_label_set_text(GTK_LABEL(done_), S("WasAddedSDSWillRecognize.Message", {name, sync == "InSync" ? S("SDSActiveDirectory.Label") : ""}).c_str());
            another_.set(false);
        } else if (n == Done && another_.active()) {
            for (auto &e : {name_, mac_, guid_, description_}) e.set("");
            co_return Identity;
        }
        co_return n + 1;
    }
};

// ---- Properties of a computer ----

class ComputerDialog : public TabDialog {
    ClientPtr api_;
    Json computer_;
    bool editable_;
    Entry name_, mac_, guid_, description_, domain_, ou_, user_, referral_, program_, boot_image_, group_;
    Combo architecture_, rights_, image_;
    Switch join_, use_unattend_;
    std::unique_ptr<UnattendRow> file_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("ComputerPropertiesDialog", k, a); }
    static std::string C(const char *k) { return L("ComputerPropertiesDialog", k); }

    void fill_images(const std::vector<Json> *images) {
        std::string now = computer_["installImageId"].str();
        std::vector<Choice> c = {{"", S("None.Label")}};
        if (images) for (auto &i : *images) c.push_back({i["id"].str(), i["groupName"].str() + ": " + i["name"].str()});
        std::sort(c.begin() + 1, c.end(), [](auto &a, auto &b) { return lower(a.text) < lower(b.text); });
        if (!now.empty() && std::ranges::none_of(c, [&](auto &x) { return x.value == now; })) c.push_back({now, S(images ? "ImageNoLongerExists.Message" : "Loading.Message")});
        image_.fill(c);
        image_.set(now);
    }

public:
    ComputerDialog(ClientPtr api, Json c, bool editable, bool unattend)
        : TabDialog(S("Properties.Label", {c["name"].str()}), editable ? T("ImageGroupEditDialog", "Save.Label") : "", 700), api_(std::move(api)), computer_(std::move(c)), editable_(editable) {
        const Json &m = computer_;
        name_ = entry(T("ComputerAddWizard", "Name.Label"), m["name"].str());
        mac_ = entry(C("lblMacCaption.Text"), m["macAddress"].str());
        guid_ = entry(C("lblGuidCaption.Text"), m["smbiosGuid"].str());
        architecture_ = combo(C("lblArchitectureCaption.Text"), any_architecture(S("Any.Label")), m["architecture"].str());
        description_ = entry(C("lblDescriptionCaption.Text"), m["description"].str());
        std::string origin = m["origin"].str();
        origin = origin == "Prestaged" ? S("Prestaged.Label") : origin == "Approved" ? S("ApprovedPendingDevice.Label") : origin == "ActiveDirectory" ? S("ActiveDirectory.Label") : origin;
        tab(S("tpGeneral.Text"), "document-properties-symbolic",
            pref_page({group("", "", {name_.row, mac_.row, guid_.row, architecture_.row, description_.row}),
                       group("", "", {info_row(C("lblOriginCaption.Text"), origin), info_row(C("lblLastSeenCaption.Text"), m["lastSeenUtc"].null() ? S("Never.Label") : format_date(m["lastSeenUtc"].str())),
                                      info_row(C("lblCreatedCaption.Text"), format_date(m["createdUtc"].str())), info_row(C("lblModifiedCaption.Text"), format_date(m["modifiedUtc"].str()))})}));
        referral_ = entry(C("lblReferralCaption.Text"), m["referralServer"].str());
        program_ = entry(C("lblBootProgramCaption.Text"), m["bootProgram"].str());
        boot_image_ = entry(C("lblBootImageCaption.Text"), m["bootImagePath"].str());
        group_ = entry(C("lblImageGroupCaption.Text"), m["imageGroup"].str());
        image_ = combo(C("lblInstallImageCaption.Text"), {});
        fill_images(nullptr);
        tab(S("tpBoot.Text"), "network-server-symbolic", pref_page({group("", S("lblBootIntro.Text"), {referral_.row, program_.row, boot_image_.row, group_.row, image_.row})}));
        use_unattend_ = switch_row(C("chkUnattend.Text"), "", m["hasClientUnattend"].b());
        file_ = std::make_unique<UnattendRow>(C("lblUnattendFileCaption.Text"), m["hasClientUnattend"].b() ? S("StoredServer.Label") : "", S("SelectClientUnattendFile.Label"), "ComputerPropertiesDialog", editable);
        file_->problem = [this](const std::string &p) { show_error(p); };
        file_->changed = [this] { if (!file_->xml.empty()) use_unattend_.set(true); };
        g_object_bind_property(use_unattend_.row, "active", file_->row, "sensitive", G_BINDING_SYNC_CREATE);
        GtkWidget *page = pref_page({group("", S("lblUnattendIntro.Text"), {use_unattend_.row, file_->row})});
        if (editable) accept_files(page, {"xml"}, [this](std::string f) { file_->load(f); });
        tab(S("tpUnattend.Text"), "text-x-generic-symbolic", page);
        join_ = switch_row(C("chkJoinDomain.Text"), "", m["joinDomain"].b());
        domain_ = entry(C("lblDomainCaption.Text"), m["domain"].str());
        ou_ = entry(C("lblOuCaption.Text"), m["organizationalUnit"].str());
        user_ = entry(C("lblUserCaption.Text"), m["user"].str());
        rights_ = combo(C("lblJoinRightsCaption.Text"), {{"JoinOnly", C("rbJoinOnly.Text")}, {"Full", C("rbFullRights.Text")}}, m["joinRights"].str("JoinOnly"));
        for (auto *w : {domain_.row, ou_.row, user_.row, rights_.row}) if (editable) g_object_bind_property(join_.row, "active", w, "sensitive", G_BINDING_SYNC_CREATE);
        std::string sync = m["directorySync"].str();
        GtkWidget *ad = group("", "", {info_row(C("lblSyncCaption.Text"), S(sync == "InSync" ? "Sync.Label" : sync == "Failed" ? "Failed.Label" : "NotApplicable.Label")), info_row(C("lblDnCaption.Text"), m["distinguishedName"].str())});
        if (!m["directoryError"].str().empty()) {
            GtkWidget *e = info_row(C("lblDirectoryErrorCaption.Text"), m["directoryError"].str());
            gtk_widget_add_css_class(e, "error");
            add(ad, e);
        }
        tab(S("tpDomain.Text"), "network-workgroup-symbolic", pref_page({group("", "", {join_.row, domain_.row, ou_.row, user_.row, rights_.row}), ad}));
        json_tab("ComputerPropertiesDialog", m);
        for (auto &e : {name_, mac_, guid_, description_, domain_, ou_, user_, referral_, program_, boot_image_, group_}) gtk_editable_set_editable(GTK_EDITABLE(e.row), editable);
        for (auto *w : {architecture_.row, image_.row, use_unattend_.row, join_.row}) gtk_widget_set_sensitive(w, editable);
        if (!editable) gtk_widget_set_sensitive(rights_.row, FALSE);
        if (unattend) adw_view_stack_set_visible_child(tabs, page);
    }
    void opened() override {
        launch([this]() -> Task<> {
            try {
                auto images = (co_await api_->get("api/images")).arr();
                std::string now = image_.value();
                fill_images(&images);
                image_.set(now);
            } catch (const std::exception &e) { show_error(S("InstallImagesCouldNotRead.Message", {describe_error(e)})); }
        });
    }
    Task<> accept() override {
        std::string base = "api/computers/" + computer_["id"].str();
        if (name_.trimmed().empty()) { name_.error(true); throw std::runtime_error(S("EnterNameComputer.Message")); }
        Json unattend;
        if (use_unattend_.active()) {
            if (!file_->xml.empty()) unattend = file_->xml;
            else if (!computer_["hasClientUnattend"].b()) throw std::runtime_error(S("SelectClientUnattendFileComputer.Message"));
            else if (auto t = co_await api_->optional_text(base + "/unattend")) unattend = *t; // PUT replaces everything
        }
        int64_t id = 0;
        bool image = whole_number(image_.value(), id);
        co_await api_->put(base, Json::object({{"name", name_.trimmed()}, {"macAddress", or_null(mac_.trimmed())}, {"smbiosGuid", or_null(guid_.trimmed())}, {"architecture", or_null(architecture_.value())},
            {"description", or_null(description_.trimmed())}, {"joinDomain", join_.active()}, {"domain", or_null(domain_.trimmed())}, {"organizationalUnit", or_null(ou_.trimmed())}, {"user", or_null(user_.trimmed())},
            {"joinRights", rights_.value()}, {"referralServer", or_null(referral_.trimmed())}, {"bootProgram", or_null(program_.trimmed())}, {"bootImagePath", or_null(boot_image_.trimmed())},
            {"imageGroup", or_null(group_.trimmed())}, {"installImageId", image ? Json(id) : Json()}, {"clientUnattend", unattend}}));
        close(true);
    }
};

// ---- Pending devices ----

std::string request_name(const Json &d) { return d["requestId"].str(); }

class ApproveDialog : public Dialog {
    ClientPtr api_;
    std::optional<std::vector<Json>> items_;
    Entry name_, user_, domain_, ou_, referral_, program_, boot_image_, group_, message_;
    Combo rights_, join_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("DeviceApproveDialog", k, a); }

public:
    Outcome outcome;
    ApproveDialog(ClientPtr api, std::optional<std::vector<Json>> items)
        : Dialog(!items ? S("ApproveEveryPendingDevice.Label") : items->size() == 1 ? S("ApproveRequest.Label", {request_name((*items)[0])}) : S("ApproveRequests.Label", {items->size()}), S("btnOk.Text"), 520, 480),
          api_(std::move(api)), items_(std::move(items)) {
        bool one = items_ && items_->size() == 1;
        name_ = entry(S("lblComputerName.Text") + " (" + S("NamedNamingPolicy.Label") + ")");
        gtk_widget_set_sensitive(name_.row, one); // one name does not fit several computers
        user_ = entry(S("lblUser.Text") + " (" + S("ComputerNameJoinRights.Message") + ")");
        message_ = entry(S("lblMessage.Text"));
        rights_ = combo(S("lblJoinRights.Text"), value_choices("JoinRights", {"JoinOnly", "Full"}, S("ServerDefault.Label")));
        join_ = combo(S("lblJoinDomain.Text"), {{"", S("ServerDefault.Label")}, {"true", S("Yes.Label")}, {"false", S("No.Label")}});
        domain_ = entry(S("lblDomain.Text"));
        ou_ = entry(S("lblOrganizationalUnit.Text"));
        referral_ = entry(S("lblReferralServer.Text"));
        program_ = entry(S("lblBootProgram.Text"));
        boot_image_ = entry(S("lblBootImagePath.Text"));
        group_ = entry(S("lblImageGroup.Text"));
        GtkWidget *more = adw_expander_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(more), S("lnkMore.Text").c_str());
        for (auto *r : {rights_.row, join_.row, domain_.row, ou_.row, referral_.row, program_.row, boot_image_.row, group_.row}) adw_expander_row_add_row(ADW_EXPANDER_ROW(more), r);
        content(pref_page({group("", "", {name_.row, user_.row, message_.row}), group("", "", {more})}));
    }
    Task<> accept() override {
        Json body = Json::object({{"name", or_null(name_.trimmed())}, {"user", or_null(user_.trimmed())}, {"joinRights", or_null(rights_.value())},
                                  {"joinDomain", join_.value().empty() ? Json() : Json(join_.value() == "true")}, {"domain", or_null(domain_.trimmed())}, {"organizationalUnit", or_null(ou_.trimmed())},
                                  {"referralServer", or_null(referral_.trimmed())}, {"bootProgram", or_null(program_.trimmed())}, {"bootImagePath", or_null(boot_image_.trimmed())},
                                  {"imageGroup", or_null(group_.trimmed())}, {"message", or_null(message_.trimmed())}});
        if (!items_) {
            Json done = co_await api_->post("api/pending-devices/approve-all", body);
            outcome.message = S("ApprovedDeviceS.Message", {done.arr().size()});
        } else {
            size_t n = items_->size();
            co_await each(*items_, "requestId", [&](const Json &d) -> Task<> { co_await api_->post("api/pending-devices/" + request_name(d) + "/approve", body); }, &outcome.changed);
            outcome.message = n == 1 ? S("RequestApproved.Message") : S("RequestsApproved.Message", {n});
        }
        close(true);
    }
};

class RejectDialog : public Dialog {
    ClientPtr api_;
    std::vector<Json> items_;
    Entry message_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("DeviceRejectDialog", k, a); }

public:
    Outcome outcome;
    RejectDialog(ClientPtr api, std::vector<Json> items)
        : Dialog(items.size() == 1 ? S("RejectRequest.Label", {request_name(items[0])}) : S("RejectRequests.Label", {items.size()}), S("btnOk.Text"), 460), api_(std::move(api)), items_(std::move(items)) {
        gtk_widget_remove_css_class(ok_button, "suggested-action");
        gtk_widget_add_css_class(ok_button, "destructive-action");
        message_ = entry(S(items_.size() == 1 ? "lblMessage.Text" : "MessageClients.Label"));
        content(pref_page({group("", "", {message_.row})}));
    }
    Task<> accept() override {
        Json body = Json::object({{"message", or_null(message_.trimmed())}});
        co_await each(items_, "requestId", [&](const Json &d) -> Task<> { co_await api_->post("api/pending-devices/" + request_name(d) + "/reject", body); }, &outcome.changed);
        close(true);
    }
};

class DeviceDialog : public TabDialog {
public:
    explicit DeviceDialog(const Json &d) : TabDialog(T("PendingDevicePropertiesDialog", "RequestProperties.Label", {request_name(d)}), "", 560, 560) {
        auto row = [](const char *k, const std::string &v) { return info_row(L("PendingDevicePropertiesDialog", k), v); };
        tab(T("PendingDevicePropertiesDialog", "tpGeneral.Text"), "document-properties-symbolic",
            pref_page({group("", "", {row("lblRequestId.Text", request_name(d)), row("lblReportedName.Text", d["reportedName"].str()), row("lblMacAddress.Text", d["macAddress"].str()), row("lblSmbiosGuid.Text", d["smbiosGuid"].str()),
                                      row("lblArchitecture.Text", d["architecture"].str()), row("lblIpAddress.Text", d["ipAddress"].str()), row("lblFirstSeen.Text", format_date(d["firstSeenUtc"].str())), row("lblLastSeen.Text", format_date(d["lastSeenUtc"].str()))})}));
        tab(T("PendingDevicePropertiesDialog", "tpApproval.Text"), "object-select-symbolic",
            pref_page({group("", "", {row("lblStatus.Text", value_text("PendingStatus", d["status"].str())), row("lblDecided.Text", format_date(d["decidedUtc"].str())), row("lblDecidedBy.Text", d["decidedBy"].str()),
                                      row("lblMessage.Text", d["message"].str()), row("lblComputerId.Text", d["computerId"].str())})}));
        json_tab("PendingDevicePropertiesDialog", d);
    }
};

// ---- Multicast ----

class MulticastDialog : public Dialog {
    ClientPtr api_;
    std::vector<Json> images_;
    Entry name_;
    Combo image_, type_;
    GtkWidget *threshold_, *at_time_, *calendar_, *hour_, *minute_, *when_;
    std::string suggested_;
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("MulticastCreateDialog", k, a); }

    void suggest() {
        if (name_.text() != suggested_) return; // the user typed one
        for (auto &i : images_) if (i["id"].str() == image_.value()) suggested_ = i["name"].str();
        name_.set(suggested_);
    }
    struct TimeFree { void operator()(GDateTime *d) const { g_date_time_unref(d); } };
    using Time = std::unique_ptr<GDateTime, TimeFree>;
    Time chosen() const {
        GDateTime *d = gtk_calendar_get_date(GTK_CALENDAR(calendar_));
        GDateTime *r = g_date_time_new_local(g_date_time_get_year(d), g_date_time_get_month(d), g_date_time_get_day_of_month(d), gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(hour_)),
                                             gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(minute_)), 0);
        g_date_time_unref(d);
        return Time(r);
    }
    void show_time() {
        char *t = g_date_time_format(chosen().get(), "%x %R");
        gtk_menu_button_set_label(GTK_MENU_BUTTON(when_), t);
        g_free(t);
    }

public:
    MulticastDialog(ClientPtr api, std::vector<Json> images) : Dialog(S("Form.Text"), S("btnOk.Text"), 520), api_(std::move(api)), images_(std::move(images)) {
        std::vector<Choice> c;
        for (auto &i : images_) c.push_back({i["id"].str(), i["groupName"].str() + " / " + i["name"].str() + " (" + i["architecture"].str() + ")"});
        name_ = entry(S("lblTransmissionName.Text"));
        image_ = combo(S("lblInstallImage.Text"), c);
        type_ = combo(S("lblTransmissionType.Text"), {{"AutoCast", S("WhenFirstClientAsksImage.Message")}, {"ScheduledCast", S("NumberClientsTimeScheduledCast.Message")}});
        threshold_ = adw_spin_row_new_with_range(0, 100000, 1);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(threshold_), S("lblStartClientThreshold.Text").c_str());
        at_time_ = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(at_time_), S("lblStartTime.Text").c_str());
        calendar_ = gtk_calendar_new();
        GDateTime *now = g_date_time_new_now_local();
        auto spin = [this](int top, int value) {
            GtkWidget *s = gtk_spin_button_new_with_range(0, top, 1);
            gtk_orientable_set_orientation(GTK_ORIENTABLE(s), GTK_ORIENTATION_VERTICAL);
            gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(s), TRUE);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), value);
            on(s, "value-changed", [this] { show_time(); });
            return s;
        };
        when_ = gtk_menu_button_new();
        hour_ = spin(23, g_date_time_get_hour(now));
        minute_ = spin(59, g_date_time_get_minute(now));
        g_date_time_unref(now);
        on(calendar_, "day-selected", [this] { show_time(); });
        GtkWidget *clock = hbox(6, {hour_, label(":"), minute_}), *pop = gtk_popover_new(), *b = vbox(12, {calendar_, clock});
        gtk_widget_set_halign(clock, GTK_ALIGN_CENTER);
        gtk_popover_set_child(GTK_POPOVER(pop), b);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(when_), pop);
        gtk_widget_set_valign(when_, GTK_ALIGN_CENTER);
        g_object_bind_property(at_time_, "active", when_, "sensitive", G_BINDING_SYNC_CREATE);
        adw_action_row_add_suffix(ADW_ACTION_ROW(at_time_), when_);
        show_time();
        auto update = [this] {
            bool s = type_.value() == "ScheduledCast";
            gtk_widget_set_visible(threshold_, s);
            gtk_widget_set_visible(at_time_, s);
        };
        type_.changed(update);
        update();
        image_.changed([this] { suggest(); });
        suggest();
        content(pref_page({group("", "", {name_.row, image_.row, type_.row, threshold_, at_time_})}));
    }
    Task<> accept() override {
        bool scheduled = type_.value() == "ScheduledCast";
        int64_t id = 0, clients = int64_t(adw_spin_row_get_value(ADW_SPIN_ROW(threshold_)));
        whole_number(image_.value(), id);
        Json start;
        if (scheduled && adw_switch_row_get_active(ADW_SWITCH_ROW(at_time_))) {
            Time utc(g_date_time_to_utc(chosen().get()));
            char *t = g_date_time_format(utc.get(), "%Y-%m-%dT%H:%M:%SZ");
            start = t;
            g_free(t);
        }
        co_await api_->post("api/multicast", Json::object({{"name", or_null(name_.trimmed())}, {"installImageId", id}, {"type", type_.value()},
                                                           {"startClientThreshold", scheduled && clients > 0 ? Json(clients) : Json()}, {"startTimeUtc", start}}));
        close(true);
    }
};
} // namespace

Task<bool> computer_add_wizard(GtkWidget *parent, ClientPtr api) {
    auto d = make<ComputerWizard>(std::move(api));
    (void)co_await d->run(parent);
    co_return d->added > 0; // cancelling a later one keeps those added before it
}
Task<bool> computer_properties(GtkWidget *parent, ClientPtr api, Json computer, bool editable, bool unattend) {
    auto d = make<ComputerDialog>(std::move(api), std::move(computer), editable, unattend);
    co_return co_await d->run(parent);
}
Task<Outcome> approve_devices(GtkWidget *parent, ClientPtr api, std::optional<std::vector<Json>> devices) {
    auto d = make<ApproveDialog>(std::move(api), std::move(devices));
    d->outcome.done = co_await d->run(parent);
    co_return d->outcome;
}
Task<Outcome> reject_devices(GtkWidget *parent, ClientPtr api, std::vector<Json> devices) {
    auto d = make<RejectDialog>(std::move(api), std::move(devices));
    d->outcome.done = co_await d->run(parent);
    co_return d->outcome;
}
void show_device(GtkWidget *parent, Json device) {
    spawn([parent = Ref<GtkWidget>::keep(parent), d = make<DeviceDialog>(device)]() -> Task<> { (void)co_await d->run(parent.get()); });
}
Task<bool> new_multicast(GtkWidget *parent, ClientPtr api, std::vector<Json> images) {
    auto d = make<MulticastDialog>(std::move(api), std::move(images));
    co_return co_await d->run(parent);
}

} // namespace sds
