// SPDX-License-Identifier: GPL-3.0-or-later
#include "dialogs.hpp"
#include "page.hpp"
#include "prefs.hpp"
#include <glib/gstdio.h>

namespace sds {

Task<> each(std::vector<Json> &items, std::string name_field, std::function<Task<>(const Json &)> work, bool *changed) {
    size_t count = items.size();
    std::vector<std::string> failures;
    std::vector<Json> left;
    for (auto &i : items) {
        try {
            co_await work(i);
            if (changed) *changed = true;
        } catch (const std::exception &e) {
            failures.push_back((count == 1 ? "" : i[name_field].str() + ": ") + describe_error(e));
            left.push_back(i);
        }
    }
    items = left; // another try only takes these
    if (!failures.empty()) throw std::runtime_error(join(failures, "\n"));
}

// ---- Jobs ----

namespace {
class JobDialog : public Dialog {
    ClientPtr api_;
    GtkWidget *status_ = label(""), *bar_ = gtk_progress_bar_new();
    bool open_ = true;

    void show() {
        std::string s = job["description"].str() + "\n" + value_text("JobStatus", job["status"].str()) + " (" + describe_progress(job) + ")";
        if (auto stage = job["stage"].str(); !stage.empty()) s += "\n" + stage;
        gtk_label_set_text(GTK_LABEL(status_), s.c_str());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), double(job["progress"].i64()) / 100);
        if (auto e = job["error"].str(); !e.empty()) show_error(e);
    }

public:
    Json job;
    bool finished = false;
    JobDialog(ClientPtr api, Json j, const std::string &title) : Dialog(title, "", 460), api_(std::move(api)), job(std::move(j)) {
        gtk_button_set_label(GTK_BUTTON(cancel_button), T("JobProgressDialog", "btnClose.Text").c_str());
        GtkWidget *b = vbox(12, {status_, bar_});
        margins(b, 18);
        content(b);
        show();
    }
    void opened() override {
        launch([this]() -> Task<> {
            while (open_ && !job_finished(job)) {
                co_await sleep_ms(1000);
                if (!open_) co_return;
                try {
                    Json latest = co_await api_->get("api/jobs/" + seg(job["id"].str()));
                    if (!latest.null()) job = latest;
                    show_error("");
                    show();
                } catch (const std::exception &e) { show_error(describe_error(e)); }
            }
            if (!open_) co_return;
            finished = true;
            show();
            if (job["status"].str() == "Succeeded") close(true);
            else gtk_button_set_label(GTK_BUTTON(cancel_button), T("JobProgressDialog", "Close.Label").c_str());
        });
    }
    void dismissed() override { open_ = false; }
};
} // namespace

Task<Json> track_job(GtkWidget *parent, ClientPtr api, Json job, std::string title) {
    if (job["id"].str().empty()) co_return Json();
    auto d = make<JobDialog>(std::move(api), std::move(job), title);
    (void)co_await d->run(parent);
    co_return d->finished ? d->job : Json();
}

namespace {
// "driverGroups" as "Driver groups".
std::string words(const std::string &name) {
    if (name.empty()) return T("JobPropertiesDialog", "Job.Label");
    std::vector<std::string> parts(1);
    for (size_t i = 0; i < name.size(); i++) {
        if (i && g_ascii_isupper(name[i]) && !g_ascii_isupper(name[i - 1])) parts.emplace_back();
        parts.back() += name[i];
    }
    std::string r;
    for (auto &p : parts) {
        std::string l = lower(p);
        if (l == "utc") continue;
        if (l == "wds" || l == "id" || l == "guid" || l == "inf") for (auto &c : l) c = g_ascii_toupper(c);
        else if (r.empty()) l[0] = g_ascii_toupper(l[0]);
        r += (r.empty() ? "" : " ") + l;
    }
    return r;
}

std::string first_text(const Json &j, std::initializer_list<const char *> names) {
    for (auto *n : names)
        if (j[n].is_string() && !j[n].str().empty()) return j[n].str();
    return "";
}

void describe_json(std::string &out, const std::string &name, const Json &j, int level) {
    std::string indent(size_t(level) * 4, ' ');
    if (j.null()) return;
    if (j.is_array()) {
        out += indent + (name.empty() ? T("JobPropertiesDialog", "Items.Label") : words(name)) + ": " + std::to_string(j.arr().size()) + "\n";
        for (auto &i : j.arr()) {
            std::string title = first_text(i, {"displayName", "name", "inf", "file", "fileName", "path"});
            if (title.empty()) { describe_json(out, "", i, level + 1); continue; }
            std::string detail = first_text(i, {"reason", "error", "folderName", "fileName"});
            out += indent + "    " + title + (detail.empty() || detail == title ? "" : " (" + detail + ")") + "\n";
        }
    } else if (j.is_object()) {
        if (!name.empty()) out += indent + words(name) + ":\n";
        for (auto &[k, v] : j.obj()) describe_json(out, k, v, name.empty() ? level : level + 1);
    } else {
        std::string text = j.str();
        if (j.is_bool()) text = T("JobPropertiesDialog", j.b() ? "Yes.Label" : "No.Label");
        else if (j.is_number() && contains(name, "bytes")) text = format_bytes(j.i64());
        else if (name.ends_with("Utc")) text = format_date(text);
        out += indent + (name.empty() ? "" : words(name) + ": ") + text + "\n";
    }
}

class JobsDialog : public TabDialog {
    ClientPtr api_;
    std::vector<Json> jobs_;
    size_t at_ = 0;
    bool open_ = true;
    GtkWidget *type_, *description_, *status_, *stage_, *by_, *created_, *started_, *completed_, *duration_, *id_, *error_row_;
    GtkWidget *result_ = label(""), *json_ = gtk_text_view_new(), *previous_ = nullptr, *next_ = nullptr;

    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("JobPropertiesDialog", k, a); }

    static std::string duration(const Json &j) {
        double start = unix_time(j["startedUtc"].str()), end = unix_time(j["completedUtc"].str());
        if (start == 0) return S("NotStarted.Label");
        if (end == 0) end = double(g_get_real_time()) / 1e6;
        int64_t s = int64_t(end - start);
        if (s < 1) return S("LessThanSecond.Label");
        if (s < 60) return std::to_string(s) + " s";
        if (s < 3600) return S("MinS.Label", {s / 60, s % 60});
        return S("HMin.Label", {s / 3600, s / 60 % 60});
    }

    void show() {
        const Json &j = jobs_[at_];
        std::string type = j["type"].str(), kind = loc::has("Values", "JobType." + type) ? value_text("JobType", type) : words(type);
        set_title(jobs_.size() > 1 ? S("Properties.Label", {kind, at_ + 1, jobs_.size()}) : S("Properties2.Label", {kind}));
        if (previous_) gtk_widget_set_sensitive(previous_, at_ > 0);
        if (next_) gtk_widget_set_sensitive(next_, at_ + 1 < jobs_.size());
        set_info(type_, kind);
        set_info(description_, j["description"].str());
        std::string status = value_text("JobStatus", j["status"].str());
        set_info(status_, job_finished(j) ? status : status + ", " + describe_progress(j));
        set_info(stage_, j["stage"].str());
        gtk_widget_set_visible(stage_, !j["stage"].str().empty());
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(stage_), L("JobPropertiesDialog", j["status"].str() == "Failed" ? "Stopped.Label" : "lblStage.Text").c_str());
        set_info(by_, j["requestedBy"].str());
        set_info(created_, format_date(j["createdUtc"].str()));
        set_info(started_, j["startedUtc"].null() ? S("NotYet.Label") : format_date(j["startedUtc"].str()));
        set_info(completed_, j["completedUtc"].null() ? S("NotYet.Label") : format_date(j["completedUtc"].str()));
        set_info(duration_, duration(j));
        set_info(id_, j["id"].str());
        set_info(error_row_, j["error"].str());
        gtk_widget_set_visible(error_row_, !j["error"].str().empty());
        Json result = job_result(j), all = j;
        std::string text;
        if (result.null()) {
            text = j["resultJson"].str();
            if (text.empty() || text == "null") text = S(j["status"].str() == "Failed" ? "JobFailedHasNoResult.Message" : job_finished(j) ? "JobReportedNoResult.Message" : "ResultAppearsWhenJobEnds.Message");
        } else {
            describe_json(text, "", result, 0);
            all.erase("resultJson");
            all.set("result", result);
        }
        gtk_label_set_text(GTK_LABEL(result_), trim(text).c_str());
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(json_));
        gtk_text_buffer_set_text(b, all.dump(true).c_str(), -1);
    }

public:
    JobsDialog(ClientPtr api, std::vector<Json> jobs) : TabDialog("", ""), api_(std::move(api)), jobs_(std::move(jobs)) {
        auto row = [](const char *key) { return info_row(L("JobPropertiesDialog", key), ""); };
        type_ = row("lblType.Text"); description_ = row("lblDescription.Text"); status_ = row("lblStatus.Text"); stage_ = row("lblStage.Text");
        by_ = row("lblRequestedBy.Text"); created_ = row("lblCreated.Text"); started_ = row("lblStarted.Text"); completed_ = row("lblCompleted.Text");
        duration_ = row("lblDuration.Text"); id_ = row("lblJobId.Text"); error_row_ = row("lblError.Text");
        tab(S("tpGeneral.Text"), "document-properties-symbolic",
            pref_page({group("", "", {type_, description_, status_, stage_, error_row_}), group("", "", {created_, started_, completed_, duration_}), group("", "", {by_, id_})}));
        selectable(result_);
        gtk_label_set_yalign(GTK_LABEL(result_), 0);
        margins(result_, 18);
        tab(S("tpResult.Text"), "emblem-documents-symbolic", scrolled(result_));
        gtk_text_view_set_editable(GTK_TEXT_VIEW(json_), FALSE);
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(json_), TRUE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(json_), GTK_WRAP_WORD_CHAR);
        GtkWidget *copy = button(S("btnCopyJson.Text"), "edit-copy-symbolic", [this] {
            GtkTextIter a, z;
            GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(json_));
            gtk_text_buffer_get_bounds(b, &a, &z);
            char *t = gtk_text_buffer_get_text(b, &a, &z, FALSE);
            copy_text(root, t);
            g_free(t);
        });
        gtk_widget_set_halign(copy, GTK_ALIGN_END);
        GtkWidget *s = scrolled(json_), *b = vbox(12, {s, copy});
        gtk_widget_add_css_class(s, "card");
        margins(b, 18);
        tab(S("tpAllSettings.Text"), "text-x-generic-symbolic", b);
        if (jobs_.size() > 1) {
            previous_ = icon_button("go-previous-symbolic", L("JobPropertiesDialog", "btnPrevious.Text"), [this] { at_--; show(); });
            next_ = icon_button("go-next-symbolic", L("JobPropertiesDialog", "btnNext.Text"), [this] { at_++; show(); });
            adw_header_bar_pack_start(ADW_HEADER_BAR(header), previous_);
            adw_header_bar_pack_start(ADW_HEADER_BAR(header), next_);
        }
        show();
    }
    void opened() override {
        launch([this]() -> Task<> {
            while (true) {
                co_await sleep_ms(2000);
                if (!open_) co_return;
                size_t n = at_;
                if (job_finished(jobs_[n])) continue;
                try {
                    Json latest = co_await api_->get("api/jobs/" + seg(jobs_[n]["id"].str()));
                    if (!latest.null()) jobs_[n] = latest;
                    if (n == at_ && open_) show();
                } catch (const std::exception &) {} // the next round tries again
            }
        });
    }
    void dismissed() override { open_ = false; }
};
} // namespace

void show_jobs(GtkWidget *parent, ClientPtr api, std::vector<Json> jobs) {
    spawn([parent = Ref<GtkWidget>::keep(parent), d = make<JobsDialog>(std::move(api), std::move(jobs))]() -> Task<> { (void)co_await d->run(parent.get()); });
}

// ---- Permissions of an image group ----

namespace {
class AclDialog : public Dialog {
    std::function<Task<>(Json)> save_;
    Switch inherit_;
    GtkWidget *entries_;
    struct Row { GtkWidget *row; Entry who; Combo access, type; };
    std::vector<std::shared_ptr<Row>> rows_;

    void add_row(const std::string &who, const std::string &access, bool allow) {
        auto r = std::make_shared<Row>();
        r->who = entry(T("AclEditorDialog", "colIdentity.HeaderText"), who);
        r->access = dropdown(value_choices("Access", {"Read", "Modify", "FullControl"}), access);
        r->type = dropdown(value_choices("EntryType", {"Allow", "Deny"}), allow ? "Allow" : "Deny");
        r->row = r->who.row;
        for (auto *w : {r->type.row, r->access.row}) adw_entry_row_add_suffix(ADW_ENTRY_ROW(r->row), w);
        GtkWidget *x = icon_button("user-trash-symbolic", T("AclEditorDialog", "btnRemoveEntry.Text"), [this, p = r.get()] {
            adw_preferences_group_remove(ADW_PREFERENCES_GROUP(entries_), p->row);
            std::erase_if(rows_, [p](auto &i) { return i.get() == p; });
        });
        gtk_widget_add_css_class(x, "flat");
        gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
        adw_entry_row_add_suffix(ADW_ENTRY_ROW(r->row), x);
        add(entries_, r->row);
        rows_.push_back(r);
    }

public:
    AclDialog(const std::string &title, const Json &acl, std::function<Task<>(Json)> save)
        : Dialog(title, T("ImageGroupEditDialog", "Save.Label"), 640, 560), save_(std::move(save)) {
        inherit_ = switch_row(T("AclEditorDialog", "chkInheritFromParent.Text"), "", acl["inheritFromParent"].b());
        GtkWidget *inherited = group(L("AclEditorDialog", "lblInherited.Text"));
        entries_ = group(L("AclEditorDialog", "lblEntries.Text"));
        GtkWidget *more = icon_button("list-add-symbolic", T("AclEditorDialog", "btnAddEntry.Text"), [this] {
            add_row("", "Read", true);
            gtk_widget_grab_focus(rows_.back()->row);
        });
        gtk_widget_add_css_class(more, "flat");
        adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(entries_), more);
        int n = 0;
        for (auto &e : acl["entries"].arr()) {
            if (!e["inherited"].b()) { add_row(e["identity"].str(), e["access"].str(), e["allow"].b()); continue; }
            add(inherited, info_row(e["identity"].str(), value_text("EntryType", e["allow"].b() ? "Allow" : "Deny") + " - " + value_text("Access", e["access"].str())));
            n++;
        }
        if (n == 0) adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(inherited), escape(T("AclEditorDialog", "None.Message")).c_str());
        content(pref_page({group("", "", {inherit_.row}), entries_, inherited}));
    }
    Task<> accept() override {
        Json list(Json::Array{});
        for (auto &r : rows_)
            if (!r->who.trimmed().empty()) list.push(Json::object({{"identity", r->who.trimmed()}, {"access", r->access.value()}, {"allow", r->type.value() != "Deny"}}));
        co_await save_(Json::object({{"inheritFromParent", inherit_.active()}, {"entries", list}}));
        close(true);
    }
};
} // namespace

Task<bool> edit_acl(GtkWidget *parent, std::string title, Json acl, std::function<Task<>(Json)> save) {
    auto d = make<AclDialog>(title, acl, std::move(save));
    co_return co_await d->run(parent);
}

// ---- Files for the server ----

Source::Source(ClientPtr api, const std::string &section, Mode mode) : api_(std::move(api)) {
    if (mode != Server) {
        auto f = filters(T(section, "srcSource.FileFilter"));
        for (auto &i : f) for (auto &s : i.suffixes) suffixes_.push_back(s);
        file_row_ = adw_action_row_new();
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(file_row_), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(file_row_), T(section, "srcSource.LocalCaption").c_str());
        adw_action_row_set_subtitle_lines(ADW_ACTION_ROW(file_row_), 2);
        gtk_widget_add_css_class(file_row_, "property");
        GtkWidget *b = text_button(T("SourcePicker", "btnBrowse.Text"), [this, f, section] {
            spawn([this, f, section, keep = Ref<GtkWidget>::keep(file_row_)]() -> Task<> {
                std::string path;
                try { path = co_await open_file(keep.get(), T(section, "srcSource.LocalCaption"), f); }
                catch (const std::exception &e) { g_warning("%s", e.what()); }
                // The row owns nothing of this object: it is gone once its dialog closed.
                if (!path.empty() && gtk_widget_get_root(keep.get())) set_file(path);
            });
        });
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        adw_action_row_add_suffix(ADW_ACTION_ROW(file_row_), b);
        adw_action_row_set_activatable_widget(ADW_ACTION_ROW(file_row_), b);
        rows.push_back(file_row_);
        show_file();
    }
    if (mode != Local) {
        path_ = entry(T(section, "srcSource.ServerCaption"));
        on(path_.row, "changed", [this] { if (changed) changed(); });
        rows.push_back(path_.row);
    }
}
void Source::show_file() {
    adw_action_row_set_subtitle(ADW_ACTION_ROW(file_row_), escape(file_->empty() ? T("SourcePicker", "BrowseDropFileHere.Message") : *file_).c_str());
}
void Source::set_file(const std::string &path) {
    *file_ = path;
    if (file_row_) show_file();
    if (path_.row && !path.empty()) path_.set("");
    if (changed) changed();
}
void Source::show(bool local, bool server) {
    if (file_row_) gtk_widget_set_sensitive(file_row_, local);
    if (path_.row) gtk_widget_set_sensitive(path_.row, server);
}
void Source::accept_drops(GtkWidget *w) { accept_files(w, suffixes_, [this](std::string f) { set_file(f); }); }

Task<Source::Choice> Source::resolve(GtkWidget *parent) {
    if (std::string p = server_path(); !p.empty()) co_return Choice{p, ""};
    std::string f = *file_;
    if (f.empty()) throw std::runtime_error(T("SourcePicker", path_.row ? "EnterPathServerChooseFile.Message" : "ChooseFileComputer.Message"));
    if (!last_.empty() && last_file_ == f) co_return Choice{"", last_};
    if (!g_file_test(f.c_str(), G_FILE_TEST_IS_REGULAR)) throw std::runtime_error(T("SourcePicker", "LocalFileDoesNotExist.Message", {f}));
    discard();
    Json sent;
    auto client = api_;
    std::string size = co_await in_thread([f] {
        GStatBuf st;
        return g_stat(f.c_str(), &st) == 0 ? format_bytes(st.st_size) : std::string();
    });
    co_await transfer(parent, T("SourcePicker", "Uploading.Label"), T("SourcePicker", "SendingServer.Message", {basename_of(f), size}),
                      [&, client, f](Progress p, Cancel c) -> Task<> { sent = co_await client->upload(f, p, c); });
    last_ = sent["uploadId"].str();
    last_file_ = f;
    co_return Choice{"", last_};
}
void Source::discard() {
    if (last_.empty()) return;
    spawn([api = api_, id = std::exchange(last_, "")]() -> Task<> {
        try { co_await api->delete_upload(id); }
        catch (const std::exception &e) { g_debug("upload not deleted: %s", e.what()); } // the server cleans up by itself
    });
}

UnattendRow::UnattendRow(const std::string &title, const std::string &empty, const std::string &choose_title, const std::string &section, bool editable)
    : empty_(empty), section_(section) {
    row = info_row(title, empty);
    GtkWidget *choose = text_button(L(section, "btnSelectFile.Text"), [this, choose_title, section] {
        spawn([this, choose_title, section, keep = Ref<GtkWidget>::keep(row)]() -> Task<> {
            std::string path;
            try { path = co_await open_file(keep.get(), choose_title, filters(T(section, "UnattendFilesXmlXmlAll.Message"))); }
            catch (const std::exception &e) { g_warning("%s", e.what()); }
            if (!path.empty() && gtk_widget_get_root(keep.get())) load(path);
        });
    });
    remove_ = icon_button("user-trash-symbolic", T("ComputerAddWizard", "btnRemoveFile.Text"), [this] { clear(); });
    gtk_widget_add_css_class(remove_, "flat");
    for (auto *w : {choose, remove_}) {
        gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
        gtk_widget_set_visible(w, editable);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), w);
    }
    gtk_widget_set_visible(remove_, FALSE);
}
void UnattendRow::show(const std::string &text) { set_info(row, shown = text); }
void UnattendRow::clear() {
    xml.clear();
    show(empty_);
    gtk_widget_set_visible(remove_, FALSE);
    if (changed) changed();
}
void UnattendRow::load(const std::string &path) {
    std::string text, bad;
    try {
        text = trim(read_file(path));
        if (text.starts_with("\xEF\xBB\xBF")) text = text.substr(3);
        bad = xml_problem(text);
        if (!bad.empty()) bad = T("ImageAddWizard", "UnattendNotValidXML.Message", {bad});
    } catch (const std::exception &e) { bad = e.what(); }
    if (problem) problem(bad);
    if (!bad.empty()) return;
    xml = text;
    show(path);
    gtk_widget_set_visible(remove_, TRUE);
    if (changed) changed();
}

// ---- Account picture ----

namespace {
struct SurfaceFree { void operator()(cairo_surface_t *s) const { cairo_surface_destroy(s); } };
using Surface = std::unique_ptr<cairo_surface_t, SurfaceFree>;

// GTK 4.20 deprecates its own function for this.
Surface to_surface(const GdkPixbuf *p) {
    int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), n = gdk_pixbuf_get_n_channels(p);
    Surface s(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h));
    if (cairo_surface_status(s.get()) != CAIRO_STATUS_SUCCESS) return s;
    cairo_surface_flush(s.get());
    for (int y = 0; y < h; y++) {
        const guint8 *from = gdk_pixbuf_read_pixels(p) + size_t(y) * size_t(gdk_pixbuf_get_rowstride(p));
        auto *to = reinterpret_cast<guint32 *>(cairo_image_surface_get_data(s.get()) + size_t(y) * size_t(cairo_image_surface_get_stride(s.get())));
        for (int x = 0; x < w; x++, from += n) {
            guint32 a = n == 4 ? from[3] : 255;
            auto by_alpha = [a](guint32 c) { return (c * a + 127) / 255; };
            to[x] = a << 24 | by_alpha(from[0]) << 16 | by_alpha(from[1]) << 8 | by_alpha(from[2]);
        }
    }
    cairo_surface_mark_dirty(s.get());
    return s;
}

class CropDialog : public Dialog {
    Ref<GdkPixbuf> picture_;
    Surface pixels_;
    GtkWidget *area_ = gtk_drawing_area_new(), *zoom_;
    double x_ = 0.5, y_ = 0.5, from_x_ = 0, from_y_ = 0; // middle of the square, as part of the picture
    std::string account_;

    double side() const {
        double least = std::min(gdk_pixbuf_get_width(picture_.get()), gdk_pixbuf_get_height(picture_.get()));
        return least / gtk_range_get_value(GTK_RANGE(zoom_));
    }
    void keep_inside() {
        double w = gdk_pixbuf_get_width(picture_.get()), h = gdk_pixbuf_get_height(picture_.get()), s = side() / 2;
        x_ = std::clamp(x_ * w, s, w - s) / w;
        y_ = std::clamp(y_ * h, s, h - s) / h;
        gtk_widget_queue_draw(area_);
    }
    void paint(cairo_t *cr, double size) const {
        double w = gdk_pixbuf_get_width(picture_.get()), h = gdk_pixbuf_get_height(picture_.get()), s = side(), k = size / s;
        cairo_scale(cr, k, k);
        cairo_set_source_surface(cr, pixels_.get(), -(x_ * w - s / 2), -(y_ * h - s / 2));
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
    }

public:
    CropDialog(GdkPixbuf *p, const std::string &account)
        : Dialog(T("AccountPictureDialog", "Form.Text"), T("AccountPictureDialog", "btnOk.Text"), 380), picture_(Ref<GdkPixbuf>::keep(p)), pixels_(to_surface(p)), account_(account) {
        zoom_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, 5, 0.05);
        on(zoom_, "value-changed", [this] { keep_inside(); });
        set_tooltip(zoom_, T("AccountPictureDialog", "lblZoom.Text"));
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area_), 280);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area_), 280);
        gtk_widget_set_halign(area_, GTK_ALIGN_CENTER);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area_), [](GtkDrawingArea *, cairo_t *cr, int w, int h, gpointer d) {
            double size = std::min(w, h);
            cairo_arc(cr, size / 2, size / 2, size / 2, 0, 2 * G_PI);
            cairo_clip(cr);
            static_cast<CropDialog *>(d)->paint(cr, size);
        }, this, nullptr);
        GtkGesture *drag = gtk_gesture_drag_new();
        on(drag, "drag-begin", [this] { from_x_ = x_; from_y_ = y_; });
        on(drag, "drag-update", [this](const GValue *v, GValue *) {
            double k = side() / 280;
            x_ = from_x_ - g_value_get_double(v) * k / gdk_pixbuf_get_width(picture_.get());
            y_ = from_y_ - g_value_get_double(v + 1) * k / gdk_pixbuf_get_height(picture_.get());
            keep_inside();
        });
        gtk_widget_add_controller(area_, GTK_EVENT_CONTROLLER(drag));
        GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
        on(wheel, "scroll", [this](const GValue *v, GValue *r) {
            gtk_range_set_value(GTK_RANGE(zoom_), gtk_range_get_value(GTK_RANGE(zoom_)) - g_value_get_double(v + 1) * 0.15);
            if (r) g_value_set_boolean(r, TRUE);
        });
        gtk_widget_add_controller(area_, wheel);
        GtkWidget *b = vbox(18, {label(T("AccountPictureDialog", "lblLead.Text"), "dim-label"), area_, zoom_});
        margins(b, 18);
        content(b);
    }
    Task<> accept() override {
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 256, 256);
        cairo_t *cr = cairo_create(s);
        paint(cr, 256);
        cairo_destroy(cr);
        cairo_status_t st = cairo_surface_write_to_png(s, picture_path(account_).c_str());
        cairo_surface_destroy(s);
        if (st != CAIRO_STATUS_SUCCESS) throw std::runtime_error(cairo_status_to_string(st));
        close(true);
        co_return;
    }
};
} // namespace

Task<std::string> crop_picture(GtkWidget *parent, std::string file, std::string account) {
    std::string problem;
    // Decoded on a thread, and never larger than the crop needs.
    GdkPixbuf *raw = co_await in_thread([&]() -> GdkPixbuf * {
        GError *e = nullptr;
        GdkPixbuf *p = gdk_pixbuf_new_from_file_at_size(file.c_str(), 2048, 2048, &e);
        if (!p) { problem = take_error(e); return nullptr; }
        GdkPixbuf *up = gdk_pixbuf_apply_embedded_orientation(p);
        g_object_unref(p);
        return up;
    });
    if (!raw) co_return problem;
    auto p = Ref<GdkPixbuf>::take(raw);
    auto d = make<CropDialog>(p.get(), account);
    (void)co_await d->run(parent);
    co_return "";
}

void show_about(GtkWidget *parent) {
    AdwDialog *d = adw_about_dialog_new();
    AdwAboutDialog *a = ADW_ABOUT_DIALOG(d);
    adw_about_dialog_set_application_name(a, "SDS Manager");
    adw_about_dialog_set_application_icon(a, "net.codingwonders.SdsManager");
    adw_about_dialog_set_version(a, SDS_VERSION);
    adw_about_dialog_set_developer_name(a, "CodingWonders");
    adw_about_dialog_set_license_type(a, GTK_LICENSE_GPL_3_0);
    adw_about_dialog_set_comments(a, T("Gtk", "About").c_str());
    adw_about_dialog_set_website(a, "https://codingwonders.github.io");
    adw_about_dialog_add_link(a, T("AboutDialog", "btnGitHub.AccessibleName").c_str(), "https://github.com/CodingWonders/SDSMAN");
    adw_about_dialog_add_link(a, T("AboutDialog", "btnForum.AccessibleName").c_str(), "https://forums.mydigitallife.net/threads/discussion-dismtools.87263/");
    adw_about_dialog_add_link(a, T("AboutDialog", "btnDiscord.AccessibleName").c_str(), "https://discord.gg/5TxEmKXNwu");
    adw_dialog_present(d, parent);
}

} // namespace sds
