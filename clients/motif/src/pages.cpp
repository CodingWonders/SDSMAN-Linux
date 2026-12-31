#include <sstream>
#include "pages.h"
#include <X11/IntrinsicP.h>
#include <Xm/XmAll.h>
#include <Xm/TabStack.h>
#include <algorithm>
#include <filesystem>
#include <sys/socket.h>
#include <netdb.h>
#include <poll.h>
#include <unistd.h>

using ui::Tone;

std::string itemText(size_t count, const std::string &what, const std::string &detail) {
    return trf("Items", what + (count == 1 ? ".One" : ".Many"), count, detail);
}
std::string askAbout(const std::string &question, const Strings &names, const std::string &note) {
    std::string text;
    if (names.size() == 1) text = trf("Items", question + ".One", names[0]);
    else {
        text = trf("Items", question + ".Many", names.size()) + "\n";
        size_t shown = names.size() > 11 ? 10 : names.size();
        for (size_t i = 0; i < shown; ++i) text += "\n" + names[i];
        if (shown < names.size()) text += "\n" + trf("Items", "More", names.size() - shown);
    }
    return note.empty() ? text : text + "\n\n" + note;
}

// ---------------------------------------------------------------- Page
void Page::create(Widget parent) {
    Dimension w = 0, h = 0;
    XtVaGetValues(parent, XmNwidth, &w, XmNheight, &h, nullptr);
    // A form would let the side panel grow over everything, so this places its three parts itself.
    form = ui::make(xmDrawingAreaWidgetClass, parent, ui::Args()(XmNresizePolicy, XmRESIZE_NONE)(XmNmarginWidth, 0)(XmNmarginHeight, 0)(XmNbackground, ui::palette().surface)(XmNwidth, std::max(400, int(w)))(XmNheight, std::max(300, int(h))));
    XtVaSetValues(form, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
    side_ = ui::Box::column(form, 4);
    ui::Box content = ui::Box::column(form, 8);
    content_ = content.form;
    for (Widget part : {side_.form, content_}) XtVaSetValues(part, XmNresizePolicy, XmRESIZE_NONE, nullptr);
    status_ = ui::label(form, " ");
    XtVaSetValues(status_, XmNrecomputeSize, False, XmNalignment, XmALIGNMENT_BEGINNING, nullptr);
    build(content);
    WidgetList children;
    Cardinal count = 0;
    XtVaGetValues(side_.form, XmNchildren, &children, XmNnumChildren, &count, nullptr);
    sideWidth_ = 150;
    statusHeight_ = ui::lineHeight() + 6;
    for (Cardinal i = 0; i < count; ++i) {
        XtWidgetGeometry wanted;
        XtQueryGeometry(children[i], nullptr, &wanted);
        sideWidth_ = std::max(sideWidth_, int(wanted.width) + 12);
    }
    layout();
    content.done();
    side_.add(ui::spacer(side_.form), true);
    side_.done();
    ui::on(form, XmNresizeCallback, [this](XtPointer) { layout(); });
    updateActions();
    ui::paint(form);
    reload();
}
void Page::layout() {
    Dimension w = 0, h = 0;
    XtVaGetValues(form, XmNwidth, &w, XmNheight, &h, nullptr);
    int inner = std::max(100, int(w) - sideWidth_ - 28), status = statusHeight_;
    XtConfigureWidget(side_.form, Position(int(w) - sideWidth_ - 8), 8, Dimension(sideWidth_), Dimension(std::max(50, int(h) - 16)), 0);
    XtConfigureWidget(status_, 10, Position(std::max(60, int(h) - status - 4)), Dimension(inner), Dimension(status), 0);
    XtConfigureWidget(content_, 10, 8, Dimension(inner), Dimension(std::max(50, int(h) - status - 16)), 0);
}
void Page::destroy() {
    if (!form) return;
    XtDestroyWidget(form);
    form = nullptr;
    status_ = nullptr;
}
void Page::heading(const std::string &text) {
    Widget l = side_.add(ui::label(side_.form, text, ui::Font::Bold));
    XtVaSetValues(l, XmNmarginTop, 6, nullptr);
}
void Page::selectionHeading(const std::string &noun) {
    noun_ = noun;
    selection_ = side_.add(ui::label(side_.form, trf("Items", noun + ".Selected.One", 1), ui::Font::Bold));
    XtVaSetValues(selection_, XmNmarginTop, 6, nullptr);
}
Widget Page::action(const std::string &text, Work work, int need) {
    if ((need & Admin) && !context->admin) return nullptr;
    Widget b = side_.add(ui::button(side_.form, text, [this, work] { run(work); }));
    buttons_.push_back({b, need});
    return b;
}
void Page::widget(const std::function<Widget(Widget)> &create) { side_.add(create(side_.form)); }
void Page::useTable(ui::Table &t) {
    table = &t;
    t.onSelect = [this] { updateActions(); };
}
void Page::updateActions() {
    size_t count = table ? table->selected().size() : 0;
    for (auto &b : buttons_) ui::enable(b.widget, (b.need & Single) ? count == 1 : (b.need & Selection) ? count > 0 : true);
    if (selection_) ui::setLabel(selection_, trf("Items", noun_ + (count > 1 ? ".Selected.Many" : ".Selected.One"), count));
    selectionChanged();
}
void Page::status(const std::string &text, Tone tone) {
    if (!form) return;
    passingError_ = false;
    int n = ++statusCount_;
    ui::setLabel(status_, text.empty() ? " " : text, 110);
    ui::setTone(status_, tone);
    if (!text.empty() && tone != Tone::Bad && tone != Tone::Warn)
        runLater(6000, [self = shared_from_this(), n] { if (self->form && self->statusCount_ == n) ui::setLabel(self->status_, " "); });
}
Task<> Page::wait(Task<> task) {
    co_await std::move(task);
    if (!form) throw Cancelled();
}
void Page::run(Work work) {
    spawn([self = shared_from_this(), work]() -> Task<> {
        ++self->waiting_;
        int before = self->statusCount_;
        std::string problem;
        bool lost = false;
        // Says that the server is working when it takes a while.
        runLater(500, [self, before] {
            if (self->form && self->waiting_ && self->statusCount_ == before && !ui::Dialog::anyOpen()) { ui::setLabel(self->status_, tr("Motif", "Working")); ui::setTone(self->status_, Tone::Muted); }
        });
        try { co_await work(); }
        catch (const Cancelled &) {}
        catch (const ApiError &e) { problem = describeError(e); lost = e.status == 0; }
        catch (const std::exception &e) { problem = describeError(e); }
        --self->waiting_;
        if (!self->form) co_return;
        if (!problem.empty()) self->status(problem, Tone::Bad);
        else if (self->statusCount_ == before) self->status(""); // an old message, or "working"
        if (lost) {
            self->passingError_ = true;
            if (self->context->connectionFailed) self->context->connectionFailed();
        }
    });
}
Task<> Page::refresh() {
    auto self = shared_from_this();
    std::string problem;
    bool lost = false;
    try {
        co_await loadLive();
        if (form && passingError_) status("");
    } catch (const Cancelled &) {}
    catch (const ApiError &e) { problem = describeError(e); lost = e.status == 0; }
    catch (const std::exception &e) { problem = describeError(e); }
    if (!form) co_return;
    if (lost) { if (context->connectionFailed) context->connectionFailed(); }
    else if (!problem.empty()) { status(problem, Tone::Bad); passingError_ = true; }
}
Task<> Page::batch(std::vector<Json> items, std::function<std::string(const Json &)> name, std::function<Task<>(Json)> work, std::string done) {
    Strings failures;
    for (auto &item : items) {
        std::string problem;
        try { co_await work(item); }
        catch (const std::exception &e) { problem = describeError(e); }
        if (!form) throw Cancelled();
        if (!problem.empty()) failures.push_back((items.size() == 1 ? "" : name(item) + ": ") + problem);
    }
    co_await wait(load());
    if (!failures.empty()) {
        if (items.size() > 1) failures.insert(failures.begin(), trf("SdsPage", "Failed.Message", failures.size(), items.size()));
        throw std::runtime_error(join(failures, "\n"));
    }
    status(done);
}
Task<std::vector<Json>> Page::trackJobs(std::vector<Json> jobs, std::string title) {
    std::vector<Json> finished;
    for (size_t i = 0; i < jobs.size(); ++i) {
        std::string shown = jobs.size() == 1 ? title : trf("SdsPage", "Of.Label", title, i + 1, jobs.size());
        Json result = co_await wait(trackJob(api, jobs[i], shown));
        if (result.isNull()) { status(trf("SdsPage", "RunningBackgroundSeeJobs.Message", shown)); break; }
        if (result.str("status") == "Failed") status(trf("SdsPage", "Failed.Label", shown, result.str("error")), Tone::Bad);
        finished.push_back(result);
    }
    co_return finished;
}
Task<> Page::addImages(std::string group) {
    WizardResult r = co_await wait(addImagesWizard(api, group));
    if (!r.ok) co_return;
    if (!r.job.isNull() && !jobFinished(r.job)) status(tr("SdsPage", "ImagesAreBeingAddedBackground.Message"));
    else if (r.job.str("status") == "Succeeded") status(tr("SdsPage", "ImagesAdded.Message"));
    co_await wait(load());
}
Task<> Page::addComputer() {
    if (!co_await wait(addComputerWizard(api))) co_return;
    status(tr("SdsPage", "ComputerAdded.Message"));
    co_await wait(load());
}
Task<> Page::addDrivers(bool pack) {
    WizardResult r = co_await wait(pack ? driverPackWizard(api) : addDriversWizard(api));
    if (!r.ok) co_return;
    if (!r.job.isNull()) r.jobs.push_back(r.job);
    if (std::any_of(r.jobs.begin(), r.jobs.end(), [](auto &j) { return !jobFinished(j); })) status(tr("SdsPage", "DriversAreBeingAddedBackground.Message"));
    else if (!r.jobs.empty() && std::all_of(r.jobs.begin(), r.jobs.end(), [](auto &j) { return j.str("status") == "Succeeded"; })) status(tr("SdsPage", "FinishedAddingDrivers.Message"));
    if (r.groupsCreated) context->driverGroupsChanged(co_await wait(api->get("api/driver-groups")));
    co_await wait(load());
}
Task<> Page::createTransmission() {
    Json images = co_await wait(api->get("api/images"));
    if (!images.size()) throw std::runtime_error(tr("SdsPage", "TransmissionNeedsInstallImageAdd.Message"));
    if (!co_await wait(newTransmission(api, images.items()))) co_return;
    status(tr("SdsPage", "TransmissionCreated.Message"));
    co_await wait(load());
}
Task<> Page::downloadJobFile(Json job, std::string name) {
    if (name.empty()) name = "export";
    if (!lower(name).ends_with(".wim")) name += ".wim";
    for (char &c : name) if (c == '/') c = '_';
    std::string target = co_await wait(ui::saveFile(tr("SdsPage", "SaveExportedImage.Label"), name, "*.wim"));
    if (target.empty()) co_return;
    auto client = api;
    std::string id = job.str("id");
    bool done = co_await wait(transfer(tr("SdsPage", "Downloading.Label"), trf("SdsPage", "Saving.Message", std::filesystem::path(target).filename().string()), [client, id, target](Progress p, CancelFlag c) {
        Client::Request r;
        r.method = "GET";
        r.path = "api/jobs/" + seg(id) + "/file";
        r.downloadFile = target;
        r.timeoutMs = 0;
        r.progress = p;
        r.cancel = c;
        client->perform(r);
    }));
    status(done ? trf("SdsPage", "Saved.Message", target) : tr("SdsPage", "Cancelled.Message"), done ? Tone::Good : Tone::Muted);
}

namespace {
// The items behind the rows that are selected
std::vector<Json> chosen(const ui::Table &t, const Json &all, const char *id = "id") {
    std::vector<Json> out;
    for (auto &key : t.selected())
        for (auto &j : all.items()) if (j.str(id) == key) { out.push_back(j); break; }
    return out;
}
Strings names(const std::vector<Json> &items, const char *field = "name") {
    Strings out;
    for (auto &j : items) out.push_back(j.str(field));
    return out;
}
double dateNumber(const std::string &iso) { return parseUtc(iso).value_or(0); }
Json only(const char *name, Json value) { Json j; j.set(name, std::move(value)); return j; }
Json findNamed(const Json &list, const std::string &name) {
    for (auto &j : list.items()) if (sameText(j.str("name"), name)) return j;
    return {};
}
Tone jobTone(const Json &j) {
    auto s = j.str("status");
    return s == "Succeeded" ? Tone::Good : s == "Failed" ? Tone::Bad : Tone::Warn;
}
std::string jobText(const Json &j) { return j.str("description") + (j.str("error").empty() ? "" : " - " + j.str("error")); }

#define TR(key) tr(section, key)
#define COL(key) TR(#key ".HeaderText")

// ---------------------------------------------------------------- Overview
class OverviewPage : public Page {
    static constexpr const char *section = "OverviewPage";
    Widget lead_, tiles_[7], values_[8], links_[4];
    std::string targets_[4];
    std::unique_ptr<ui::Table> jobs_;
    std::string images_, drivers_;

public:
    using Page::Page;
    Strings topics() override { return {"imageGroups", "images", "drivers", "driverGroups", "computers", "pendingDevices", "multicast", "jobs"}; }
    int pollSeconds() override { return 5; }
    void build(ui::Box &content) override {
        lead_ = content.add(ui::label(content.form, TR("lblLead.Text"), ui::Font::Heading));
        Widget row = content.add(ui::make(xmFormWidgetClass, content.form, ui::Args()(XmNfractionBase, 700)(XmNresizePolicy, XmRESIZE_NONE)(XmNheight, ui::lineHeight() * 37 / 10 + 38)));
        static const char *tiles[][2] = {{"tileImageGroups.Caption", "ImageGroupsNode"}, {"tileImages.Caption", "ImageGroupsNode"}, {"tileDriverPackages.Caption", "DriverPackagesNode"}, {"tileDriverGroups.Caption", "DriverGroupsNode"},
                                         {"tileComputers.Caption", "ComputersNode"}, {"tilePending.Caption", "PendingNode"}, {"tileMulticast.Caption", "MulticastNode"}};
        // Whole words, and more room for the tiles with long ones.
        Strings captionText;
        int weights[7], all = 0, before = 0;
        for (int i = 0; i < 7; ++i) {
            std::string text = TR(tiles[i][0]);
            size_t longest = 13;
            std::istringstream words(text);
            for (std::string w; words >> w;) longest = std::max(longest, w.size());
            captionText.push_back(wrapText(text, longest));
            all += weights[i] = std::max(ui::textWidth("Multicast", ui::Font::Small), ui::textWidth(captionText.back(), ui::Font::Small)) + 18;
        }
        for (int i = 0; i < 7; ++i) {
            int from = before * 700 / all, to = (before += weights[i]) * 700 / all;
            Widget cell = ui::make(xmFrameWidgetClass, row, ui::Args()(XmNleftAttachment, XmATTACH_POSITION)(XmNleftPosition, from)(XmNrightAttachment, XmATTACH_POSITION)(XmNrightPosition, to)(XmNtopAttachment, XmATTACH_FORM)(XmNbottomAttachment, XmATTACH_FORM)(XmNleftOffset, i ? 3 : 0)(XmNrightOffset, i < 6 ? 3 : 0));
            ui::Box box = ui::Box::column(cell, 0);
            tiles_[i] = box.add(ui::label(box.form, "-", ui::Font::Title));
            XtVaSetValues(tiles_[i], XmNalignment, XmALIGNMENT_CENTER, XmNrecomputeSize, False, XmNmarginTop, 4, nullptr);
            std::string key = tiles[i][1];
            Widget b = box.add(ui::button(box.form, captionText[size_t(i)], [this, key] { context->navigate(key); }), true);
            XtVaSetValues(b, XmNshadowThickness, 1, XmNmarginWidth, 0, XmNfontList, ui::fontList(ui::Font::Small), XmNrenderTable, ui::fontList(ui::Font::Small), nullptr);
            box.done();
        }
        content.add(ui::label(content.form, TR("lblAttentionHeading.Text"), ui::Font::Heading));
        ui::Box attention = ui::Box::column(content.form, 2);
        for (int i = 0; i < 4; ++i) {
            links_[i] = attention.add(ui::button(attention.form, " ", [this, i] { if (!targets_[i].empty()) context->navigate(targets_[i]); }));
            XmChangeColor(links_[i], ui::palette().surface);
            XtVaSetValues(links_[i], XmNalignment, XmALIGNMENT_BEGINNING, XmNshadowThickness, 0, XmNmarginHeight, 2, nullptr);
        }
        attention.done();
        content.add(attention.form);
        content.add(ui::label(content.form, TR("lblServerHeading.Text"), ui::Font::Heading));
        ui::Fields f(content.form, 27, true);
        const std::string captions[] = {TR("lblServerCaption.Text"), TR("lblVersionCaption.Text"), TR("lblRootCaption.Text"), TR("lblImagesShareCaption.Text"), TR("lblDriversShareCaption.Text"), "PXECORE", TR("lblDataDirectoryCaption.Text"), TR("lblActiveDirectoryCaption.Text")};
        for (int i = 0; i < 8; ++i)
            f.custom(captions[i], [&](Widget row) {
                return values_[i] = ui::make(xmTextFieldWidgetClass, row, ui::Args()(XmNeditable, False)(XmNcursorPositionVisible, False)(XmNshadowThickness, 0)(XmNbackground, ui::palette().surface)(XmNforeground, ui::palette().text)(XmNmarginHeight, 2)(XmNverifyBell, False));
            });
        f.done();
        content.add(f.form());
        content.add(ui::label(content.form, TR("lblJobsHeading.Text"), ui::Font::Heading));
        jobs_ = std::make_unique<ui::Table>(content.form, std::vector<ui::Column>{{COL(colCreated), 16}, {COL(colType), 16}, {COL(colDescription), 50}, {COL(colStatus), 14}});
        jobs_->setVisibleRows(5);
        jobs_->onActivate = [this] { context->navigate("JobsNode"); };
        content.add(jobs_->widget, true);

        heading(TR("lblQuickActions.Text"));
        action(TR("btnAddImages.Text"), [this]() -> Task<> {
            co_await wait(addImages(""));
            context->imageGroupsChanged(co_await wait(api->get("api/image-groups")));
        }, Admin);
        action(TR("btnImportDrivers.Text"), [this] { return addDrivers(false); }, Admin);
        action(TR("btnAddComputer.Text"), [this] { return addComputer(); }, Admin);
        action(TR("btnNewTransmission.Text"), [this] { return createTransmission(); }, Admin);
        heading(TR("lblServerActions.Text"));
        action(TR("btnRefresh.Text"), [this] { return load(); });
        action(TR("btnReconcile.Text"), [this] { return reconcile(); }, Admin);
        heading(TR("lblSharesActions.Text"));
        action(TR("btnOpenImagesShare.Text"), [this] { return openShare(images_); });
        action(TR("btnOpenDriversShare.Text"), [this] { return openShare(drivers_); });
    }
    Task<> openShare(std::string path) {
        if (path.empty()) co_return;
        std::replace(path.begin(), path.end(), '\\', '/'); // \\server\share is smb://server/share
        openExternally("smb:" + path);
    }
    Task<> load() override {
        Json s = co_await wait(api->get("api/server"));
        Json jobs = co_await wait(api->get("api/jobs?take=20"));
        ui::setLabel(lead_, trf(section, "ConnectedSDS.Message", s.str("server"), s.str("version")));
        const Json &c = s["counts"];
        static const char *counts[] = {"imageGroups", "images", "driverPackages", "driverGroups", "computers", "pendingDevices", "multicastTransmissions"};
        for (int i = 0; i < 7; ++i) ui::setLabel(tiles_[i], std::to_string(c.num(counts[i])));
        ui::setTone(tiles_[5], c.num("pendingDevices") ? Tone::Warn : Tone::Normal);
        images_ = s["shares"].str("images");
        drivers_ = s["shares"].str("drivers");
        const std::string values[] = {s.str("server"), s.str("version"), s.str("root"), images_, drivers_, s["folders"].str("pxeCore"), s.str("dataDirectory"), s.flag("activeDirectory") ? TR("Enabled.Label") : TR("DisabledLocalDatabaseOnly.Label")};
        for (int i = 0; i < 8; ++i) if (ui::textOf(values_[i]) != values[i]) ui::setText(values_[i], values[i]);

        size_t failed = 0, running = 0;
        std::string last;
        for (auto &j : jobs.items()) {
            if (!jobFinished(j)) ++running;
            else if (j.str("status") == "Failed" && dateNumber(j.has("completedUtc") ? j.str("completedUtc") : j.str("createdUtc")) > nowSeconds() - 86400) { if (!failed++) last = j.str("description"); }
        }
        struct Notice { std::string text, key; Tone tone; };
        std::vector<Notice> notices;
        if (c.num("pendingDevices")) notices.push_back({trf(section, "DeviceSWaitingApproval.Label", c.num("pendingDevices")), "PendingNode", Tone::Warn});
        if (failed) notices.push_back({trf(section, "JobSFailedLast24.Message", failed, last), "JobsNode", Tone::Bad});
        if (running) notices.push_back({trf(section, "JobSRunning.Label", running), "JobsNode", Tone::Accent});
        if (!c.num("imageGroups")) notices.push_back({TR("NoImageGroupYetCreate.Message"), "ImageGroupsNode", Tone::Muted});
        if (notices.empty()) notices.push_back({TR("NothingNeedsAttention.Message"), "", Tone::Good});
        for (size_t i = 0; i < 4; ++i) {
            bool used = i < notices.size();
            targets_[i] = used ? notices[i].key : "";
            if (used) { ui::setLabel(links_[i], notices[i].text); ui::setTone(links_[i], notices[i].tone); }
            ui::show(links_[i], used);
        }
        std::vector<ui::Row> rows;
        for (auto &j : jobs.items())
            if (rows.size() < 6)
                rows.push_back({j.str("id"), {formatDate(j.str("createdUtc")), describeValue("JobType", j.str("type")), jobText(j), describeValue("JobStatus", j.str("status")) + (jobFinished(j) ? "" : " " + j.str("progress") + "%")}, jobTone(j)});
        jobs_->setRows(std::move(rows), TR("gridRecentJobs.EmptyText"));
    }
    Task<> reconcile() {
        if (!co_await wait(ui::confirm(TR("CompareDatabaseIMAGESDRIVERSFolders.Message"), TR("btnReconcile.Text"), ui::Kind::Question))) co_return;
        Client::Request r;
        r.method = "POST";
        r.path = "api/server/reconcile";
        r.timeoutMs = 300000; // it reads every folder
        Json report = co_await wait(api->send(r));
        co_await wait(load());
        static const char *parts[][2] = {{"ImageGroupsImported.Label", "groupsImported"}, {"ImageGroupsRecreated.Label", "groupsRecreated"}, {"ImagesImported.Label", "imagesImported"}, {"ImagesMissing.Label", "imagesMissing"}, {"ImagesRestored.Label", "imagesRestored"},
                                         {"DriverPackagesImported.Label", "driversImported"}, {"DriverPackagesMissing.Label", "driversMissing"}, {"DriverFoldersIgnored.Label", "driverFoldersIgnored"}, {"Errors.Label", "errors"}};
        std::string text;
        for (auto &p : parts) {
            auto items = report.strings(p[1]);
            text += TR(p[0]) + ": " + std::to_string(items.size()) + "\n";
            for (auto &i : items) text += "    " + i + "\n";
        }
        co_await wait(ui::showText(TR("ConsistencyReport.Label"), text));
        status(TR("ConsistencyCheckFinished.Message"));
    }
};

// A page with one table
class ListPage : public Page {
public:
    using Page::Page;
protected:
    std::unique_ptr<ui::Table> grid;
    Json items = Json::array();
    void makeTable(ui::Box &content, std::vector<ui::Column> columns, ui::Action activate, bool stretch = true) {
        grid = std::make_unique<ui::Table>(content.form, std::move(columns), true);
        grid->onActivate = std::move(activate);
        useTable(*grid);
        content.add(grid->widget, stretch);
    }
    void lead(ui::Box &content, const std::string &text) { content.add(ui::label(content.form, text, ui::Font::Body, Tone::Muted, 110)); }
    std::vector<Json> selected() const { return chosen(*grid, items); }
    Json single() const { auto s = selected(); return s.size() == 1 ? s[0] : Json(); }
    // The text of a button that turns the selection on or off
    void toggleText(Widget b, const char *section) {
        auto s = selected();
        bool enable = !s.empty() && std::none_of(s.begin(), s.end(), [](auto &j) { return j.flag("enabled"); });
        if (b) ui::setLabel(b, plainText(enable ? tr(section, "Enable.Label") : tr(section, "btnToggle.Text")));
    }
    static std::string plainText(const std::string &t) { return ui::plain(t); }
    Task<> toggle(std::string path, const char *what, const char *name) {
        auto s = selected();
        bool enable = std::none_of(s.begin(), s.end(), [](auto &j) { return j.flag("enabled"); });
        std::erase_if(s, [&](auto &j) { return j.flag("enabled") == enable; });
        co_await batch(s, [name](const Json &j) { return j.str(name); }, [this, path, enable](Json j) -> Task<> { co_await api->patch(path + seg(j.str("id")), only("enabled", enable)); },
                       itemText(s.size(), std::string(what) + (enable ? ".Enabled" : ".Disabled")));
    }
};

// ---------------------------------------------------------------- Image groups
class ImageGroupsPage : public ListPage {
    static constexpr const char *section = "ImageGroupsPage";
public:
    using ListPage::ListPage;
    Strings topics() override { return {"imageGroups"}; }
    void build(ui::Box &content) override {
        auto open = [this] { if (Json g = single(); !g.isNull()) context->navigate("ImageGroup:" + g.str("name")); };
        makeTable(content, {{COL(colName), 22}, {COL(colDescription), 28}, {COL(colImages), 7, true}, {"Res.RWM", 9, true}, {COL(colUncPath), 36}, {COL(colModified), 16}}, open);
        heading(TR("lblImageGroupsActions.Text"));
        action(TR("btnNewGroup.Text"), [this]() -> Task<> {
            if (!co_await wait(editImageGroup(api, Json()))) co_return;
            status(TR("GroupCreated.Message"));
            co_await wait(load());
        }, Admin);
        action(TR("btnAddImages.Text"), [this] { return addImages(single().str("name")); }, Admin);
        action(TR("btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Group");
        action(TR("btnShowImages.Text"), [open]() -> Task<> { open(); co_return; }, Single);
        action(TR("btnEdit.Text"), [this]() -> Task<> {
            if (!co_await wait(editImageGroup(api, single()))) co_return;
            status(TR("GroupSaved.Message"));
            co_await wait(load());
        }, Admin | Single);
        action(TR("btnPermissions.Text"), [this]() -> Task<> {
            std::string name = single().str("name");
            if (co_await wait(editAcl(api, trf(section, "Permissions.Label", name), "api/image-groups/" + seg(name) + "/acl"))) status(tr("SdsPage", "PermissionsSaved.Message"));
        }, Admin | Single);
        action(TR("btnCompact.Text"), [this] { return compact(); }, Admin | Selection);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto s = selected();
            Batch b = co_await wait(deleteImageGroups(api, s));
            if (b.ok) status(itemText(s.size(), "Group.Deleted"));
            else if (b.changed) status(TR("OnlySomeGroupsWereDeleted.Message"), Tone::Warn);
            else co_return;
            co_await wait(load());
        }, Admin | Selection);
    }
    Task<> load() override {
        items = co_await wait(api->get("api/image-groups"));
        std::vector<ui::Row> rows;
        for (auto &g : items.items())
            rows.push_back({g.str("id"), {g.str("name"), g.str("description"), g.str("imageCount"), formatBytes(g.num("resourceFileBytes")), g.str("uncPath"), formatDate(g.str("modifiedUtc"))}, Tone::Normal, false, {{3, double(g.num("resourceFileBytes"))}}});
        grid->setRows(std::move(rows), TR("gridGroups.EmptyText"));
        context->imageGroupsChanged(items);
    }
    Task<> compact() {
        auto list = selected();
        std::string title = list.size() == 1 ? TR("CompactGroup.Label") : TR("CompactGroups.Label");
        if (!co_await wait(ui::confirm(askAbout("Group.Compact", names(list), TR("RebuildsResRWMReclaimSpace.Message")), TR("btnCompact.Text"), ui::Kind::Question))) co_return;
        std::vector<Json> jobs;
        Strings failures;
        for (auto &g : list) {
            try { jobs.push_back(co_await wait(api->post("api/image-groups/" + seg(g.str("name")) + "/compact"))); }
            catch (const ApiError &e) { failures.push_back(g.str("name") + ": " + describeError(e)); }
        }
        auto finished = co_await wait(trackJobs(jobs, list.size() == 1 ? trf(section, "Compact.Label", list[0].str("name")) : title));
        size_t good = 0;
        int64_t freed = 0;
        for (auto &j : finished) if (j.str("status") == "Succeeded") { ++good; freed += jobResult(j).num("bytesReclaimed"); }
        if (good == list.size()) status(itemText(list.size(), "Group.Compacted", formatBytes(freed)));
        co_await wait(load());
        if (!failures.empty()) throw std::runtime_error(join(failures, "\n"));
    }
};

// ---------------------------------------------------------------- Images of a group
class ImagesPage : public ListPage {
    static constexpr const char *section = "ImagesPage";
    std::string group_;
    Strings groups_;
    Widget toggle_ = nullptr;
    bool told_ = false;
public:
    ImagesPage(ContextPtr c, std::string group) : ListPage(std::move(c)), group_(std::move(group)) {}
    Strings topics() override { return {"images", "imageGroups"}; }
    void build(ui::Box &content) override {
        auto open = [this] { if (Json i = single(); !i.isNull()) run([this, i] { return properties(i); }); };
        makeTable(content, {{COL(colName), 34}, {COL(colFile), 20}, {COL(colArch), 7}, {COL(colVersion), 24}, {COL(colLanguages), 12}, {COL(colSize), 9, true}, {COL(colPriority), 8, true}, {COL(colState), 22}}, open);
        heading(TR("lblGroupActions.Text"));
        action(TR("btnAddImages.Text"), [this] { return addImages(group_); }, Admin);
        action(TR("btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Image");
        action(TR("btnDetails.Text"), [this] { return properties(single()); }, Single);
        toggle_ = action(TR("btnToggle.Text"), [this] { return toggle("api/images/", "Image", "name"); }, Admin | Selection);
        action(TR("btnReplace.Text"), [this]() -> Task<> {
            Json i = single(), job = co_await wait(replaceImage(api, i));
            if (job.isNull()) co_return;
            auto done = co_await wait(trackJobs({job}, TR("btnReplace.Text") + ": " + i.str("name")));
            if (!done.empty() && done[0].str("status") == "Succeeded") status(TR("ImageReplaced.Message"));
            co_await wait(loadImages());
        }, Admin | Single);
        action(TR("btnExport.Text"), [this] { return exportSelected(); }, Admin | Single);
        action(TR("btnCopy.Text"), [this] { return copy(false); }, Admin | Selection);
        action(TR("btnMove.Text"), [this] { return copy(true); }, Admin | Selection);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto s = selected();
            Strings shown;
            for (auto &i : s) shown.push_back(i.str("name") + " (" + i.str("fileName") + ")");
            if (!co_await wait(ui::confirm(askAbout("Image.Delete", shown, trf(section, "DataStaysResRWMUntil.Message", group_)), TR("btnDelete.Text")))) co_return;
            co_await wait(batch(s, [](const Json &i) { return i.str("name"); }, [this](Json i) { return api->remove("api/images/" + i.str("id")); }, itemText(s.size(), "Image.Deleted")));
        }, Admin | Selection);
    }
    void selectionChanged() override { toggleText(toggle_, section); }
    Task<bool> loadGroups() {
        Json groups = co_await wait(api->get("api/image-groups"));
        groups_ = names(groups.items());
        context->imageGroupsChanged(groups); // may close this page
        if (!form) throw Cancelled();
        co_return !findNamed(groups, group_).isNull();
    }
    Task<> loadImages() {
        // GCC 14 crashes when a list with a member in it is part of a co_await.
        const std::string path = "api/images" + query({{"group", group_}});
        items = co_await wait(api->get(path));
        std::vector<ui::Row> rows;
        for (auto &i : items.items()) {
            Strings state{i.flag("enabled") ? TR("Enabled.Label") : TR("Disabled.Label"), describeValue("ImageStatus", i.str("status"))};
            if (i.flag("hasUnattend")) state.push_back(TR("Unattend.Label"));
            rows.push_back({i.str("id"), {i.str("name"), i.str("fileName"), i.str("architecture"), i.str("version") + (i.str("editionId").empty() ? "" : " " + i.str("editionId")), join(i.strings("languages")), formatBytes(i.num("totalBytes")), i.str("priority"), join(state)},
                            i.str("status") != "Ready" ? Tone::Bad : i.flag("enabled") ? Tone::Normal : Tone::Warn, false, {{5, double(i.num("totalBytes"))}}});
        }
        grid->setRows(std::move(rows), TR("gridImages.EmptyText"));
    }
    Task<> loadLive() override { if (co_await wait(loadGroups())) co_await wait(loadImages()); }
    Task<> load() override {
        if (co_await wait(loadGroups())) { co_await wait(loadImages()); co_return; }
        items = Json::array();
        grid->setRows({});
        if (std::exchange(told_, true)) co_return;
        co_await wait(ui::inform(trf(section, "ImageGroupNoLongerExists.Message", group_), ui::Kind::Error));
    }
    Task<> properties(Json i) {
        if (!co_await wait(imageProperties(api, i, context->admin))) co_return;
        status(TR("ImageSaved.Message"));
        co_await wait(loadImages());
    }
    Task<> exportSelected() {
        Json i = single(), job = co_await wait(exportImage(api, i));
        if (job.isNull()) co_return;
        auto done = co_await wait(trackJobs({job}, TR("btnExport.Text") + ": " + i.str("name")));
        if (done.empty() || done[0].str("status") != "Succeeded") co_return;
        Json result = jobResult(done[0]);
        if (result.flag("staged")) co_await wait(downloadJobFile(done[0], result.has("name") ? result.str("name") : i.str("fileName")));
        else status(result.has("path") ? trf(section, "Exported.Message", result.str("path")) : TR("ExportedDestinationPath.Message"));
    }
    Task<> copy(bool move) {
        auto list = selected();
        Strings targets;
        for (auto &g : groups_) if (!sameText(g, group_)) targets.push_back(g);
        if (targets.empty()) throw std::runtime_error(TR("AnotherImageGroupNeeded.Message"));
        auto jobs = co_await wait(copyImages(api, list, move, targets));
        if (jobs.empty()) co_return;
        auto done = co_await wait(trackJobs(jobs, list.size() == 1 ? trf(section, move ? "Move.Label" : "Copy.Label", list[0].str("name")) : move ? TR("MoveImages.Label") : TR("CopyImages.Label")));
        size_t good = size_t(std::count_if(done.begin(), done.end(), [](auto &j) { return j.str("status") == "Succeeded"; }));
        if (good == jobs.size()) status(itemText(good, move ? "Image.Moved" : "Image.Copied"));
        co_await wait(load());
    }
};

// ---------------------------------------------------------------- Drivers
Strings driverState(const Json &p, const char *section) {
    Strings s{p.flag("enabled") ? TR("Enabled.Label") : TR("Disabled.Label"), p.flag("signed") ? TR("Signed.Label") : TR("Unsigned.Label")};
    if (p.flag("bootCritical")) s.push_back(TR("BootCritical.Label"));
    return s;
}
std::string driverVersion(const Json &p) { return p.str("version") + (p.str("driverDate").empty() ? "" : " (" + p.str("driverDate") + ")"); }
Tone driverTone(const Json &p) { return p.flag("enabled") && p.flag("signed") ? Tone::Normal : Tone::Warn; }

class DriversPage : public ListPage {
    static constexpr const char *section = "DriversPage";
    ui::Combo architecture_, group_, enabled_;
    Widget class_, search_, toggle_ = nullptr;
    Json groups_ = Json::array();
    std::string query_;
public:
    using ListPage::ListPage;
    Strings topics() override { return {"drivers", "driverGroups"}; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        ui::Box bar = ui::Box::row(content.form, 8), second = ui::Box::row(content.form, 8);
        ui::Box *row = &bar;
        auto field = [&](const std::string &title, const std::function<Widget(Widget)> &create, bool stretch = false) {
            ui::Box b = ui::Box::column(row->form, 0);
            b.add(ui::label(b.form, title, ui::Font::Body, Tone::Muted));
            Widget w = b.add(create(b.form));
            b.done();
            row->add(b.form, stretch);
            return w;
        };
        auto apply = [this] { run([this] { return loadPackages(); }); };
        std::string any = TR("Any.Label");
        Options architectures{{"", any}};
        for (auto &a : enums::architectures) architectures.emplace_back(a, a);
        field(TR("lblArchitecture.Text"), [&](Widget p) { architecture_ = ui::Combo(p, architectures, ""); XtVaSetValues(architecture_.widget, XmNcolumns, 8, nullptr); return architecture_.widget; });
        field(TR("lblDriverGroup.Text"), [&](Widget p) { group_ = ui::Combo(p, {{"", any}}, ""); XtVaSetValues(group_.widget, XmNcolumns, 18, nullptr); return group_.widget; });
        field(TR("lblEnabled.Text"), [&](Widget p) { enabled_ = ui::Combo(p, {{"", any}, {"true", TR("Enabled.Label")}, {"false", TR("Disabled.Label")}}, ""); XtVaSetValues(enabled_.widget, XmNcolumns, 10, nullptr); return enabled_.widget; });
        class_ = field(TR("lblClass.Text") + " (" + TR("NetSCSIAdapter.Message") + ")", [&](Widget p) { return ui::textField(p, "", 14); }, true);
        row = &second;
        search_ = field(TR("NameProviderHardwareId.Label"), [&](Widget p) { return ui::textField(p, "", 20); }, true);
        second.add(ui::button(second.form, TR("btnApplyFilters.Text"), apply));
        bar.done();
        second.done();
        content.add(bar.form);
        content.add(second.form);
        for (auto *c : {&architecture_, &group_, &enabled_}) c->onChange(apply);
        for (Widget w : {class_, search_}) ui::on(w, XmNactivateCallback, [apply](XtPointer) { apply(); });
        makeTable(content, {{COL(colName), 30}, {COL(colClass), 12}, {COL(colProvider), 14}, {COL(colVersion), 24}, {COL(colArch), 7}, {COL(colState), 18}, {COL(colGroups), 20}, {COL(colSize), 9, true}, {COL(colHardwareIds), 6, true}, {"INF", 14}, {COL(colFolder), 40}},
                  [this] { run([this] { return details(); }); });
        heading(TR("lblDriverPackagesActions.Text"));
        action(TR("btnImport.Text"), [this] { return addDrivers(false); }, Admin);
        action(TR("btnAddPack.Text"), [this] { return addDrivers(true); }, Admin);
        action(TR("btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Package");
        action(TR("btnDetails.Text"), [this] { return details(); }, Single);
        toggle_ = action(TR("btnToggle.Text"), [this] { return toggle("api/drivers/", "Package", "displayName"); }, Admin | Selection);
        action(TR("btnAddToGroup.Text"), [this] { return addToGroup(); }, Admin | Selection);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto s = selected();
            if (!co_await wait(ui::confirm(askAbout("Package.Delete", names(s, "folderName"), s.size() == 1 ? TR("FolderDeletedToo.Message") : TR("TheirFoldersAreDeletedToo.Message")), TR("btnDelete.Text")))) co_return;
            co_await wait(batch(s, [](const Json &p) { return p.str("displayName"); }, [this](Json p) { return api->remove("api/drivers/" + seg(p.str("id"))); }, itemText(s.size(), "Package.Deleted")));
        }, Admin | Selection);
    }
    void selectionChanged() override { toggleText(toggle_, section); }
    Task<> loadGroups() {
        Json before = groups_;
        groups_ = co_await wait(api->get("api/driver-groups"));
        if (names(before.items()) == names(groups_.items())) co_return;
        Options o{{"", TR("Any.Label")}};
        for (auto &g : groups_.items()) o.emplace_back(g.str("name"), g.str("name"));
        std::string current = group_.value();
        if (findNamed(groups_, current).isNull()) current.clear();
        group_.setOptions(o, current);
    }
    Task<> load() override {
        co_await wait(loadGroups());
        co_await wait(loadPackages());
    }
    Task<> loadPackages() {
        query_ = query({{"architecture", architecture_.value()}, {"class", trim(ui::textOf(class_))}, {"group", group_.value()}, {"search", trim(ui::textOf(search_))}, {"enabled", enabled_.value()}});
        co_await wait(showPackages());
    }
    Task<> loadLive() override {
        co_await wait(loadGroups());
        co_await wait(showPackages());
    }
    Task<> showPackages() {
        items = co_await wait(api->get("api/drivers" + query_));
        std::vector<ui::Row> rows;
        for (auto &p : items.items())
            rows.push_back({p.str("id"), {p.str("displayName"), p.str("className"), p.str("provider"), driverVersion(p), p.str("architecture"), join(driverState(p, section)), join(p.strings("groups")), formatBytes(p.num("sizeBytes")), p.str("hardwareIdCount"), p.str("infName"), p.str("folderName")},
                            driverTone(p), false, {{7, double(p.num("sizeBytes"))}}});
        grid->setRows(std::move(rows), TR("gridDrivers.EmptyText"));
    }
    Task<> details() {
        Json p = single();
        if (p.isNull()) co_return;
        Json full = co_await wait(api->get("api/drivers/" + seg(p.str("id"))));
        if (!co_await wait(driverPackageProperties(api, full, context->admin))) co_return;
        status(TR("DriverPackageSaved.Message"));
        co_await wait(load());
    }
    Task<> addToGroup() {
        auto list = selected();
        Strings candidates;
        for (auto &g : groups_.items())
            if (std::any_of(list.begin(), list.end(), [&](auto &p) { auto in = p.strings("groups"); return std::find(in.begin(), in.end(), g.str("name")) == in.end(); })) candidates.push_back(g.str("name"));
        if (candidates.empty()) throw std::runtime_error(TR(!groups_.size() ? "CreateDriverGroupFirst.Message" : list.size() == 1 ? "PackageAlreadyEveryDriverGroup.Message" : "PackagesAreAlreadyEveryDriver.Message"));
        if (!co_await wait(addDriversToGroup(api, list, candidates))) co_return;
        status(itemText(list.size(), "Package.Added"));
        co_await wait(loadPackages());
    }
};

class DriverGroupsPage : public ListPage {
    static constexpr const char *section = "DriverGroupsPage";
public:
    using ListPage::ListPage;
    Strings topics() override { return {"driverGroups"}; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        auto open = [this] { if (Json g = single(); !g.isNull()) context->navigate("DriverGroup:" + g.str("name")); };
        makeTable(content, {{COL(colName), 24}, {COL(colDescription), 24}, {COL(colEnabled), 9}, {COL(colApplicability), 12}, {COL(colFilters), 44}, {COL(colPackages), 8, true}, {COL(colCreated), 16}}, open);
        heading(TR("lblDriverGroupsActions.Text"));
        action(TR("btnNewGroup.Text"), [this]() -> Task<> {
            if (!co_await wait(newDriverGroup(api))) co_return;
            status(TR("DriverGroupSaved.Message"));
            co_await wait(load());
        }, Admin);
        action(TR("btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Group");
        action(TR("btnPackages.Text"), [open]() -> Task<> { open(); co_return; }, Single);
        action(TR("btnDetails.Text"), [this]() -> Task<> {
            if ((co_await wait(driverGroupProperties(api, single(), context->admin))).empty()) co_return;
            status(TR("DriverGroupSaved.Message"));
            co_await wait(load());
        }, Single);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto s = selected();
            Batch b = co_await wait(deleteDriverGroups(api, askAbout("Group.Delete", names(s)), s));
            if (b.ok) status(itemText(s.size(), "Group.Deleted"));
            else if (b.changed) status(tr("ImageGroupsPage", "OnlySomeGroupsWereDeleted.Message"), Tone::Warn);
            else co_return;
            co_await wait(load());
        }, Admin | Selection);
    }
    Task<> load() override {
        items = co_await wait(api->get("api/driver-groups"));
        std::vector<ui::Row> rows;
        for (auto &g : items.items())
            rows.push_back({g.str("id"), {g.str("name"), g.str("description"), g.flag("enabled") ? COL(colEnabled) : TR("Disabled.Label"), describeValue("DriverApplicability", g.str("applicability")), describeFilters(g["filters"]), g.str("packageCount"), formatDate(g.str("createdUtc"))},
                            g.flag("enabled") ? Tone::Normal : Tone::Warn});
        grid->setRows(std::move(rows), TR("gridGroups.EmptyText"));
        context->driverGroupsChanged(items);
    }
};

class DriverGroupPage : public ListPage {
    static constexpr const char *section = "DriverGroupPage";
    std::string group_;
    Widget lead_, properties_;
public:
    DriverGroupPage(ContextPtr c, std::string group) : ListPage(std::move(c)), group_(std::move(group)) {}
    Strings topics() override { return {"driverGroups", "drivers"}; }
    void build(ui::Box &content) override {
        lead_ = content.add(ui::label(content.form, TR("lblLead.Text"), ui::Font::Body, Tone::Muted, 110));
        makeTable(content, {{COL(colName), 30}, {COL(colClass), 12}, {COL(colProvider), 14}, {COL(colVersion), 24}, {COL(colArch), 7}, {COL(colState), 18}, {COL(colSize), 9, true}, {"INF", 14}, {COL(colFolder), 40}}, [this] { run([this] { return details(); }); });
        heading(TR("lblDriverGroupActions.Text"));
        action(TR("btnAddPackages.Text"), [this] { return addPackages(); }, Admin);
        properties_ = action(TR("btnGroupProperties.Text"), [this] { return groupProperties(); });
        action(TR("btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Package");
        action(TR("btnDetails.Text"), [this] { return details(); }, Single);
        action(TR("btnRemove.Text"), [this]() -> Task<> {
            auto s = selected();
            if (!co_await wait(ui::confirm(askAbout("Package.Remove", names(s, "displayName"), trf(section, s.size() == 1 ? "LeavesGroupPackageItselfKept.Message" : "TheyLeaveGroupPackagesThemselves.Message", group_)), TR("btnRemove.Text")))) co_return;
            co_await wait(api->post("api/driver-groups/" + seg(group_) + "/packages/remove", only("packageIds", names(s, "id"))));
            status(itemText(s.size(), "Package.Removed"));
            co_await wait(load());
        }, Admin | Selection);
    }
    Task<> load() override {
        Json groups = co_await wait(api->get("api/driver-groups")), group = findNamed(groups, group_);
        ui::enable(properties_, !group.isNull());
        if (group.isNull()) {
            ui::setLabel(lead_, trf(section, "DriverGroupNoLongerExists.Message", group_), 110);
            items = Json::array();
            grid->setRows({});
            co_return;
        }
        ui::setLabel(lead_, trf(section, "Filters.Label", group.str("name"), group.str("description").empty() ? "" : " - " + group.str("description"), group.flag("enabled") ? TR("Enabled.Label") : TR("Disabled.Label"),
                                group.str("applicability") == "All" ? TR("AllPackages.Label") : TR("MatchingPackages.Label"), describeFilters(group["filters"])), 110);
        items = co_await wait(api->get("api/driver-groups/" + seg(group_) + "/packages"));
        std::vector<ui::Row> rows;
        for (auto &p : items.items())
            rows.push_back({p.str("id"), {p.str("displayName"), p.str("className"), p.str("provider"), driverVersion(p), p.str("architecture"), join(driverState(p, section)), formatBytes(p.num("sizeBytes")), p.str("infName"), p.str("folderName")}, driverTone(p), false, {{6, double(p.num("sizeBytes"))}}});
        grid->setRows(std::move(rows), TR("gridPackages.EmptyText"));
        context->driverGroupsChanged(groups);
    }
    Task<> details() {
        Json p = single();
        if (p.isNull()) co_return;
        Json full = co_await wait(api->get("api/drivers/" + seg(p.str("id"))));
        if (!co_await wait(driverPackageProperties(api, full, context->admin))) co_return;
        status(TR("DriverPackageSaved.Message"));
        co_await wait(load());
    }
    Task<> groupProperties() {
        Json group = findNamed(co_await wait(api->get("api/driver-groups")), group_);
        if (group.isNull()) throw std::runtime_error(trf(section, "DriverGroupNoLongerExists.Message", group_));
        std::string name = co_await wait(driverGroupProperties(api, group, context->admin));
        if (name.empty()) co_return;
        if (name == group_) {
            status(TR("DriverGroupSaved.Message"));
            co_await wait(load());
            co_return;
        }
        Json groups = co_await wait(api->get("api/driver-groups"));
        auto c = context; // the page of the old name closes
        c->driverGroupsChanged(groups);
        c->navigate("DriverGroup:" + name);
    }
    Task<> addPackages() {
        Json members = co_await wait(api->get("api/driver-groups/" + seg(group_) + "/packages")), all = co_await wait(api->get("api/drivers"));
        Strings ids = names(members.items(), "id");
        std::vector<Json> others;
        for (auto &p : all.items()) if (std::find(ids.begin(), ids.end(), p.str("id")) == ids.end()) others.push_back(p);
        if (others.empty()) throw std::runtime_error(all.size() ? TR("EveryDriverPackageAlreadyGroup.Message") : TR("ThereAreNoDriverPackages.Message"));
        if (!co_await wait(addPackagesToGroup(api, group_, others))) co_return;
        status(TR("PackagesAddedGroup.Message"));
        co_await wait(load());
    }
};

// ---------------------------------------------------------------- Clients
class ComputersPage : public ListPage {
    static constexpr const char *section = "ComputersPage";
    Widget text_;
    std::string search_;
public:
    using ListPage::ListPage;
    Strings topics() override { return {"computers"}; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        ui::Box bar = ui::Box::row(content.form, 8);
        bar.add(ui::label(bar.form, TR("NameMAC.Label")));
        text_ = bar.add(ui::textField(bar.form, "", 30), true);
        auto apply = [this] { reload(); };
        ui::on(text_, XmNactivateCallback, [apply](XtPointer) { apply(); });
        bar.add(ui::button(bar.form, TR("btnSearch.Text"), apply));
        bar.done();
        content.add(bar.form);
        makeTable(content, {{COL(colName), 17}, {COL(colDescription), 22}, {COL(colMac), 18}, {"GUID", 36}, {COL(colArch), 7}, {COL(colDomain), 26}, {COL(colOrigin), 14}, {COL(colDirectory), 8}, {COL(colLastSeen), 16}}, [this] { run([this] { return properties(false); }); });
        heading(TR("lblKnownComputersActions.Text"));
        action(TR("btnAdd.Text"), [this] { return addComputer(); }, Admin);
        action(tr("ImagesPage", "btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Computer");
        action(TR("btnDetails.Text"), [this] { return properties(false); }, Single);
        action(TR("btnUnattend.Text"), [this] { return properties(true); }, Single);
        action(TR("btnSync.Text"), [this]() -> Task<> {
            auto s = selected();
            co_await wait(batch(s, [](const Json &c) { return c.str("name"); }, [this](Json c) -> Task<> {
                Json r = co_await api->post("api/computers/" + c.str("id") + "/sync");
                if (r.str("directorySync") == "Failed") throw std::runtime_error(trf(section, "ActiveDirectorySynchronizationFailed.Label", r.str("directoryError")));
            }, itemText(s.size(), "Computer.Synchronized")));
        }, Admin | Selection);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto s = selected();
            Batch b = co_await wait(deleteComputers(api, s));
            if (b.ok) status(itemText(s.size(), "Computer.Deleted"));
            else if (b.changed) status(TR("OnlySomeComputersWereDeleted.Message"), Tone::Warn);
            else co_return;
            co_await wait(load());
        }, Admin | Selection);
    }
    Task<> load() override { search_ = trim(ui::textOf(text_)); co_await wait(loadLive()); }
    Task<> loadLive() override {
        // GCC 14 crashes when a list with a member in it is part of a co_await.
        const std::string path = "api/computers" + query({{"search", search_}});
        items = co_await wait(api->get(path));
        std::vector<ui::Row> rows;
        for (auto &c : items.items()) {
            std::string sync = c.str("directorySync"), domain = c.flag("joinDomain") ? (c.has("domain") ? c.str("domain") : TR("Default.Label")) : TR("NoJoin.Label");
            if (!c.str("organizationalUnit").empty()) domain += " / " + c.str("organizationalUnit");
            rows.push_back({c.str("id"), {c.str("name"), c.str("description"), c.str("macAddress"), c.str("smbiosGuid"), c.str("architecture"), domain, describeValue("ComputerOrigin", c.str("origin")), TR(sync == "InSync" ? "Sync.Label" : sync == "Failed" ? "Failed.Label" : "N.Label"), formatDate(c.str("lastSeenUtc"))},
                            sync == "Failed" ? Tone::Bad : Tone::Normal});
        }
        grid->setRows(std::move(rows), TR("gridComputers.EmptyText"));
    }
    Task<> properties(bool unattend) {
        Json c = single();
        if (c.isNull() || !co_await wait(computerProperties(api, c, context->admin, unattend))) co_return;
        status(TR("ComputerSaved.Message"));
        co_await wait(load());
    }
};

class PendingDevicesPage : public ListPage {
    static constexpr const char *section = "PendingDevicesPage";
    ui::Combo filter_;
    Widget approve_ = nullptr, reject_ = nullptr;
public:
    using ListPage::ListPage;
    Strings topics() override { return {"pendingDevices"}; }
    int pollSeconds() override { return 5; }
    std::vector<Json> devices() const { return chosen(*grid, items, "requestId"); }
    std::vector<Json> waiting() const { auto d = devices(); std::erase_if(d, [](auto &j) { return j.str("status") != "Pending"; }); return d; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        ui::Box bar = ui::Box::row(content.form, 8);
        bar.add(ui::label(bar.form, TR("lblStatus.Text")));
        filter_ = ui::Combo(bar.form, describeValues("PendingStatus", enums::pendingStatuses, TR("All.Label").c_str()), "Pending");
        filter_.onChange([this] { reload(); });
        bar.add(filter_.widget);
        bar.add(ui::spacer(bar.form), true);
        bar.done();
        content.add(bar.form);
        makeTable(content, {{COL(colRequest), 8, true}, {COL(colMac), 18}, {"GUID", 36}, {COL(colArch), 7}, {"IP", 15}, {COL(colReportedName), 16}, {COL(colStatus), 10}, {COL(colFirstSeen), 16}, {COL(colLastSeen), 16}, {COL(colDecided), 36}},
                  [this] { auto d = devices(); if (d.size() == 1) run([d] { return pendingDeviceProperties(d[0]); }); });
        heading(TR("lblPendingDevicesActions.Text"));
        action(TR("btnRefresh.Text"), [this] { return load(); });
        action(TR("btnApproveAll.Text"), [this] { return approve({}); }, Admin);
        action(TR("btnDeleteRecords.Text"), [this] { return deleteRecords(); }, Admin);
        selectionHeading("Device");
        approve_ = action(TR("btnApprove.Text"), [this] { return approve(waiting()); }, Admin | Selection);
        reject_ = action(TR("btnReject.Text"), [this]() -> Task<> {
            auto d = waiting();
            Batch b = co_await wait(rejectDevices(api, d));
            if (b.ok) status(itemText(d.size(), "Request.Rejected"));
            else if (b.changed) status(TR("OnlySomeRequestsWereRejected.Message"), Tone::Warn);
            else co_return;
            co_await wait(load());
        }, Admin | Selection);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto d = devices();
            Strings shown;
            for (auto &j : d) {
                std::string id = j.has("macAddress") ? j.str("macAddress") : j.str("smbiosGuid");
                shown.push_back(d.size() == 1 ? j.str("requestId") + " (" + id + ")" : trf(section, "Request.Label", j.str("requestId"), id));
            }
            if (!co_await wait(ui::confirm(askAbout("Record.Delete", shown), TR("btnDelete.Text")))) co_return;
            co_await wait(batch(d, [](const Json &j) { return trf(section, "Request2.Label", j.str("requestId")); }, [this](Json j) { return api->remove("api/pending-devices/" + j.str("requestId")); }, itemText(d.size(), "Record.Deleted")));
        }, Admin | Selection);
    }
    void selectionChanged() override {
        bool any = !waiting().empty();
        ui::enable(approve_, any);
        ui::enable(reject_, any);
    }
    Task<> load() override {
        // GCC 14 crashes when a list with a member in it is part of a co_await.
        const std::string path = "api/pending-devices" + query({{"status", filter_.value()}});
        items = co_await wait(api->get(path));
        std::vector<ui::Row> rows;
        for (auto &d : items.items()) {
            std::string s = d.str("status"), decided;
            if (d.has("decidedUtc")) decided = trf(section, "By.Label", formatDate(d.str("decidedUtc")), d.str("decidedBy"), d.str("message").empty() ? "" : " - " + d.str("message"));
            rows.push_back({d.str("requestId"), {d.str("requestId"), d.str("macAddress"), d.str("smbiosGuid"), d.str("architecture"), d.str("ipAddress"), d.str("reportedName"), describeValue("PendingStatus", s), formatDate(d.str("firstSeenUtc")), formatDate(d.str("lastSeenUtc")), decided},
                            s == "Approved" ? Tone::Good : s == "Rejected" ? Tone::Bad : Tone::Warn});
        }
        grid->setRows(std::move(rows), TR("gridDevices.EmptyText"));
    }
    Task<> approve(std::vector<Json> d) {
        Batch b = co_await wait(approveDevices(api, d));
        if (b.ok) status(b.message);
        else if (b.changed) status(TR("OnlySomeRequestsWereApproved.Message"), Tone::Warn);
        else co_return;
        co_await wait(load());
    }
    Task<> deleteRecords() {
        std::string s = filter_.value();
        std::string question = s.empty() ? TR("DeleteEveryRecord.Message") : TR("DeleteEvery" + s + "Record.Message");
        if (!co_await wait(ui::confirm(question, TR("btnDeleteRecords.Text")))) co_return;
        Client::Request r;
        r.method = "DELETE";
        r.path = "api/pending-devices" + query({{"status", s}});
        Json answer = co_await wait(api->send(r));
        status(answer.has("deleted") ? trf(section, "DeletedRecordS.Message", answer.num("deleted")) : TR("RecordsDeleted.Message"));
        co_await wait(load());
    }
};

class ClientLogsPage : public ListPage {
    static constexpr const char *section = "ClientLogsPage";
    std::unique_ptr<ui::Fields> left_, right_;
    std::string query_;
public:
    using ListPage::ListPage;
    Strings topics() override { return {"clientLogs"}; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        Widget bar = content.add(ui::make(xmFormWidgetClass, content.form));
        left_ = std::make_unique<ui::Fields>(bar, 36);
        right_ = std::make_unique<ui::Fields>(bar, 36);
        XtVaSetValues(left_->form(), XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, 49, nullptr);
        XtVaSetValues(right_->form(), XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, 51, XmNrightAttachment, XmATTACH_FORM, nullptr);
        auto fit = [](const std::string &caption) { return wrapText(ui::plain(caption), 15); }; // half a page each
        left_->date("from", fit(TR("From.Label"))).date("to", fit(TR("To.Label"))).number("take", fit(TR("MaxEntries.Label")), 200).done();
        right_->text("mac", fit(TR("MACAddress.Label"))).text("computer", fit(COL(colComputer))).choice("level", fit(COL(colLevel)), describeValues("LogLevel", {"Errors", "Warnings", "Info"}, TR("Any.Label").c_str())).done();
        for (auto &[f, n] : {std::pair{left_.get(), "from"}, {left_.get(), "to"}, {left_.get(), "take"}, {right_.get(), "mac"}, {right_.get(), "computer"}})
            ui::on(f->input(n), XmNactivateCallback, [this](XtPointer) { reload(); });
        makeTable(content, {{COL(colTime), 16}, {COL(colLevel), 9}, {COL(colMac), 18}, {"IP", 15}, {COL(colComputer), 16}, {COL(colPhase), 14}, {COL(colImage), 20}, {COL(colMessage), 60}}, [this] { run([this] { return details(); }); });
        heading(TR("lblLogEntriesActions.Text"));
        action(TR("btnQuery.Text"), [this] { return load(); });
        selectionHeading("Entry");
        action(TR("btnDetails.Text"), [this] { return details(); }, Selection);
    }
    Task<> load() override {
        Json take = left_->value("take");
        query_ = query({{"from", left_->str("from")}, {"to", left_->str("to")}, {"mac", right_->str("mac")}, {"computer", right_->str("computer")}, {"level", right_->str("level")}, {"take", take.isNull() ? "200" : take.text()}});
        co_await wait(loadLive());
    }
    Task<> loadLive() override {
        items = co_await wait(api->get("api/client-logs" + query_));
        std::vector<ui::Row> rows;
        for (auto &e : items.items())
            rows.push_back({e.str("id"), {formatDate(e.str("timestampUtc")), describeValue("LogLevel", e.str("level")), e.str("macAddress"), e.str("ipAddress"), e.str("computerName"), e.str("phase"), e.str("imageName"), e.str("message")},
                            e.str("level") == "Errors" ? Tone::Bad : e.str("level") == "Warnings" ? Tone::Warn : Tone::Normal, false, {{0, dateNumber(e.str("timestampUtc"))}}});
        grid->setRows(std::move(rows), TR("gridLogs.EmptyText"));
    }
    Task<> details() {
        auto s = selected();
        if (s.size() == 1) co_await wait(showJson(trf(section, "LogEntry.Label", s[0].str("id")), s[0]));
        else if (!s.empty()) co_await wait(showJson(trf(section, "LogEntries.Label", s.size()), Json(Json::Array(s))));
    }
};

// ---------------------------------------------------------------- Multicast
class MulticastPage : public ListPage {
    static constexpr const char *section = "MulticastPage";
    std::unique_ptr<ui::Table> clients_;
    Widget start_ = nullptr, stop_ = nullptr, disconnect_ = nullptr, clientsTitle_, session_;
    Json shownClients_ = Json::array();
    std::string shownFor_;
public:
    using ListPage::ListPage;
    Strings topics() override { return {"multicast"}; }
    int pollSeconds() override { return 5; }
    bool alwaysPoll() override { return true; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        makeTable(content, {{COL(colName), 22}, {COL(colImage), 26}, {COL(colType), 13}, {COL(colState), 9}, {COL(colCriteria), 24}, {COL(colClients), 7, true}, {COL(colSession), 22}, {COL(colActivated), 16}, {COL(colError), 30}}, {});
        session_ = content.add(ui::label(content.form, " ", ui::Font::Body, Tone::Muted, 120));
        clientsTitle_ = content.add(ui::label(content.form, TR("lblClients.Text"), ui::Font::Heading));
        clients_ = std::make_unique<ui::Table>(content.form, std::vector<ui::Column>{{COL(colClientMac), 13}, {"IP", 15}, {COL(colComputer), 16}, {COL(colPercent), 9, true}, {COL(colStream), 7, true}, {COL(colJoined), 16}, {COL(colLeft), 16}, {COL(colReason), 30}}, true);
        clients_->setVisibleRows(7);
        clients_->onSelect = [this] { updateClients(); };
        content.add(clients_->widget);
        heading(TR("lblTransmissionsActions.Text"));
        action(TR("btnNew.Text"), [this] { return createTransmission(); }, Admin);
        action(TR("btnRefresh.Text"), [this] { return load(); });
        selectionHeading("Transmission");
        start_ = action(TR("btnStart.Text"), [this]() -> Task<> {
            auto s = startable();
            co_await wait(batch(s, name, [this](Json t) -> Task<> {
                Json started = co_await api->post("api/multicast/" + t.str("id") + "/start");
                if (!started.str("lastError").empty()) throw std::runtime_error(started.str("lastError"));
            }, itemText(s.size(), "Transmission.Started")));
        }, Admin | Selection);
        stop_ = action(TR("btnStop.Text"), [this]() -> Task<> {
            auto s = stoppable();
            co_await wait(batch(s, name, [this](Json t) -> Task<> { co_await api->post("api/multicast/" + t.str("id") + "/stop"); }, itemText(s.size(), "Transmission.Stopped")));
        }, Admin | Selection);
        action(TR("btnDelete.Text"), [this]() -> Task<> {
            auto s = selected();
            if (!co_await wait(ui::confirm(askAbout("Transmission.Delete", names(s)), TR("btnDelete.Text")))) co_return;
            co_await wait(batch(s, name, [this](Json t) { return api->remove("api/multicast/" + t.str("id")); }, itemText(s.size(), "Transmission.Deleted")));
        }, Admin | Selection);
        if (context->admin) heading(TR("lblSelectedClientActions.Text"));
        disconnect_ = action(TR("btnDisconnect.Text"), [this]() -> Task<> {
            std::string owner = shownFor_;
            auto s = connected();
            if (owner.empty() || s.empty()) co_return;
            co_await wait(batch(s, [](const Json &c) { return c.has("computerName") ? c.str("computerName") : c.str("macAddress"); },
                                [this, owner](Json c) { return api->remove("api/multicast/" + owner + "/clients/" + c.str("id")); }, itemText(s.size(), "Client.Disconnected")));
        }, Admin);
    }
    static std::string name(const Json &t) { return t.str("name"); }
    static bool failed(const Json &t) { return !t.str("lastError").empty(); }
    std::vector<Json> startable() const { auto s = selected(); std::erase_if(s, [](auto &t) { return t.str("state") == "Active" && !failed(t); }); return s; }
    std::vector<Json> stoppable() const { auto s = selected(); std::erase_if(s, [](auto &t) { return t.str("state") != "Active"; }); return s; }
    std::vector<Json> connected() const { auto s = chosen(*clients_, shownClients_); std::erase_if(s, [](auto &c) { return c.has("leftUtc"); }); return s; }
    void updateClients() { ui::enable(disconnect_, !connected().empty()); }
    static std::string sessionDetail(const Json &t) {
        if (t.isNull()) return {};
        if (failed(t)) return trf(section, "SenderErrorStartRetries.Message", t.str("lastError"));
        const Json &s = t["session"];
        if (s.isNull()) return t.str("state") == "Active" ? TR("ExportingImageMulticastSessionStarts.Message") : TR("NoSessionTransmissionNotSending.Message");
        Strings streams;
        for (auto &x : s["streams"].items())
            streams.push_back(trf(section, "At.Label", x.str("index"), x.str("address"), x.str("port"), x.num("rateKBps") > 0 ? trf(section, "KBps.Label", x.num("rateKBps")) : TR("Unlimited.Label")));
        return trf(section, "SessionBlocksBytesSHA256.Message", s.str("sessionId"), formatBytes(s.num("fileLength")), s.str("totalBlocks"), s.str("blockSize"), s.str("sha256"), join(streams, "; "), s.flag("fallbackToUnicast") ? TR("On.Label") : TR("Off.Label"));
    }
    void selectionChanged() override {
        if (!clients_) return;
        Json t = single();
        auto s = startable();
        ui::enable(start_, !s.empty());
        if (start_) ui::setLabel(start_, ui::plain(!s.empty() && std::all_of(s.begin(), s.end(), [](auto &x) { return x.str("state") == "Active"; }) ? TR("Retry.Label") : TR("btnStart.Text")));
        ui::enable(stop_, !stoppable().empty());
        shownClients_ = t["clients"];
        std::string before = std::exchange(shownFor_, t.str("id"));
        std::vector<ui::Row> rows;
        for (auto &c : shownClients_.items())
            rows.push_back({c.str("id"), {c.str("macAddress"), c.str("ipAddress"), c.str("computerName"), c.str("percentComplete") + "%", c.str("stream"), formatDate(c.str("joinedUtc")), formatDate(c.str("leftUtc")), c.str("disconnectReason")},
                            c.str("disconnectReason").empty() ? Tone::Normal : Tone::Bad, false, {{3, double(c.num("percentComplete"))}}});
        clients_->setRows(std::move(rows), TR("gridClients.EmptyText"));
        ui::setLabel(clientsTitle_, !t.isNull() ? trf(section, "Clients2.Label", t.str("name")) : selected().size() > 1 ? TR("SelectSingleTransmissionSeeClients.Message") : TR("lblClients.Text"));
        ui::setLabel(session_, sessionDetail(t).empty() ? " " : sessionDetail(t), 120);
        ui::setTone(session_, failed(t) ? Tone::Bad : Tone::Muted);
        // The list has no clients: ask for the transmission itself.
        if (!shownFor_.empty() && shownFor_ != before && !loading_) reload();
    }
    Task<> load() override {
        Json list = co_await wait(api->get("api/multicast"));
        std::string id = grid->current();
        if (!id.empty()) {
            Json full;
            try { full = co_await wait(api->get("api/multicast/" + id)); }
            catch (const ApiError &e) { if (e.status != 404) throw; }
            Json::Array merged = list.items();
            for (auto &t : merged) if (t.str("id") == id && !full.isNull()) t = full;
            list = Json(merged);
        }
        items = list;
        std::vector<ui::Row> rows;
        for (auto &t : items.items()) {
            Strings criteria;
            if (t.has("startClientThreshold")) criteria.push_back(trf(section, "Clients.Label", t.str("startClientThreshold")));
            if (t.has("startTimeUtc")) criteria.push_back(formatDate(t.str("startTimeUtc")));
            std::string session, state = t.str("state");
            const auto &streams = t["session"]["streams"].items();
            if (!streams.empty()) session = streams[0].str("address") + ":" + streams[0].str("port") + (streams.size() > 1 ? " +" + std::to_string(streams.size() - 1) : "");
            else if (state == "Active" && !failed(t)) session = TR("Preparing.Message");
            rows.push_back({t.str("id"), {t.str("name"), t.str("imageName").empty() ? TR("UnknownImage.Label") : t.str("imageName"), describeValue("MulticastType", t.str("type")), describeValue("MulticastState", state),
                                          criteria.size() == 2 ? trf(section, "Or.Label", criteria[0], criteria[1]) : join(criteria, ""), t.str("connectedClients"), session, formatDate(t.str("activatedUtc")), t.str("lastError")},
                            failed(t) || state == "Stopped" ? Tone::Bad : state == "Active" ? Tone::Good : Tone::Warn});
        }
        loading_ = true;
        grid->setRows(std::move(rows), TR("gridTransmissions.EmptyText"));
        loading_ = false;
    }
    bool loading_ = false;
};

// ---------------------------------------------------------------- Jobs
class JobsPage : public ListPage {
    static constexpr const char *section = "JobsPage";
    Widget auto_, download_;
public:
    using ListPage::ListPage;
    Strings topics() override { return ui::isSet(auto_) ? Strings{"jobs"} : Strings{}; }
    int pollSeconds() override { return 2; }
    void build(ui::Box &content) override {
        lead(content, TR("lblLead.Text"));
        makeTable(content, {{COL(colCreated), 16}, {COL(colType), 16}, {COL(colDescription), 52}, {COL(colStatus), 11}, {COL(colProgress), 28}, {COL(colRequestedBy), 20}, {COL(colCompleted), 16}}, [this] { run([this] { return jobProperties(api, selected()); }); });
        heading(TR("lblJobsActions.Text"));
        action(TR("btnRefresh.Text"), [this] { return load(); });
        widget([this](Widget p) { return auto_ = ui::toggle(p, TR("btnAutoRefresh.Text"), true, [this] { if (ui::isSet(auto_)) reload(); }); });
        selectionHeading("Job");
        action(TR("btnDetails.Text"), [this] { return jobProperties(api, selected()); }, Selection);
        download_ = action(TR("btnDownload.Text"), [this] { Json j = single(); return downloadJobFile(j, jobResult(j).str("name")); }, Admin | Single);
    }
    void selectionChanged() override {
        Json j = single();
        ui::enable(download_, j.str("status") == "Succeeded" && j.str("type") == "ExportImage" && jobResult(j).flag("staged"));
    }
    Task<> load() override {
        items = co_await wait(api->get("api/jobs?take=100"));
        std::vector<ui::Row> rows;
        for (auto &j : items.items())
            rows.push_back({j.str("id"), {formatDate(j.str("createdUtc")), describeValue("JobType", j.str("type")), jobText(j), describeValue("JobStatus", j.str("status")), describeJobProgress(j), j.str("requestedBy"), formatDate(j.str("completedUtc"))}, jobTone(j), false,
                            {{0, dateNumber(j.str("createdUtc"))}, {4, double(j.num("progress"))}, {6, dateNumber(j.str("completedUtc"))}}});
        grid->setRows(std::move(rows), TR("gridJobs.EmptyText"));
    }
};

// ---------------------------------------------------------------- Settings
class SettingsPage : public Page {
    static constexpr const char *section = "SettingsPage";
    std::vector<std::unique_ptr<ui::Fields>> forms_;
    Json current_;
    ui::Combo architecture_;
    Widget unattend_, remove_ = nullptr, console_ = nullptr, consoleLink_ = nullptr;
    Widget holder_ = nullptr, tabs_ = nullptr;
public:
    using Page::Page;
    void build(ui::Box &content) override {
        holder_ = content.add(ui::make(xmFormWidgetClass, content.form), true);
        heading(TR("lblSettingsActions.Text"));
        action(TR("btnSave.Text"), [this] { return save(); }, Admin);
        action(context->admin ? TR("btnReload.Text") : tr("ImagesPage", "btnRefresh.Text"), [this]() -> Task<> {
            if (hasEdits() && !co_await wait(ui::confirm(tr("Motif", "Unsaved"), tr("Motif", "Discard")))) co_return;
            co_await wait(load());
        });
    }
    bool hasEdits() override {
        bool edited = false;
        for (size_t i = 0; tabs_ && i < settings_; ++i)
            forms_[i]->each([&](const std::string &name, Json value) { if (current_.has(name) ? !(current_[name.c_str()] == value) : !value.isNull() && !value.text().empty() && value.text() != "false") edited = true; });
        return edited;
    }
    Task<> saveEdits() override { return save(); }
    std::string consoleAddress() const { return "http://" + Endpoint{api->endpoint.host, 8351, false}.hostPort(); }
    void showSettings() {
        const Json &s = current_;
        bool web = s.has("webConsoleEnabled");
        std::string arch = tabs_ ? architecture_.value() : "amd64";
        Widget shown = tabs_ ? XmTabStackSelected() : nullptr;
        int index = 0;
        if (shown) { WidgetList kids; Cardinal n; XtVaGetValues(tabs_, XmNchildren, &kids, XmNnumChildren, &n, nullptr); for (Cardinal i = 0; i < n && kids[i] != shown; ++i) if (XtIsSubclass(kids[i], xmFormWidgetClass)) ++index; } // the first child is the row of tabs
        if (tabs_) XtDestroyWidget(tabs_);
        forms_.clear();
        ui::Tabs tabs(holder_);
        tabs_ = tabs.widget;
        XtVaSetValues(tabs_, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
        auto page = [&](const char *title) -> ui::Fields & {
            Widget tab = tabs.page(TR(title)), inside;
            Widget scroll = ui::scrolledForm(tab, &inside, 640, 420);
            XtVaSetValues(scroll, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
            forms_.push_back(std::make_unique<ui::Fields>(inside, 42));
            XtVaSetValues(forms_.back()->form(), XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNtopOffset, 8, XmNleftOffset, 8, XmNrightOffset, 8, nullptr);
            return *forms_.back();
        };
        auto choice = [&](ui::Fields &f, const char *name, const char *label, const char *kind, const Strings &values) { f.choice(name, TR(label), describeValues(kind, values), s.str(name)); };
        auto &response = page("tpClientResponse.Text");
        choice(response, "responsePolicy", "ResponsePolicy.Label", "ResponsePolicy", enums::responsePolicies);
        response.check("requireApprovalForUnknown", TR("RequireApprovalUnknownClients.Label"), s.flag("requireApprovalForUnknown"));
        for (auto &[n, l] : {std::pair{"pendingPollIntervalSeconds", "PendingPollIntervalS.Label"}, {"pendingMaxRetries", "PendingMaxRetries.Label"}, {"pendingRecordRetentionDays", "KeepDecidedRecordsDays.Label"}}) response.number(n, TR(l), s[n]);
        response.text("pendingMessage", TR("PendingMessage.Label"), s.str("pendingMessage")).done();
        auto &naming = page("tpNaming.Text");
        naming.text("namingPolicy", TR("NamingPolicyFirstLastUsername.Message"), s.str("namingPolicy"));
        choice(naming, "accountLocation", "ComputerAccountLocation.Label", "AccountLocation", enums::accountLocations);
        naming.text("domain", TR("Domain.Label"), s.str("domain")).text("organizationalUnit", TR("OUSpecific.Label"), s.str("organizationalUnit")).check("joinDomain", TR("JoinClientsDomain.Label"), s.flag("joinDomain"));
        choice(naming, "defaultJoinRights", "DefaultJoinRights.Label", "JoinRights", enums::joinRights);
        naming.text("defaultJoinUser", TR("DefaultJoinUser.Label"), s.str("defaultJoinUser")).text("defaultBootProgram", TR("DefaultBootProgram.Label"), s.str("defaultBootProgram")).done();
        auto &logging = page("tpLogging.Text");
        logging.check("clientLoggingEnabled", TR("ClientLoggingEnabled.Label"), s.flag("clientLoggingEnabled"));
        choice(logging, "clientLoggingLevel", "Level.Label", "LogLevel", enums::logLevels);
        logging.number("clientLogRetentionDays", TR("RetentionDays.Label"), s["clientLogRetentionDays"]).done();
        auto &multicast = page("tpMulticast.Text");
        multicast.text("multicastAddressStart", TR("FirstAddress.Label"), s.str("multicastAddressStart")).text("multicastAddressEnd", TR("LastAddress.Label"), s.str("multicastAddressEnd"))
            .number("multicastPortStart", TR("FirstUDPPort.Label"), s["multicastPortStart"]).number("multicastPortEnd", TR("LastUDPPort.Label"), s["multicastPortEnd"]);
        choice(multicast, "multicastTransferMode", "TransferMode.Label", "TransferMode", enums::transferModes);
        for (auto &[n, l] : {std::pair{"multicastSlowClientThresholdKbps", "SlowClientThresholdKBps0.Message"}, {"multicastMaxRateKbps", "FastestStreamRateKBps0.Message"}, {"multicastTimeToLive", "TimeLive1LocalSubnet.Message"}}) multicast.number(n, TR(l), s[n]);
        multicast.check("multicastFallbackToUnicast", TR("FallBackUnicast.Label"), s.flag("multicastFallbackToUnicast")).done();
        console_ = consoleLink_ = nullptr;
        if (web) {
            auto &f = page("tpWebConsole.Text");
            f.heading(TR("lblWebConsoleHeading.Text")).note(TR("lblWebConsoleInfo.Text"), Tone::Normal, 90).check("webConsoleEnabled", TR("WebConsoleEnabled.Label"), s.flag("webConsoleEnabled"));
            console_ = ui::label(f.form(), TR("WebConsoleChecking.Label"), ui::Font::Bold, Tone::Muted, 90);
            f.wide(console_);
            f.wide(ui::buttonRow(f.form(), {{consoleAddress(), [this] { openExternally(consoleAddress()); }}}));
            f.note(TR("lblWebConsoleNote.Text"), Tone::Muted, 90).done();
        }
        if (!context->admin) for (auto &f : forms_) ui::enable(f->form(), false);
        settings_ = forms_.size();
        // Client unattend works on its own, not with Save.
        auto &f = page("tpUnattend.Text");
        f.note(TR("lblUnattendHint.Text"), Tone::Normal, 90);
        Options architectures;
        for (auto &a : enums::architectures) architectures.emplace_back(a, a);
        f.custom(TR("lblArchitecture.Text"), [&](Widget p) { architecture_ = ui::Combo(p, architectures, arch); return architecture_.widget; });
        architecture_.onChange([this] { run([this] { return showUnattend(); }); });
        unattend_ = ui::label(f.form(), " ", ui::Font::Body, Tone::Muted, 90);
        f.wide(unattend_);
        std::vector<std::pair<std::string, ui::Action>> buttons{{tr("Motif", "View"), [this] { run([this] { return viewUnattend(); }); }}};
        if (context->admin) {
            buttons.emplace_back(TR("btnEditUnattend.Text"), [this] { run([this] { return selectUnattend(); }); });
            buttons.emplace_back(TR("btnRemoveUnattend.Text"), [this] { run([this] { return removeUnattend(); }); });
        }
        std::vector<Widget> made;
        f.wide(ui::buttonRow(f.form(), buttons, &made)).done();
        view_ = made[0];
        remove_ = made.size() > 2 ? made[2] : nullptr;
        ui::paint(holder_);
        // A new one opens on its first page.
        if (index) if (Widget w = XmTabStackIndexToWidget(tabs_, index)) XmTabStackSelectTab(w, False);
    }
    Widget XmTabStackSelected() { return XmTabStackGetSelectedTab(tabs_); }
    Task<> load() override {
        current_ = co_await wait(api->get("api/server/settings"));
        showSettings();
        co_await wait(showUnattend());
        co_await wait(showConsole(1));
    }
    Task<> save() {
        if (current_.isNull()) co_return;
        Json merged = current_;
        for (size_t i = 0; i < settings_; ++i) forms_[i]->each([&](const std::string &name, Json value) { merged.set(name, std::move(value)); });
        bool before = current_.flag("webConsoleEnabled");
        current_ = co_await wait(api->put("api/server/settings", merged));
        showSettings();
        status(TR("SettingsSaved.Message"));
        co_await wait(showUnattend());
        co_await wait(showConsole(current_.flag("webConsoleEnabled") && !before ? 10 : 1));
    }
    Task<> showConsole(int tries) {
        if (!console_) co_return;
        auto say = [this](const char *key, Tone tone) { if (console_) { ui::setLabel(console_, "●  " + TR(key), 90); ui::setTone(console_, tone); } };
        if (!current_.flag("webConsoleEnabled")) { say("WebConsoleOff.Label", Tone::Muted); co_return; }
        say("WebConsoleChecking.Label", Tone::Muted);
        std::string host = api->endpoint.host;
        Widget shown = console_;
        bool answers = co_await wait(background([host, tries] {
            for (int i = 0; i < tries; ++i) {
                if (i) usleep(500000);
                if (portAnswers(host, "8351")) return true;
            }
            return false;
        }));
        if (console_ == shown) say(answers ? "WebConsoleOn.Label" : "WebConsoleNoAnswer.Message", answers ? Tone::Good : Tone::Warn);
    }
    static bool portAnswers(const std::string &host, const char *port) {
        addrinfo hints{}, *list = nullptr;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), port, &hints, &list)) return false;
        bool good = false;
        for (addrinfo *a = list; a && !good; a = a->ai_next) {
            int s = socket(a->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (s < 0) continue;
            if (connect(s, a->ai_addr, a->ai_addrlen) == 0) good = true;
            else if (errno == EINPROGRESS) {
                pollfd p{s, POLLOUT, 0};
                int error = 1;
                socklen_t n = sizeof error;
                good = poll(&p, 1, 2000) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &error, &n) == 0 && !error;
            }
            close(s);
        }
        freeaddrinfo(list);
        return good;
    }
    std::string unattendPath() const { return "api/server/client-unattend/" + architecture_.value(); }
    Task<> showUnattend() {
        std::string path = unattendPath();
        auto xml = co_await wait(api->xml(path));
        if (path != unattendPath()) co_return; // another one was chosen meanwhile
        bool has = xml && !trim(*xml).empty();
        ui::setLabel(unattend_, has ? TR("ServerHasClientUnattend.Message") : TR("NoClientUnattendArchitecture.Message"), 90);
        ui::enable(view_, has);
        ui::enable(remove_, has);
    }
    Task<> viewUnattend() {
        std::string arch = architecture_.value();
        auto xml = co_await wait(api->xml(unattendPath()));
        if (xml) co_await wait(ui::showText(TR("tpUnattend.Text") + " - " + arch, *xml));
    }
    Task<> selectUnattend() {
        std::string path = unattendPath(), arch = architecture_.value();
        std::string xml = co_await wait(openXmlFile(trf(section, "SelectClientUnattendFile.Message", arch)));
        if (xml.empty()) co_return;
        co_await wait(api->setXml(path, xml));
        status(TR("SettingsSaved.Message"));
        co_await wait(showUnattend());
    }
    Task<> removeUnattend() {
        std::string path = unattendPath(), arch = architecture_.value();
        if (!co_await wait(ui::confirm(trf(section, "RemoveClientUnattend.Question", arch), TR("btnRemoveUnattend.Text")))) co_return;
        co_await wait(api->setXml(path, ""));
        status(trf(section, "ClientUnattendRemoved.Message", arch));
        co_await wait(showUnattend());
    }
private:
    Widget view_ = nullptr;
    size_t settings_ = 0;
};
} // namespace

PagePtr createPage(const std::string &key, ContextPtr c) {
    if (key.starts_with("ImageGroup:")) return std::make_shared<ImagesPage>(c, key.substr(11));
    if (key.starts_with("DriverGroup:")) return std::make_shared<DriverGroupPage>(c, key.substr(12));
    if (key == "ImageGroupsNode") return std::make_shared<ImageGroupsPage>(c);
    if (key == "DriverPackagesNode") return std::make_shared<DriversPage>(c);
    if (key == "DriverGroupsNode") return std::make_shared<DriverGroupsPage>(c);
    if (key == "ComputersNode") return std::make_shared<ComputersPage>(c);
    if (key == "PendingNode") return std::make_shared<PendingDevicesPage>(c);
    if (key == "ClientLogsNode") return std::make_shared<ClientLogsPage>(c);
    if (key == "MulticastNode") return std::make_shared<MulticastPage>(c);
    if (key == "JobsNode") return std::make_shared<JobsPage>(c);
    if (key == "SettingsNode") return std::make_shared<SettingsPage>(c);
    return std::make_shared<OverviewPage>(c);
}
