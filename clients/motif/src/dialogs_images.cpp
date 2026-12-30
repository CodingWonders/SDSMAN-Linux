// Dialogs and wizards of the image pages.
#include "parts.h"
#include <Xm/XmAll.h>
#include <algorithm>
#include <filesystem>

using ui::Tone;

namespace {
Options named(const Strings &values) {
    Options o;
    for (auto &v : values) o.emplace_back(v, v);
    return o;
}
} // namespace

Task<WizardResult> addImagesWizard(ClientPtr api, std::string initialGroup) {
    const char *s = "ImageAddWizard";
    auto t = [s](const char *key) { return tr(s, key); };
    enum { Welcome, Group, Source, Images, Settings, Review, Run, Done };
    WizardResult result;
    Wizard w(t("Form.Text"));
    w.runPage = Run;
    w.donePage = Done;

    ui::Box &welcome = w.page(t("lblWelcomeTitle.Text"));
    welcome.add(ui::label(welcome.form, tr("Motif", "ImageWizardWelcome"), ui::Font::Body, Tone::Normal, 95));
    welcome.add(ui::label(welcome.form, t("lblWelcomeNext.Text")));

    ui::Box &group = w.page(t("ImageGroup.Label"), t("ChooseGroupWillHoldImages.Message"));
    group.add(ui::label(group.form, t("lblGroupIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    Widget existing = nullptr, fresh = nullptr;
    auto groupFields = std::make_unique<ui::Fields>(group.form);
    std::function<void(bool)> useNew = [&](bool on) {
        ui::setToggle(existing, !on);
        ui::setToggle(fresh, on);
        groupFields->setEnabled("group", !on);
        groupFields->setEnabled("name", on);
        groupFields->setEnabled("description", on);
    };
    existing = ui::toggle(groupFields->form(), t("rbExistingGroup.Text"), true, [&] { useNew(false); }, true);
    groupFields->wide(existing).choice("group", t("ImageGroup.Label"), {});
    fresh = ui::toggle(groupFields->form(), t("rbNewGroup.Text"), false, [&] { useNew(true); }, true);
    groupFields->wide(fresh).text("name", t("lblGroupName.Text")).text("description", t("lblGroupDescription.Text")).done();
    group.add(groupFields->form());
    useNew(false);

    ui::Box &source = w.page(t("ImageFile.Label"), t("ChooseFileContainsImages.Message"));
    source.add(ui::label(source.form, t("lblSourceIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    SourcePicker picker(source.form, api, "*.wim;*.esd", t("srcSource.LocalCaption"));
    source.add(picker.form());

    ui::Box &images = w.page(t("AvailableImages.Label"), t("ChooseWhichImagesFileAdd.Message"));
    images.add(ui::label(images.form, t("lblImagesIntro.Text"), ui::Font::Body, Tone::Muted, 95));
    ui::Table list(images.form, {{t("colName.Text"), 36}, {t("colArchitecture.Text"), 9}, {t("colVersion.Text"), 16}, {t("colLanguages.Text"), 12}, {t("colSize.Text"), 10, true}}, false, true);
    images.add(list.widget, true);
    Widget count = nullptr;
    images.add(ui::buttonRow(images.form, {{t("btnSelectAll.Text"), [&] { list.checkAll(true); }}, {t("btnSelectNone.Text"), [&] { list.checkAll(false); }}}));
    count = images.add(ui::label(images.form, " "));
    list.onCheck = [&] { ui::setLabel(count, trf(s, "Selected.Label", list.checkedKeys().size(), list.rows().size())); };

    ui::Box &settings = w.page(t("ImageSettings.Label"), t("ChooseHowImagesAreShown.Message"));
    ui::Fields f(settings.form);
    f.text("name", t("lblImageName.Text")).text("description", t("lblDescription.Text")).text("fileName", t("lblFileName.Text"), "", t("DefaultsSourceName.Label")).number("priority", t("lblPriority.Text")).check("enabled", t("chkEnabled.Text"), true);
    std::unique_ptr<UnattendField> unattend;
    f.custom(t("lblUnattend.Text"), [&](Widget row) { unattend = std::make_unique<UnattendField>(row, true); return unattend->form(); });
    f.done();
    settings.add(f.form());

    ui::Box &review = w.page(t("ReadyAddImages.Label"), t("ReviewYourChoices.Message"));
    review.add(ui::label(review.form, t("lblReview.Text")));
    Widget summary = ui::textArea(review.form, "", 14, false, false);
    review.add(XtParent(summary), true);

    ui::Box &running = w.page(t("AddingImages.Label"), t("ServerCopyingImagesGroup.Message"));
    w.runPageWidgets(running, t("lblRunNote.Text"));
    ui::Box &done = w.page(t("lblDoneTitle.Text"));
    Widget outcome = done.add(ui::label(done.form, " ", ui::Font::Body, Tone::Normal, 95));
    done.add(ui::label(done.form, t("lblDoneNext.Text")));

    Json groups, found;
    SourcePicker::Source chosen;
    std::string createdGroup, described = "-";
    auto isNew = [&] { return ui::isSet(fresh); };
    auto target = [&] { return isNew() ? groupFields->str("name") : groupFields->str("group"); };
    auto checked = [&] {
        std::vector<Json> out;
        for (auto &k : list.checkedKeys()) for (auto &i : found.items()) if (std::to_string(i.num("index")) == k) out.push_back(i);
        return out;
    };
    auto nameOf = [&](const Json &i) { return i.str("name").empty() ? trf(s, "Image.Label", i.num("index")) : i.str("name"); };

    w.nextText = [&](int page) { return page == Review ? t("Add.Label") : std::string(); };
    w.next = [&](int page) -> Task<int> {
        if (page == Welcome) {
            std::string failure;
            try { groups = co_await api->get("api/image-groups"); }
            catch (const std::exception &e) { failure = describeError(e); }
            if (!failure.empty()) throw std::runtime_error(trf(s, "ImageGroupsCouldNotRead.Message", failure));
            Strings names;
            for (auto &g : groups.items()) names.push_back(g.str("name"));
            std::string current = groupFields->str("group").empty() ? initialGroup : groupFields->str("group");
            groupFields->setOptions("group", named(names), current);
            ui::enable(existing, !names.empty());
            if (names.empty()) useNew(true);
            co_return Group;
        }
        if (page == Group) {
            if (!isNew()) {
                if (target().empty()) throw std::runtime_error(t("ChooseImageGroup.Message"));
                co_return Source;
            }
            std::string name = target();
            if (name.empty()) throw std::runtime_error(t("EnterNameGroup.Message"));
            if (badFileName(name)) throw std::runtime_error(t("GroupFolderServerNameCannot.Message"));
            for (auto &g : groups.items())
                if (sameText(g.str("name"), name) && !sameText(createdGroup, name)) throw std::runtime_error(trf(s, "GroupAlreadyExistsChooseAbove.Message", name));
            co_return Source;
        }
        if (page == Source) {
            SourcePicker::Source now;
            bool cancelled = false;
            try { now = co_await picker.resolve(); } catch (const Cancelled &) { cancelled = true; }
            if (cancelled) throw std::runtime_error(t("UploadWasCancelledServerTook.Message"));
            if (found.isNull() || now.uploadId != chosen.uploadId) {
                w.dialog.setStatus(t("ReadingImagesFile.Message"));
                Json body;
                body.set("sourcePath", Json());
                Client::Request r;
                r.method = "POST";
                r.path = "api/images/inspect" + query({{"uploadId", now.uploadId}});
                r.body = body.dump();
                r.type = "application/json";
                r.timeoutMs = 600000;
                Json answer = co_await api->send(r);
                if (!answer.size()) throw std::runtime_error(t("FileContainsNoImages.Message"));
                found = answer;
                chosen = now;
                std::vector<ui::Row> rows;
                for (auto &i : found.items())
                    rows.push_back({std::to_string(i.num("index")), {nameOf(i), i.str("architecture"), i.str("version"), join(i.strings("languages")), formatBytes(i.num("totalBytes"))}, Tone::Normal, true, {{4, double(i.num("totalBytes"))}}});
                list.setRows(std::move(rows));
                list.checkAll(true);
                list.onCheck();
                described = "-";
            }
            co_return Images;
        }
        if (page == Images) {
            auto picked = checked();
            if (picked.empty()) throw std::runtime_error(t("SelectLeastOneImage.Message"));
            bool single = picked.size() == 1;
            std::string which = single ? std::to_string(picked[0].num("index")) : "";
            if (which != described) {
                f.set("name", single ? picked[0].str("name") : "");
                f.set("description", single ? picked[0].str("description") : "");
                described = which;
            }
            f.setEnabled("name", single);
            f.setEnabled("description", single);
            co_return Settings;
        }
        if (page == Settings) {
            if (badFileName(f.str("fileName"))) throw std::runtime_error(t("FileNameCannotContain.Message"));
            if (auto p = trim(ui::textOf(f.input("priority"))); !p.empty() && !parseInteger(p)) throw std::runtime_error(t("PriorityMustWholeNumber.Message"));
            auto picked = checked();
            std::string text = trf(s, "ImageGroup2.Label", target(), isNew() && !sameText(createdGroup, target()) ? t("New.Label") : "") + "\n" + trf(s, "Source.Label", picker.shown()) + "\n\n";
            text += (picked.size() == 1 ? t("Image2.Label") : trf(s, "Images.Label", picked.size())) + "\n";
            for (auto &i : picked) text += "    " + (picked.size() == 1 && !f.str("name").empty() ? f.str("name") : nameOf(i)) + " (" + i.str("architecture") + ", " + i.str("version") + ", " + formatBytes(i.num("totalBytes")) + ")\n";
            text += "\n";
            for (auto &[key, label] : {std::pair{"description", "Description.Label"}, {"fileName", "FileName.Label"}, {"priority", "Priority.Label"}})
                if (!f.str(key).empty()) text += trf(s, label, f.str(key)) + "\n";
            text += trf(s, "OfferedComputersRightAway.Label", f.checked("enabled") ? t("Yes.Label") : t("No.Label")) + "\n" + trf(s, "ImageUnattend.Label", unattend->xml.empty() ? t("None.Label") : t("Yes.Label"));
            ui::setText(summary, text);
            co_return Review;
        }
        // Review: hand the work to the server
        std::string name = target();
        if (isNew() && !sameText(createdGroup, name)) {
            Json body;
            body.set("name", name).set("description", groupFields->value("description"));
            co_await api->post("api/image-groups", body);
            createdGroup = name;
            result.groupsCreated = true;
        }
        Json::Array indexes;
        for (auto &i : checked()) indexes.push_back(Json(i.num("index")));
        Json body;
        for (const char *k : {"fileName", "name", "description", "priority", "enabled"}) body.set(k, f.value(k));
        body.set("unattendXml", Json::orNull(unattend->xml)).set("indexes", Json(indexes));
        result.job = co_await api->post("api/image-groups/" + seg(name) + "/images" + query({{"uploadId", chosen.uploadId}}), body);
        picker.keep();
        w.follow(api, &result.job, [&] {
            bool good = result.job.str("status") == "Succeeded";
            ui::setTone(outcome, good ? Tone::Normal : Tone::Bad);
            ui::setLabel(outcome, good ? trf(s, "ImagesWereAdded.Message", target(), f.checked("enabled") ? t("ComputersBootNetworkCanInstall.Message") : t("TheyAreDisabledEnableThem.Message"))
                                       : trf(s, "ServerStoppedAddingImages.Message", result.job.str("error").empty() ? t("ServerGaveNoReason.Message") : result.job.str("error")), 95);
        });
        co_return Run;
    };
    co_await w.run();
    result.ok = !result.job.isNull() || result.groupsCreated;
    co_return result;
}

Task<bool> editImageGroup(ClientPtr api, Json group) {
    const char *s = "ImageGroupEditDialog";
    bool fresh = group.isNull();
    ui::Dialog d(fresh ? tr(s, "Form.Text") : trf(s, "Edit.Label", group.str("name")));
    ui::Fields f(d.body.form);
    f.text("name", tr(s, fresh ? "lblName.Text" : "NameRenamesFolder.Label"), group.str("name")).text("description", tr(s, "lblDescription.Text"), group.str("description")).done();
    d.body.add(f.form());
    d.buttons(tr(s, fresh ? "btnOk.Text" : "Save.Label"), tr(s, "btnCancel.Text"));
    d.width = 540;
    d.accept = [&]() -> Task<bool> {
        Json body;
        if (fresh) {
            body.set("name", f.value("name")).set("description", f.value("description"));
            co_await api->post("api/image-groups", body);
        } else {
            body.set("name", f.str("name") == group.str("name") ? Json() : f.value("name")).set("description", f.str("description"));
            co_await api->patch("api/image-groups/" + seg(group.str("name")), body);
        }
        co_return true;
    };
    co_return co_await d.run();
}

Task<Batch> deleteImageGroups(ClientPtr api, std::vector<Json> groups) {
    const char *s = "ImageGroupDeleteDialog";
    Batch b;
    int64_t images = 0;
    Strings names;
    for (auto &g : groups) { images += g.num("imageCount"); names.push_back(g.str("name")); }
    bool one = groups.size() == 1;
    ui::Dialog d(one ? trf(s, "Delete.Label", names[0]) : trf(s, "DeleteImageGroups.Label", names.size()), false, ui::Kind::Warning);
    d.body.add(ui::label(d.body.form, one ? trf(s, "DeleteImageGroupFolder.Message", names[0]) : trf(s, "DeleteTheseImageGroupsTheir.Message", join(names)), ui::Font::Body, Tone::Normal, 80));
    Widget force = d.body.add(ui::toggle(d.body.form, trf(s, one ? "AlsoDeleteImageSContains.Message" : "AlsoDeleteImageSThey.Message", images), false));
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.accept = [&]() -> Task<bool> {
        std::string end = ui::isSet(force) ? "?force=true" : "";
        co_await runAll(groups, b.changed, "name", [&, end](Json g) -> Task<> { co_await api->remove("api/image-groups/" + seg(g.str("name")) + end); });
        co_return true;
    };
    b.ok = co_await d.run();
    co_return b;
}

Task<bool> imageProperties(ClientPtr api, Json image, bool admin) {
    const char *s = "ImagePropertiesDialog";
    auto t = [s](const char *key) { return tr(s, key); };
    std::string path = "api/images/" + seg(image.num("id"));
    Json filters = image["filters"], acl;
    std::string filterProblem, aclProblem;
    if (!image.has("filters")) {
        try { filters = co_await api->get(path + "/filters"); } catch (const std::exception &e) { filterProblem = describeError(e); }
    }
    try { acl = co_await api->get(path + "/acl"); } catch (const std::exception &e) { aclProblem = describeError(e); }

    ui::Dialog d(trf(s, "Properties.Label", image.str("name")), true);
    ui::Tabs tabs(d.body.form);
    d.body.add(tabs.widget, true);
    ui::Fields f(tabs.page(t("tpGeneral.Text")), 28);
    f.text("name", t("colIdentity.Text"), image.str("name"));
    f.info(t("lblImageTypeCaption.Text"), t("lblImageType.Text"));
    std::string state = image.flag("enabled") ? t("Online.Label") : t("Offline.Label");
    bool ready = image.str("status").empty() || image.str("status") == "Ready";
    f.info(t("lblStateCaption.Text"), ready ? state : state + " (" + describeValue("ImageStatus", image.str("status")) + ")", ready ? Tone::Normal : Tone::Bad);
    f.info(t("lblArchitectureCaption.Text"), image.str("architecture"));
    f.text("description", t("lblDescriptionCaption.Text"), image.str("description")).number("priority", t("lblPriorityCaption.Text"), image["priority"]);
    f.info(t("lblGroupCaption.Text"), image.str("groupName")).info(t("lblFileNameCaption.Text"), image.str("fileName"));
    f.info(t("lblSizeCaption.Text"), trf(s, "MBBytes.Label", image.num("totalBytes") / 1048576, image.num("totalBytes")));
    f.info(t("lblCreatedCaption.Text"), formatDate(image.str("createdUtc"), true)).info(t("lblModifiedCaption.Text"), formatDate(image.str("modifiedUtc"), true)).info(t("lblHalCaption.Text"), image.str("hal"));
    std::unique_ptr<UnattendField> unattend;
    f.custom(t("lblUnattendFileCaption.Text"), [&](Widget row) {
        unattend = std::make_unique<UnattendField>(row, admin, [api, path] { return api->xml(path + "/unattend"); });
        return unattend->form();
    });
    unattend->show(image.flag("hasUnattend"), image.str("unattendUnc"));
    f.done();
    attachPage(f.form());
    if (!admin) for (const char *k : {"name", "description", "priority"}) XtVaSetValues(f.input(k), XmNeditable, False, nullptr);

    ui::Box filterPage(tabs.page(t("tpFilters.Text")), true, 6, 8);
    filterPage.add(ui::label(filterPage.form, filterProblem.empty() ? t("lblFiltersIntro.Text") : trf(s, "FiltersCouldNotRead.Message", filterProblem), ui::Font::Body, filterProblem.empty() ? Tone::Muted : Tone::Bad, 95));
    FilterPanel filterPanel(filterPage.form, enums::imageFilterTypes, admin && filterProblem.empty());
    filterPanel.set(filters);
    filterPage.add(filterPanel.form(), true);
    filterPage.done();

    ui::Box aclPage(tabs.page(t("tpPermissions.Text")), true, 6, 8);
    std::unique_ptr<AclPanel> aclPanel;
    if (aclProblem.empty()) {
        aclPanel = std::make_unique<AclPanel>(aclPage.form, admin);
        aclPanel->set(acl);
        aclPage.add(aclPanel->form(), true);
    } else aclPage.add(ui::label(aclPage.form, trf(s, "PermissionsCouldNotRead.Message", aclProblem), ui::Font::Body, Tone::Bad, 95));
    aclPage.done();
    jsonPage(tabs, image);

    auto saved = std::make_shared<bool>(false);
    applyButtons(d, admin, saved, [&]() -> Task<> {
        std::string name = f.str("name");
        if (name.empty()) throw std::runtime_error(t("EnterNameImage.Message"));
        auto priority = parseInteger(trim(ui::textOf(f.input("priority"))));
        if (!priority) throw std::runtime_error(t("PriorityEnterWholeNumber.Message"));
        if (name != image.str("name") || f.str("description") != image.str("description") || *priority != image.num("priority")) {
            Json body;
            body.set("name", name).set("description", f.str("description")).set("priority", *priority);
            co_await api->patch(path, body);
            for (const char *k : {"name", "description", "priority"}) image.set(k, body[k]);
            *saved = true;
        }
        if (unattend->dirty) { co_await api->setXml(path + "/unattend", unattend->xml); unattend->dirty = false; *saved = true; }
        if (filterPanel.dirty) { filterPanel.set(co_await api->put(path + "/filters", filterPanel.get())); *saved = true; }
        if (aclPanel && aclPanel->dirty) aclPanel->set(co_await api->put(path + "/acl", aclPanel->get()));
    });
    d.width = 760;
    d.height = 640;
    co_await d.run();
    co_return *saved;
}

Task<Json> exportImage(ClientPtr api, Json image) {
    const char *s = "ImageExportDialog";
    ui::Dialog d(trf(s, "Export.Label", image.str("name")));
    ui::Fields f(d.body.form);
    f.choice("where", tr("Motif", "Destination"), {{"here", tr(s, "rbDownload.Text")}, {"server", tr(s, "rbServer.Text")}}, "here");
    f.text("path", tr("SourcePicker", "lblServer.Text"), "", tr(s, "ExampleDExportsInstallWim.Message")).check("append", tr(s, "chkAppend.Text"), false);
    f.text("name", tr(s, "lblExportName.Text"), image.str("name")).text("description", tr(s, "lblExportDescription.Text"), image.str("description")).done();
    d.body.add(f.form());
    auto update = [&] { bool server = f.str("where") == "server"; f.setEnabled("path", server); f.setEnabled("append", server); };
    f.onChange("where", update);
    update();
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 620;
    Json job;
    d.accept = [&]() -> Task<bool> {
        bool server = f.str("where") == "server";
        if (server && f.str("path").empty()) throw std::runtime_error(tr(s, "EnterWhereSaveFileServer.Message"));
        Json body;
        body.set("destinationPath", server ? f.value("path") : Json()).set("append", server && f.checked("append")).set("name", f.value("name")).set("description", f.value("description"));
        job = co_await api->post("api/images/" + seg(image.num("id")) + "/export", body);
        co_return true;
    };
    co_await d.run();
    co_return job;
}

Task<std::vector<Json>> copyImages(ClientPtr api, std::vector<Json> images, bool move, Strings targets) {
    const char *s = "ImageCopyDialog";
    bool one = images.size() == 1;
    ui::Dialog d(one ? trf(s, move ? "Move2.Label" : "Copy.Label", images[0].str("name")) : trf(s, move ? "MoveImages.Label" : "CopyImages.Label", images.size()));
    ui::Fields f(d.body.form);
    f.choice("targetGroup", tr(s, "lblTargetGroup.Text"), named(targets), targets.empty() ? "" : targets[0]);
    if (one) f.text("name", tr(s, "lblImageName.Text"), images[0].str("name")).text("fileName", tr(s, "lblFileName.Text"), "", tr(s, "DefaultsCurrentName.Label")).text("description", tr(s, "lblDescription.Text"), images[0].str("description"));
    f.done();
    d.body.add(f.form());
    d.buttons(tr(s, move ? "Move.Label" : "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 560;
    std::vector<Json> jobs;
    bool changed = false;
    d.accept = [&]() -> Task<bool> {
        Json body;
        body.set("targetGroup", f.value("targetGroup"));
        for (const char *k : {"fileName", "name", "description"}) body.set(k, one ? f.value(k) : Json());
        co_await runAll(images, changed, "name", [&, body](Json i) -> Task<> { jobs.push_back(co_await api->post("api/images/" + seg(i.num("id")) + (move ? "/move" : "/copy"), body)); });
        co_return true;
    };
    co_await d.run();
    co_return jobs;
}

Task<Json> replaceImage(ClientPtr api, Json image) {
    const char *s = "ImageReplaceDialog";
    ui::Dialog d(trf(s, "Replace.Label", image.str("name")));
    d.body.add(ui::label(d.body.form, tr(s, "lblLead.Text"), ui::Font::Body, Tone::Muted, 80));
    SourcePicker picker(d.body.form, api, "*.wim;*.esd;*.swm", tr(s, "srcSource.LocalCaption"), tr(s, "srcSource.ServerCaption"));
    d.body.add(picker.form());
    ui::Fields f(d.body.form, 50);
    f.number("index", tr(s, "lblIndex.Text"), Json(1)).done();
    d.body.add(f.form());
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.width = 620;
    Json job;
    d.accept = [&]() -> Task<bool> {
        Json index = f.value("index");
        auto from = co_await picker.resolve();
        Json body;
        body.set("sourcePath", Json::orNull(from.path)).set("index", index.isNull() ? Json(1) : index);
        job = co_await api->post("api/images/" + seg(image.num("id")) + "/replace" + query({{"uploadId", from.uploadId}}), body);
        picker.keep();
        co_return true;
    };
    co_await d.run();
    co_return job;
}
