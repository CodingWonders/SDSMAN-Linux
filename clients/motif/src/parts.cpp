#include "parts.h"
#include "iris.h"
#include <Xm/XmAll.h>
#include <algorithm>
#include <filesystem>
#include <libxml/parser.h>

using ui::Tone;

// ---------------------------------------------------------------- Shared dialogs
Task<bool> transfer(std::string title, std::string text, std::function<void(Progress, CancelFlag)> work) {
    auto progress = std::make_shared<std::atomic<int>>(-1);
    auto cancel = newCancel();
    ui::Dialog d(title, false, ui::Kind::Working);
    Widget message = d.body.add(ui::label(d.body.form, text + "\n ", ui::Font::Body, Tone::Normal, 80));
    ui::ProgressBar bar(d.body.form);
    d.body.add(bar.widget);
    d.buttons("", tr("TransferProgressDialog", "btnCancel.Text"));
    d.mayClose = [cancel, &d] { *cancel = true; ui::enable(d.cancel, false); return false; };
    d.width = 560;
    d.show();
    spawn([gone = d.gone(), progress, bar, message, text]() mutable -> Task<> {
        double start = nowSeconds();
        while (!*gone) {
            int p = *progress;
            bar.set(p);
            double worked = nowSeconds() - start;
            std::string more = " ";
            if (p >= 1 && p <= 100 && worked >= 3) more = std::to_string(p) + "%, " + trf("JobProgress", "Left.Label", formatDuration(worked * (100 - p) / p));
            ui::setLabel(message, wrapText(text, 80) + "\n" + more);
            co_await delay(300);
        }
    });
    bool done = true;
    try { co_await background([work, progress, cancel] { work(progress, cancel); return true; }); }
    catch (const Cancelled &) { done = false; }
    co_return done;
}
Task<Json> waitForJob(ClientPtr api, Json job, CancelFlag cancel, std::function<void(int)> progress) {
    while (!job.isNull() && !jobFinished(job)) {
        co_await delay(1000);
        if (cancel && *cancel) throw Cancelled();
        job = co_await api->get("api/jobs/" + seg(job.str("id")));
        if (progress) progress(int(job.num("progress")));
    }
    co_return job;
}
static std::string describeJob(const Json &job) {
    std::string text = job.str("description") + "\n" + describeValue("JobStatus", job.str("status")) + " (" + describeJobProgress(job) + ")";
    return job.str("stage").empty() ? text : text + "\n" + job.str("stage");
}
Task<Json> trackJob(ClientPtr api, Json job, std::string title) {
    if (job.str("id").empty()) co_return Json();
    ui::Dialog d(title, false, ui::Kind::Working);
    Widget message = d.body.add(ui::label(d.body.form, describeJob(job), ui::Font::Body, Tone::Normal, 80));
    ui::ProgressBar bar(d.body.form);
    d.body.add(bar.widget);
    Widget error = d.body.add(ui::label(d.body.form, " ", ui::Font::Body, Tone::Bad, 80));
    d.buttons("", tr("JobProgressDialog", "btnClose.Text"));
    d.width = 580;
    auto state = std::make_shared<std::pair<Json, bool>>(job, false);
    auto ended = std::make_shared<bool>(false);
    spawn([=, &d, gone = d.gone()]() mutable -> Task<> {
        while (!jobFinished(state->first)) {
            co_await delay(1000);
            if (*gone || *ended) co_return;
            std::string problem;
            Json latest;
            try { latest = co_await api->get("api/jobs/" + seg(job.str("id"))); }
            catch (const std::exception &e) { problem = describeError(e); }
            if (*gone || *ended) co_return;
            if (!latest.isNull()) state->first = latest;
            ui::setLabel(error, problem.empty() ? " " : problem, 80);
            ui::setLabel(message, describeJob(state->first), 80);
            bar.set(int(state->first.num("progress")));
        }
        state->second = true;
        if (state->first.str("status") == "Succeeded") { d.close(true); co_return; }
        ui::setLabel(error, state->first.str("error").empty() ? " " : state->first.str("error"), 80);
        ui::setLabel(d.cancel, tr("JobProgressDialog", "Close.Label"));
    });
    co_await d.run();
    *ended = true;
    co_return state->second ? state->first : Json();
}
Task<> showJson(std::string title, Json value) { co_await ui::showText(title, value.dump(2)); }
Task<std::string> openXmlFile(std::string title) {
    std::string path = co_await ui::openFile(title, "*.xml");
    co_return path.empty() ? "" : readXmlFile(path);
}
std::string readXmlFile(const std::string &path) {
    std::string xml = trim(readFile(path));
    if (xml.starts_with("\xEF\xBB\xBF")) xml.erase(0, 3);
    std::string problem = xml.empty() ? "XML" : checkXml(xml);
    if (!problem.empty()) throw std::runtime_error(trf("SettingsPage", "NotValidXMLFile.Message", std::filesystem::path(path).filename().string(), problem));
    return xml;
}
Task<bool> editAcl(ClientPtr api, std::string title, std::string path) {
    Json acl = co_await api->get(path);
    ui::Dialog d(title, true);
    AclPanel panel(d.body.form, true);
    d.body.add(panel.form(), true);
    panel.set(acl);
    d.buttons(tr("AclEditorDialog", "btnOk.Text"), tr("AclEditorDialog", "btnCancel.Text"));
    d.width = 720;
    d.height = 520;
    d.accept = [&]() -> Task<bool> {
        co_await api->put(path, panel.get());
        co_return true;
    };
    co_return co_await d.run();
}
Task<> aboutDialog() {
    const char *section = "AboutDialog";
    ui::Dialog d("", false, ui::Kind::Information);
    d.body.add(ui::label(d.body.form, tr(section, "lblName.Text") + " " + tr(section, "lblNameEnd.Text"), ui::Font::Title));
    d.body.add(ui::label(d.body.form, trf(section, "Version.Label", SDSMAN_VERSION) + " - Motif", ui::Font::Bold));
    d.body.add(ui::label(d.body.form, tr("Motif", "AboutText"), ui::Font::Body, Tone::Normal, 80));
    ui::Tabs tabs(d.body.form);
    Widget credits = tabs.page(tr(section, "lnkCredits.Text")), licenses = tabs.page(tr(section, "lnkLicenses.Text"));
    auto fill = [](Widget page, const std::string &text) {
        Widget t = ui::textArea(page, text, 9, false, false);
        XtVaSetValues(XtParent(t), XmNheight, ui::lineHeight() * 9, nullptr);
        XtVaSetValues(XtParent(t), XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
    };
    fill(credits, tr("Motif", "Credits"));
    fill(licenses, tr("Motif", "Licenses"));
    d.body.add(tabs.widget, true);
    for (auto &[key, address] : {std::pair{"btnGitHub.AccessibleName", "https://github.com/CodingWonders/SDSMAN"}, {"btnWebsite.AccessibleName", "https://codingwonders.github.io"},
                                 {"btnForum.AccessibleName", "https://forums.mydigitallife.net/threads/discussion-dismtools.87263/"}, {"btnDiscord.AccessibleName", "https://discord.gg/5TxEmKXNwu"}})
        d.body.add(ui::button(d.body.form, tr(section, key), [address] { openExternally(address); }));
    d.buttons(tr(section, "btnOK.Text"), "");
    d.width = 710;
    d.height = 560;
    co_await d.run();
}
std::string prettyXml(const std::string &xml) {
    xmlKeepBlanksDefault(0);
    auto doc = xmlReadMemory(xml.data(), int(xml.size()), nullptr, nullptr, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_NOBLANKS);
    if (!doc) return xml;
    xmlChar *out = nullptr;
    int n = 0;
    xmlDocDumpFormatMemoryEnc(doc, &out, &n, "UTF-8", 1);
    std::string text(reinterpret_cast<char *>(out), size_t(n));
    xmlFree(out);
    xmlFreeDoc(doc);
    return text;
}
bool badFileName(const std::string &name) {
    return name.find_first_of("\\/:*?\"<>|") != std::string::npos || std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; });
}
Task<> runAll(std::vector<Json> &items, bool &changed, std::string nameField, std::function<Task<>(Json)> work) {
    size_t count = items.size();
    Strings failures;
    std::vector<Json> left;
    for (auto item : std::vector<Json>(items)) {
        std::string problem;
        try { co_await work(item); changed = true; }
        catch (const std::exception &e) { problem = describeError(e); }
        if (problem.empty()) continue;
        failures.push_back((count == 1 ? "" : item.str(nameField) + ": ") + problem);
        left.push_back(item);
    }
    items = left;
    if (!failures.empty()) throw std::runtime_error(join(failures, "\n"));
}

// ---------------------------------------------------------------- SourcePicker
SourcePicker::SourcePicker(Widget parent, ClientPtr api, std::string pattern, const std::string &localCaption, const std::string &serverCaption) : box_(ui::Box::column(parent, 4)), api_(std::move(api)) {
    if (!serverCaption.empty()) {
        box_.add(ui::label(box_.form, serverCaption));
        server_ = box_.add(ui::textField(box_.form));
    }
    box_.add(ui::label(box_.form, localCaption));
    box_.add(ui::fileRow(box_.form, &local_, tr("SourcePicker", "btnBrowse.Text"), [this, pattern, localCaption] {
        ui::start([local = local_, pattern, localCaption]() -> Task<> {
            std::string path = co_await ui::openFile(localCaption, pattern);
            if (!path.empty()) ui::setText(local, path);
        });
    }));
    box_.done();
}
SourcePicker::~SourcePicker() {
    for (auto &id : uploads_)
        spawn([api = api_, id]() -> Task<> { try { co_await api->remove("api/uploads/" + seg(id), true); } catch (const std::exception &) {} });
}
std::string SourcePicker::shown() const { auto l = localFile(); return !l.empty() || !server_ ? l : trim(ui::textOf(server_)); }
Task<SourcePicker::Source> SourcePicker::resolve() {
    std::string local = localFile();
    if (local.empty()) {
        if (!server_) throw std::runtime_error(tr("SourcePicker", "ChooseFileComputer.Message"));
        std::string path = trim(ui::textOf(server_));
        if (path.empty()) throw std::runtime_error(tr("SourcePicker", "EnterPathServerChooseFile.Message"));
        co_return Source{path, ""};
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(local, ec)) throw std::runtime_error(trf("SourcePicker", "LocalFileDoesNotExist.Message", local));
    if (local != uploadedFile_ || uploads_.empty()) {
        std::string name = std::filesystem::path(local).filename().string();
        auto answer = std::make_shared<std::string>();
        auto client = api_;
        bool done = co_await transfer(tr("SourcePicker", "Uploading.Label"), trf("SourcePicker", "SendingServer.Message", name, formatBytes(int64_t(std::filesystem::file_size(local, ec)))), [client, local, name, answer](Progress p, CancelFlag c) {
            Client::Request r;
            r.method = "POST";
            r.path = "api/uploads" + query({{"fileName", name}});
            r.uploadFile = local;
            r.timeoutMs = 0;
            r.progress = p;
            r.cancel = c;
            *answer = client->perform(r);
        });
        if (!done) throw Cancelled();
        uploads_.push_back(Json::parse(*answer).str("uploadId"));
        uploadedFile_ = local;
    }
    co_return Source{"", uploads_.back()};
}

// ---------------------------------------------------------------- Wizard
Wizard::Wizard(const std::string &title) : dialog(title) {
    title_ = dialog.body.add(ui::label(dialog.body.form, " ", ui::Font::Heading));
    subtitle_ = dialog.body.add(ui::label(dialog.body.form, " ", ui::Font::Body, Tone::Muted));
    dialog.body.add(ui::separator(dialog.body.form));
    stack_ = dialog.body.add(ui::make(xmFormWidgetClass, dialog.body.form, ui::Args()(XmNresizePolicy, XmRESIZE_NONE)(XmNwidth, ui::scaled(756))(XmNheight, ui::scaled(420))), true);
    back_ = dialog.backButton(tr("ImageAddWizard", "btnBack.Text"), [this] { if (page_ > 0) go(page_ - 1); });
    dialog.buttons(tr("ImageAddWizard", "btnNext.Text"), tr("ImageAddWizard", "btnCancel.Text"));
    dialog.accept = [this]() -> Task<bool> {
        if (page_ == donePage) co_return true;
        int to = co_await next(page_);
        if (to == Finish) co_return true;
        if (to >= 0) go(to);
        co_return false;
    };
}
ui::Box &Wizard::page(const std::string &title, const std::string &subtitle) {
    Widget f = XtVaCreateWidget("page", xmFormWidgetClass, stack_, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
    pages_.push_back(std::make_unique<Page>(Page{ui::Box(f, true, 8), title, subtitle}));
    return pages_.back()->box;
}
void Wizard::go(int to) {
    page_ = to;
    for (int i = 0; i < int(pages_.size()); ++i) if (i != to) XtUnmanageChild(pages_[size_t(i)]->box.form);
    ui::setLabel(title_, pages_[size_t(to)]->title);
    ui::setLabel(subtitle_, pages_[size_t(to)]->subtitle.empty() ? " " : pages_[size_t(to)]->subtitle, 100);
    XtManageChild(pages_[size_t(to)]->box.form);
    bool running = to == runPage, done = to == donePage;
    ui::enable(back_, to > 0 && !running && !done);
    if (dialog.ok) {
        ui::enable(dialog.ok, !running);
        std::string text = nextText ? nextText(to) : "";
        if (done) text = tr("ImageAddWizard", "Finish.Label");
        ui::setLabel(dialog.ok, ui::plain(text.empty() ? tr("ImageAddWizard", "btnNext.Text") : text));
        ui::enable(dialog.cancel, !done);
        ui::setLabel(dialog.cancel, running ? tr("ImageAddWizard", "Close.Label") : tr("ImageAddWizard", "btnCancel.Text"));
    }
    if (shown) shown(to);
    ui::paint(pages_[size_t(to)]->box.form);
    // Enter goes on, also on a page that begins with a button.
    runLater(50, [this, gone = dialog.gone()] {
        if (*gone || !dialog.ok) return;
        Widget w = XmGetFocusWidget(dialog.form);
        if (w && XtIsSubclass(w, xmPushButtonWidgetClass) && XtIsSensitive(dialog.ok)) ui::focus(dialog.ok);
    });
}
Task<bool> Wizard::run() {
    for (auto &p : pages_) p->box.done();
    dialog.show();
    go(page_);
    co_return co_await dialog.run();
}
void Wizard::runPageWidgets(ui::Box &box, const std::string &note) {
    stage_ = box.add(ui::label(box.form, " \n ", ui::Font::Body, Tone::Normal, 90));
    bar_ = std::make_unique<ui::ProgressBar>(box.form);
    box.add(bar_->widget);
    note_ = box.add(ui::label(box.form, note, ui::Font::Body, Tone::Muted, 90));
}
void Wizard::setNote(const std::string &note) {
    if (!*dialog.gone()) ui::setLabel(note_, note, 90);
}
void Wizard::setProgress(const std::string &text, int percent) {
    if (*dialog.gone()) return;
    ui::setLabel(stage_, text.empty() ? " " : text, 90);
    bar_->set(percent);
}
void Wizard::showJob(const Json &job) { setProgress(describeJob(job), int(job.num("progress"))); }
void Wizard::follow(ClientPtr api, Json *job, std::function<void()> finished) {
    // The dialog hides when it is closed, before the wizard itself goes.
    spawn([=, this, gone = dialog.gone(), state = *job]() mutable -> Task<> {
        while (true) {
            if (*gone) co_return;
            *job = state;
            showJob(state);
            if (jobFinished(state)) break;
            co_await delay(1000);
            if (*gone) co_return;
            std::string problem;
            Json latest;
            try { latest = co_await api->get("api/jobs/" + seg(state.str("id"))); }
            catch (const std::exception &e) { problem = describeError(e); }
            if (*gone) co_return;
            if (!latest.isNull()) state = latest;
            dialog.setStatus(problem, Tone::Bad);
        }
        finished();
        go(donePage);
    });
}

// ---------------------------------------------------------------- AclPanel
AclPanel::AclPanel(Widget parent, bool editable) : box_(ui::Box::column(parent, 6)) {
    const char *s = "AclEditorDialog";
    inherit_ = box_.add(ui::toggle(box_.form, tr(s, "chkInheritFromParent.Text"), false, [this] { dirty = true; }));
    ui::enable(inherit_, editable);
    box_.add(ui::label(box_.form, tr(s, "lblEntries.Text"), ui::Font::Body, Tone::Normal, 95));
    table_ = std::make_unique<ui::Table>(box_.form, std::vector<ui::Column>{{tr(s, "colIdentity.HeaderText"), 46}, {tr(s, "colAccess.HeaderText"), 14}, {tr(s, "colType.HeaderText"), 10}}, true);
    table_->setVisibleRows(6);
    box_.add(table_->widget, true);
    if (editable) {
        ui::Box row = ui::Box::row(box_.form);
        identity_ = row.add(ui::textField(row.form), true);
        access_ = ui::Combo(row.form, describeValues("Access", enums::aclAccess), "Read");
        type_ = ui::Combo(row.form, describeValues("EntryType", {"Allow", "Deny"}), "Allow");
        for (auto *c : {&access_, &type_}) { XtVaSetValues(c->widget, XmNcolumns, 12, nullptr); row.add(c->widget); }
        auto add = [this] {
            std::string who = trim(ui::textOf(identity_));
            if (who.empty()) { ui::focus(identity_); return; }
            Json e;
            entries_.push_back(e.set("identity", who).set("access", access_.value()).set("allow", type_.value() != "Deny").set("inherited", false));
            ui::setText(identity_, "");
            dirty = true;
            show();
        };
        ui::on(identity_, XmNactivateCallback, [add](XtPointer) { add(); });
        row.add(ui::button(row.form, tr(s, "btnAddEntry.Text"), add));
        row.add(ui::button(row.form, tr(s, "btnRemoveEntry.Text"), [this] {
            auto keys = table_->selected();
            for (size_t i = entries_.size(); i-- > 0;) if (std::find(keys.begin(), keys.end(), std::to_string(i)) != keys.end()) entries_.erase(entries_.begin() + long(i));
            dirty = dirty || !keys.empty();
            table_->select({});
            show();
        }));
        row.done();
        box_.add(row.form);
    }
    box_.add(ui::label(box_.form, tr(s, "lblInherited.Text")));
    inherited_ = ui::textArea(box_.form, "", 5, false);
    box_.add(XtParent(inherited_));
    box_.done();
}
void AclPanel::set(const Json &acl) {
    entries_.clear();
    std::string inherited;
    for (auto &e : acl["entries"].items()) {
        if (!e.flag("inherited")) { entries_.push_back(e); continue; }
        inherited += describeValue("EntryType", e.flag("allow") ? "Allow" : "Deny") + "  " + describeValue("Access", e.str("access")) + "  " + e.str("identity") + "\n";
    }
    ui::setText(inherited_, inherited.empty() ? tr("AclEditorDialog", "None.Message") : inherited);
    ui::setToggle(inherit_, acl.flag("inheritFromParent"));
    dirty = false;
    show();
}
void AclPanel::show() {
    std::vector<ui::Row> rows;
    for (size_t i = 0; i < entries_.size(); ++i) {
        bool allow = entries_[i].flag("allow");
        rows.push_back({std::to_string(i), {entries_[i].str("identity"), describeValue("Access", entries_[i].str("access")), describeValue("EntryType", allow ? "Allow" : "Deny")}, allow ? Tone::Normal : Tone::Bad});
    }
    table_->setRows(std::move(rows), tr("AclEditorDialog", "None.Message"));
}
Json AclPanel::get() const {
    Json out;
    Json::Array entries;
    for (auto &e : entries_) { Json j; entries.push_back(j.set("identity", e.str("identity")).set("access", e.str("access")).set("allow", e.flag("allow"))); }
    return out.set("inheritFromParent", ui::isSet(inherit_)).set("entries", Json(entries));
}

// ---------------------------------------------------------------- Filters
FilterPanel::FilterPanel(Widget parent, const Strings &types, bool editable)
    : box_(ui::Box::column(parent, 6)), types_(types), editable_(editable) {
    const char *s = "ImagePropertiesDialog";
    table_ = std::make_unique<ui::Table>(box_.form, std::vector<ui::Column>{{tr(s, "colFilterType.Text"), 18}, {tr(s, "colFilterOperator.Text"), 14}, {tr(s, "colFilterValue.Text"), 44}});
    table_->setVisibleRows(6);
    box_.add(table_->widget, true);
    auto selected = [this] { auto k = table_->current(); return k.empty() ? -1 : atoi(k.c_str()); };
    auto change = [this, selected] { if (int i = selected(); i >= 0) ui::start([this, i] { return edit(i); }); };
    std::vector<std::pair<std::string, ui::Action>> buttons;
    if (editable) buttons.emplace_back(tr(s, "btnAddFilter.Text"), [this] { ui::start([this] { return edit(-1); }); });
    buttons.emplace_back(editable ? tr(s, "btnEditFilter.Text") : tr(s, "View.Message"), change);
    if (editable) buttons.emplace_back(tr(s, "btnRemoveFilter.Text"), [this, selected] {
        int i = selected();
        if (i < 0) return;
        filters_.erase(filters_.begin() + i);
        dirty = true;
        table_->select({});
        show();
    });
    table_->onActivate = change;
    box_.add(ui::buttonRow(box_.form, buttons));
    box_.done();
}
void FilterPanel::set(const Json &filters) {
    filters_ = filters.items();
    dirty = false;
    show();
}
void FilterPanel::show() {
    std::vector<ui::Row> rows;
    for (size_t i = 0; i < filters_.size(); ++i)
        rows.push_back({std::to_string(i), {describeValue("FilterType", filters_[i].str("type")), describeValue("FilterOperator", filters_[i].str("policy")), join(filters_[i].strings("values"), "; ")}});
    table_->setRows(std::move(rows), tr("DriverGroupsPage", "None.Label"));
}
Task<> FilterPanel::edit(int index) {
    Json f = co_await filterDialog(index < 0 ? Json() : filters_[size_t(index)], types_, editable_);
    if (f.isNull()) co_return;
    if (index < 0) filters_.push_back(f); else filters_[size_t(index)] = f;
    dirty = true;
    show();
}
Task<Json> filterDialog(Json filter, Strings types, bool editable) {
    const char *s = "ImageFilterDialog";
    ui::Dialog d(filter.isNull() ? tr(s, "Form.Text") : editable ? tr(s, "EditFilter.Label") : tr(s, "Filter.Label"));
    ui::Fields f(d.body.form, 30);
    f.choice("type", tr(s, "lblType.Text"), describeValues("FilterType", types), filter.str("type")).choice("policy", tr(s, "lblOperator.Text"), describeValues("FilterOperator", enums::filterPolicies), filter.str("policy"));
    // Chassis types are chosen from a list; everything else is typed.
    Widget typed = nullptr;
    ui::Combo listed;
    f.custom(tr(s, "lblValue.Text"), [&](Widget row) {
        Widget both = ui::make(xmFormWidgetClass, row);
        Options o;
        for (auto &c : enums::chassisTypes) o.emplace_back(c, c);
        typed = ui::textField(both);
        listed = ui::Combo(both, o, "");
        for (Widget w : {typed, listed.widget}) XtVaSetValues(w, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
        return both;
    });
    auto fromList = [&] { return f.str("type") == "ChassisType"; };
    f.done();
    d.body.add(f.form());
    Widget hint = d.body.add(ui::label(d.body.form, " \n \n ", ui::Font::Body, Tone::Muted, 90));
    Widget caption = d.body.add(ui::label(d.body.form, " "));
    ui::Table list(d.body.form, {{tr("ImagePropertiesDialog", "colFilterValue.Text"), 60}});
    list.setVisibleRows(6);
    d.body.add(list.widget, true);
    Strings values = filter.strings("values");
    auto show = [&] {
        std::vector<ui::Row> rows;
        for (auto &v : values) rows.push_back({v, {v}});
        list.setRows(std::move(rows));
    };
    auto add = [&]() -> bool {
        std::string v = fromList() ? listed.value() : trim(ui::textOf(typed));
        if (v.empty()) return true;
        if (f.str("type") == "Uuid") {
            std::string id = normalizeGuid(v);
            if (id.empty()) { d.setStatus(trf(s, "NotUUIDEnterAsGUID.Message", v), Tone::Bad); return false; }
            v = id;
        }
        d.setStatus("");
        if (std::none_of(values.begin(), values.end(), [&](auto &x) { return sameText(x, v); })) values.push_back(v);
        ui::setText(typed, "");
        show();
        return true;
    };
    auto update = [&](bool type) {
        static const std::map<std::string, const char *> hints{{"Manufacturer", "ManufacturerComputersSMBIOSDataExample.Message"}, {"Model", "ModelComputersSMBIOSDataExample.Message"}, {"ChassisType", "ChassisTypeComputerReportsPick.Message"},
                                                               {"BiosVendor", "BIOSVendorExampleAmericanMegatrends.Message"}, {"BiosVersion", "BIOSVersionComputerReports.Message"}, {"Uuid", "ComputersSMBIOSUUIDAsGUID.Message"}};
        std::string kind = f.str("type");
        auto h = hints.find(kind);
        ui::setLabel(hint, trf(s, "CaseIgnoredComputerDoesNot.Message", h == hints.end() ? "" : tr(s, h->second)), 90);
        ui::setLabel(caption, ui::plain(tr(s, f.str("policy") == "Exclude" ? "ClientsValueMustNoneThese.Message" : "lblValues.Text")), 90);
        if (!type) return;
        ui::show(typed, !fromList());
        ui::show(listed.widget, fromList());
    };
    f.onChange("type", [&] { update(true); });
    f.onChange("policy", [&] { update(false); });
    if (editable)
        d.body.add(ui::buttonRow(d.body.form, {{tr(s, "btnAddValue.Text"), [&] { add(); }}, {tr(s, "btnRemoveValue.Text"), [&] {
            std::string v = list.current();
            std::erase(values, v);
            show();
        }}}));
    else {
        for (const char *n : {"type", "policy"}) f.setEnabled(n, false);
        ui::enable(typed, false);
        ui::enable(listed.widget, false);
    }
    update(true);
    show();
    d.buttons(tr(s, "btnOk.Text"), editable ? tr(s, "btnCancel.Text") : "");
    d.width = 660;
    Json result;
    d.accept = [&]() -> Task<bool> {
        if (!editable) co_return true;
        if (!add()) co_return false;
        if (values.empty()) throw std::runtime_error(tr(s, "AddLeastOneValue.Message"));
        if (f.str("type") == "Uuid")
            for (auto &v : values) if (normalizeGuid(v).empty()) throw std::runtime_error(trf(s, "NotUUIDRemoveChooseAnother.Message", v));
        result.set("type", f.str("type")).set("policy", f.str("policy")).set("values", values);
        co_return true;
    };
    bool ok = co_await d.run();
    co_return ok ? result : Json();
}

// ---------------------------------------------------------------- UnattendField
UnattendField::UnattendField(Widget parent, bool editable, std::function<Task<std::optional<std::string>>()> current) : box_(ui::Box::column(parent, 4)), current_(std::move(current)) {
    text_ = box_.add(ui::label(box_.form, tr("ImageAddWizard", "None.Label"), ui::Font::Body, Tone::Muted));
    std::vector<std::pair<std::string, ui::Action>> buttons;
    if (editable) buttons.emplace_back(tr("ImageAddWizard", "btnSelectFile.Text"), [this] {
        ui::start([this]() -> Task<> {
            std::string text = co_await openXmlFile(tr("ImagePropertiesDialog", "SelectUnattendFile.Label"));
            if (text.empty()) co_return;
            xml = text;
            dirty = true;
            show(true, tr("Motif", "NewFile"));
        });
    });
    buttons.emplace_back(tr("Motif", "View"), [this] {
        ui::start([this]() -> Task<> {
            std::string text = xml;
            if (text.empty() && current_) { auto x = co_await current_(); if (x) text = *x; }
            if (!text.empty()) co_await ui::showText(tr("ImageAddWizard", "lblUnattend.Text"), prettyXml(text));
        });
    });
    if (editable) buttons.emplace_back(tr("ImageAddWizard", "btnRemoveFile.Text"), [this] { xml.clear(); dirty = true; show(false); });
    ui::Box row = ui::Box::row(box_.form);
    if (editable) pocket_ = ui::dropPocket(row.form, [this](std::string path) {
        ui::start([this, path]() -> Task<> {
            xml = readXmlFile(path);
            dirty = true;
            show(true, tr("Motif", "NewFile"));
            co_return;
        });
    });
    if (pocket_) row.add(ui::pocketWidget(pocket_));
    std::vector<Widget> made;
    row.add(ui::besidePocket(row.form, [&](Widget p) { return ui::buttonRow(p, buttons, &made); }), true);
    row.done();
    box_.add(row.form);
    view_ = made[editable ? 1 : 0];
    if (editable) remove_ = made[2];
    box_.done();
    show(false);
}
void UnattendField::show(bool present, const std::string &name) {
    has = present;
    ui::setLabel(text_, present ? (name.empty() ? tr("ImageAddWizard", "Yes.Label") : name) : tr("ImageAddWizard", "None.Label"), 80);
    ui::enable(view_, present);
    ui::enable(remove_, present);
    ui::showInPocket(pocket_, present ? "unattend.xml" : "");
}

// ---------------------------------------------------------------- Property dialogs
Widget fill(Widget w) {
    XtVaSetValues(w, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNtopOffset, 8, XmNbottomOffset, 8, XmNleftOffset, 8, XmNrightOffset, 8, nullptr);
    return w;
}
void attachPage(Widget w) {
    XtVaSetValues(w, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNtopOffset, 8, XmNleftOffset, 8, XmNrightOffset, 8, nullptr);
}
void jsonPage(ui::Tabs &tabs, const Json &value) {
    Widget page = tabs.page(tr("JobPropertiesDialog", "tpAllSettings.Text"));
    fill(XtParent(ui::textArea(page, value.dump(2), 12, false)));
}
void applyButtons(ui::Dialog &d, bool admin, std::shared_ptr<bool> saved, std::function<Task<>()> save) {
    const char *s = "ImagePropertiesDialog";
    if (!admin) { d.buttons("", tr("JobPropertiesDialog", "btnClose.Text")); return; }
    d.applyButton(tr(s, "btnApply.Text"), [&d, saved, save] {
        ui::start([&d, saved, save]() -> Task<> {
            d.setBusy(true);
            std::string problem;
            try {
                co_await save();
                *saved = true;
                ui::setLabel(d.cancel, tr("JobPropertiesDialog", "btnClose.Text")); // nothing is taken back any more
            }
            catch (const std::exception &e) { problem = describeError(e); }
            d.setBusy(false);
            if (!problem.empty()) co_await ui::showError(problem);
        });
    });
    d.buttons(tr(s, "btnOk.Text"), tr(s, "btnCancel.Text"));
    d.accept = [saved, save]() -> Task<bool> { co_await save(); *saved = true; co_return true; };
}
