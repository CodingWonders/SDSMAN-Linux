// SPDX-License-Identifier: GPL-3.0-or-later
#include "dialogs.hpp"
#include "packs.hpp"
#include "page.hpp"
#include <algorithm>
#include <glib/gstdio.h>
#include <set>

namespace sds {
namespace {

class PackWizard : public Wizard {
    enum { Welcome, From, Model, Drivers, Review, Run, Done };
    static std::string S(const char *k, std::vector<Arg> a = {}) { return T("DriverPackWizard", k, a); }
    ClientPtr api_;
    Check file_, catalog_;
    GtkWidget *file_row_, *note_, *items_group_, *items_intro_, *review_, *stage_, *bar_, *run_note_, *done_, *details_;
    std::string path_, key_;
    Combo maker_;
    std::shared_ptr<std::vector<packs::CatalogPack>> packs_;
    std::unique_ptr<Grid> models_;
    std::optional<packs::Content> content_;
    std::filesystem::path folder_;
    std::vector<Check> picks_;
    Switch x86_, enabled_;
    std::vector<Json> groups_;
    std::vector<std::string> used_;
    std::string failure_;
    Cancel sending_;
    bool open_ = true;
    GtkWidget *search_;

    void show_file() { adw_action_row_set_subtitle(ADW_ACTION_ROW(file_row_), escape(path_.empty() ? T("SourcePicker", "BrowseDropFileHere.Message") : path_).c_str()); }
    void update() {
        gtk_widget_set_sensitive(file_row_, file_.active());
        gtk_widget_set_sensitive(maker_.row, !file_.active());
    }
    void forget() {
        content_.reset();
        key_.clear();
        if (!folder_.empty()) packs::delete_folder(folder_);
        folder_.clear();
    }
    std::vector<packs::Item> chosen() const {
        std::vector<packs::Item> r;
        for (size_t i = 0; content_ && i < picks_.size(); i++) if (picks_[i].active()) r.push_back(content_->items[i]);
        return r;
    }
    const packs::CatalogPack *selected() const {
        Json s = models_->single();
        return s.null() || !packs_ ? nullptr : &(*packs_)[size_t(s["n"].i64())];
    }
    std::string existing(const std::string &name) const {
        for (auto &g : groups_) if (same(g["name"].str(), name)) return g["name"].str();
        return "";
    }
    void use(packs::Content c, const std::string &key, bool x86) {
        content_ = std::move(c);
        key_ = key;
        x86_.set(x86);
        bool pack = file_.active();
        gtk_label_set_text(GTK_LABEL(items_intro_), (pack ? S("SelectComputers.Message", {content_->name}) : S("SelectCategories.Message", {content_->items[0].target->group})).c_str());
        for (auto &p : picks_) adw_preferences_group_remove(ADW_PREFERENCES_GROUP(items_group_), p.row);
        picks_.clear();
        adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(items_group_), escape(S(pack ? "Computers.Label" : "Category.Label")).c_str());
        for (auto &i : content_->items) {
            picks_.push_back(check_row(i.name, escape(S("DriverCount.Label", {i.infs.size()})), true));
            add(items_group_, picks_.back().row);
        }
    }
    Task<> open_pack() {
        if (path_.empty()) throw std::runtime_error(S("ChoosePackFile.Message"));
        GStatBuf st;
        if (g_stat(path_.c_str(), &st) != 0) throw std::runtime_error(S("FileDoesNotExist.Message", {path_}));
        std::string key = path_ + "|" + std::to_string(st.st_mtime) + "|" + std::to_string(st.st_size), name = basename_of(path_);
        if (key == key_) co_return;
        forget();
        folder_ = packs::make_folder();
        auto folder = folder_;
        std::string path = path_;
        std::optional<packs::Content> c;
        co_await transfer(root, S("Unpacking.Label"), S("UnpackingFile.Message", {name}), [&, path, folder, name](Progress p, Cancel x) -> Task<> {
            co_await packs::unpack(path, folder / "p", false, p, x);
            c = co_await in_thread([folder, name] { return packs::read_pack(folder / "p", name); });
        });
        use(std::move(*c), key, false);
    }
    Task<> load_catalog() {
        auto m = packs::Maker(maker_.value()[0] - '0');
        std::shared_ptr<std::vector<packs::CatalogPack>> got;
        if (loaded_.contains(m)) got = co_await packs::catalog(m, {}, {});
        else co_await transfer(root, S("Downloading.Label"), S("DownloadingCatalog.Message", {packs::maker_name(m)}), [&, m](Progress p, Cancel x) -> Task<> { got = co_await packs::catalog(m, p, x); });
        loaded_.insert(m);
        gtk_label_set_text(GTK_LABEL(note_), m == packs::Maker::Lenovo ? T("Gtk", "LenovoNote").c_str() : "");
        gtk_widget_set_visible(note_, m == packs::Maker::Lenovo);
        if (got == packs_) co_return;
        packs_ = got;
        Json::Array rows;
        for (size_t i = 0; i < got->size(); i++) {
            auto &p = (*got)[i];
            rows.push_back(Json::object({{"n", int64_t(i)}, {"model", p.model}, {"system", p.system}, {"ids", p.ids}, {"size", p.size}}));
        }
        gtk_editable_set_text(GTK_EDITABLE(search_), "");
        models_->set_filter({});
        models_->set_items(rows);
    }
    std::set<packs::Maker> loaded_;
    Task<> download() {
        const auto *s = selected();
        if (!s) throw std::runtime_error(S("SelectModel.Message"));
        packs::CatalogPack pack = *s;
        std::string key = pack.url + "|" + pack.model;
        if (key == key_) co_return;
        forget();
        folder_ = packs::make_folder();
        auto folder = folder_;
        std::string name = basename_of(split(pack.url, "?")[0]);
        auto archive = folder / (name.empty() ? "pack" : name);
        std::string size = pack.size > 0 ? " (" + format_bytes(pack.size) + ")" : "";
        std::string group = packs::Target(packs::maker_name(pack.maker), pack.model).group;
        co_await transfer(root, S("Downloading.Label"), S("DownloadingPack.Message", {group, size}), [=](Progress p, Cancel x) { return packs::fetch(pack.url, archive, pack.sha256, pack.md5, p, x); });
        std::optional<packs::Content> c;
        co_await transfer(root, S("Unpacking.Label"), S("UnpackingFile.Message", {name}), [&, folder, archive, pack](Progress p, Cancel x) -> Task<> {
            co_await packs::unpack(archive, folder / "p", pack.maker == packs::Maker::Lenovo, p, x);
            std::error_code ec;
            std::filesystem::remove(archive, ec);
            c = co_await in_thread([folder, pack] { return packs::read_folder(folder / "p", pack); });
        });
        use(std::move(*c), key, pack.only_x86);
    }
    std::string describe() const {
        auto items = chosen();
        std::vector<packs::TargetPtr> targets;
        bool loose = false;
        for (auto &i : items) {
            if (!i.target) loose = true;
            else if (std::ranges::find(targets, i.target) == targets.end()) targets.push_back(i.target);
        }
        size_t drivers = 0;
        for (auto &b : packs::batches(items)) drivers += b.infs.size();
        const auto *p = selected();
        std::string s = (file_.active() || !p ? S("PackFile.Label", {path_}) : S("PackOf.Label", {items[0].target->group, p->system})) + "\n" + S("DriverCount.Label", {drivers}) + "\n" +
                        S("Architectures.Label", {x86_.active() ? "x64, ARM64, x86" : "x64, ARM64"}) + "\n" + S("Enabled.Label", {S(enabled_.active() ? "Yes.Label" : "No.Label")}) + "\n\n";
        if (!targets.empty()) {
            s += S("DriverGroups.Label") + "\n";
            bool creates = false, no_model = false;
            for (auto &t : targets) {
                bool fresh = existing(t->group).empty(); // the filters of a group that is there are not changed
                creates = creates || fresh;
                no_model = no_model || (fresh && t->models.empty());
                s += "    " + t->group + (fresh ? S("New.Label") : "") + "\n";
            }
            s += "\n";
            if (creates) s += S("GroupsOnlyApply.Message") + "\n";
            if (no_model) s += S("GroupsWithoutModel.Message") + "\n";
        }
        if (loose) s += S("DriversWithoutGroup.Message");
        return trim(s);
    }
    void show_stage(const char *key, size_t i, size_t n, int percent) {
        gtk_label_set_text(GTK_LABEL(stage_), (S(key, {percent}) + (n > 1 ? "\n" + S("PartOf.Label", {i + 1, n}) : "")).c_str());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), percent / 100.0);
    }
    Task<> send(const packs::Batch &b, size_t i, size_t n) {
        auto temp = packs::make_folder();
        struct Clean { std::filesystem::path f; ~Clean() { packs::delete_folder(f); } } clean{temp};
        auto zip = temp / "drivers.zip";
        show_stage("Packing.Label", i, n, 0);
        co_await packs::pack(content_->root, b.infs, zip, [=, this](int p) { show_stage("Packing.Label", i, n, p); }, sending_);
        show_stage("Sending.Label", i, n, 0);
        std::string upload = (co_await api_->upload(zip, [=, this](int p) { show_stage("Sending.Label", i, n, p); }, sending_))["uploadId"].str();
        std::exception_ptr problem;
        try {
            // The groups come last, so that a problem before this leaves no empty ones behind.
            std::vector<std::string> names;
            for (auto &t : b.targets) {
                std::string name = existing(t->group);
                if (name.empty()) {
                    Json g = co_await api_->post("api/driver-groups", t->request(S("GroupDescription.Message", {content_->name})));
                    groups_.push_back(g);
                    result.group_created = true;
                    name = g["name"].str(t->group);
                }
                names.push_back(name);
            }
            Json body = Json::object({{"sourcePath", Json()}, {"architectures", Json::array(x86_.active() ? std::vector<std::string>{"amd64", "arm64", "x86"} : std::vector<std::string>{"amd64", "arm64"})},
                                      {"driverGroups", Json::array(names)}, {"enabled", enabled_.active()}});
            result.jobs.push_back(co_await api_->post("api/drivers/import" + query("uploadId", upload), body));
            for (auto &g : names) if (std::ranges::find(used_, g) == used_.end()) used_.push_back(g);
        } catch (...) { problem = std::current_exception(); }
        if (!problem) co_return; // the job deletes the file when it ends
        try { co_await api_->delete_upload(upload); }
        catch (const std::exception &e) { g_debug("upload not deleted: %s", e.what()); }
        std::rethrow_exception(problem);
    }
    void start() {
        gtk_button_set_label(GTK_BUTTON(cancel_button), S("btnCancel.Text").c_str());
        gtk_label_set_text(GTK_LABEL(run_note_), S("KeepOpen.Message").c_str());
        sending_ = new_cancel();
        launch([this]() -> Task<> {
            try {
                auto all = packs::batches(chosen());
                for (size_t i = 0; i < all.size(); i++) co_await send(all[i], i, all.size());
            } catch (const Cancelled &) { failure_ = S("Cancelled.Message"); }
            catch (const std::exception &e) { failure_ = describe_error(e); }
            sending_ = {};
            gtk_widget_set_sensitive(cancel_button, TRUE);
            gtk_button_set_label(GTK_BUTTON(cancel_button), S("Close.Label").c_str());
            gtk_label_set_text(GTK_LABEL(run_note_), S("lblRunNote.Text").c_str());
            auto &jobs = result.jobs;
            while (open_ && !std::ranges::all_of(jobs, job_finished)) {
                int64_t sum = 0;
                for (auto &j : jobs) sum += job_finished(j) ? 100 : j["progress"].i64();
                const Json &now = *std::ranges::find_if_not(jobs, job_finished);
                int percent = int(sum / int64_t(jobs.size()));
                gtk_label_set_text(GTK_LABEL(stage_), S("ServerAdding.Label", {now["stage"].str().empty() ? value_text("JobStatus", now["status"].str()) : now["stage"].str(), percent}).c_str());
                gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), percent / 100.0);
                co_await sleep_ms(1000);
                std::string problem;
                for (auto &j : jobs) {
                    if (!open_) co_return;
                    if (job_finished(j)) continue;
                    try {
                        Json latest = co_await api_->get("api/jobs/" + seg(j["id"].str()));
                        if (!latest.null()) j = latest;
                    } catch (const std::exception &e) { problem = describe_error(e); }
                }
                if (open_) show_error(problem);
            }
            if (!open_) co_return;
            show_result();
            go(Done);
        });
    }
    void show_result() {
        Json::Array in, had, skipped;
        std::string text;
        bool bad = !failure_.empty();
        if (bad) text = failure_ + "\n";
        for (auto &j : result.jobs) {
            if (j["status"].str() != "Succeeded") {
                bad = true;
                text += S("ServerStoppedAddingDrivers.Message", {j["error"].str().empty() ? value_text("JobStatus", j["status"].str()) : j["error"].str()}) + "\n";
                continue;
            }
            Json r = job_result(j);
            for (auto [k, to] : {std::pair{"imported", &in}, {"duplicates", &had}, {"skipped", &skipped}}) for (auto &i : r[k].arr()) to->push_back(i);
        }
        if (in.empty() && had.empty()) {
            bad = true;
            text += S("NoDriversWereAdded.Message");
        } else {
            text += S("DriversAdded.Message", {in.size(), had.size()});
            if (!used_.empty()) text += " " + S("GroupsUsed.Message", {used_.size() > 4 ? std::to_string(used_.size()) : join(used_)});
            if (!enabled_.active() && !in.empty()) text += " " + S("NewPackagesAreDisabled.Message");
        }
        std::string l;
        auto packages = [&](const char *caption, const Json::Array &p) {
            if (p.empty()) return;
            l += S(caption) + " (" + std::to_string(p.size()) + "):\n";
            for (auto &i : p) l += "    " + i["displayName"].str() + " (" + i["className"].str() + ", " + i["architecture"].str() + ")\n";
            l += "\n";
        };
        packages("Added.Label", in);
        packages("AlreadyServer.Label", had);
        if (!skipped.empty()) {
            text += " " + S("SomeFilesWereSkipped.Message");
            l += S("Skipped.Label", {skipped.size()}) + "\n";
            for (auto &i : skipped) l += "    " + basename_of(i["inf"].str()) + ": " + i["reason"].str() + "\n";
        }
        gtk_label_set_text(GTK_LABEL(done_), text.c_str());
        if (bad) gtk_widget_add_css_class(done_, "error");
        gtk_label_set_text(GTK_LABEL(details_), l.c_str());
    }

public:
    WizardResult result;
    PackWizard(ClientPtr api, const std::string &file) : Wizard("DriverPackWizard", 680, 660), api_(std::move(api)), path_(file) {
        welcome();
        file_ = check_row(S("rbFile.Text"), "", true);
        catalog_ = check_row(S("rbCatalog.Text"), "", false, &file_);
        file_row_ = info_row(S("lblFile.Text"), "");
        GtkWidget *browse = text_button(S("btnBrowse.Text"), [this] {
            launch([this]() -> Task<> {
                std::string f = co_await open_file(root, S("lblFile.Text"), filters(S("DriverPacks.Filter")));
                if (f.empty()) co_return;
                path_ = f;
                show_file();
            });
        });
        gtk_widget_set_valign(browse, GTK_ALIGN_CENTER);
        adw_action_row_add_suffix(ADW_ACTION_ROW(file_row_), browse);
        show_file();
        maker_ = combo(S("lblMaker.Text"), {{"0", "Dell"}, {"1", "HP"}, {"2", "Lenovo"}});
        file_.changed([this] { update(); });
        update();
        GtkWidget *p = step(S("PackSource.Label"), S("ChooseWherePackIs.Message"),
                            pref_page({group("", S("lblSourceIntro.Text"), {file_.row, file_row_}), group("", "", {catalog_.row, maker_.row}), label(S("lblCatalogNote.Text"), "dim-label")}));
        accept_files(p, {"dtdrvpak"}, [this](std::string f) { path_ = f; file_.set(true); show_file(); });
        models_ = std::make_unique<Grid>("n", std::vector<Column>{{S("colModel.Text"), [](const Json &j) { return j["model"].str(); }, {}, {}, false, true},
                                                                  {S("colSystem.Text"), [](const Json &j) { return j["system"].str(); }, {}, {}, false, true},
                                                                  {S("colSize.Text"), [](const Json &j) { return j["size"].i64() > 0 ? format_bytes(j["size"].i64()) : std::string(); }, [](const Json &j) { return j["size"]; }, {}}},
                                         T("DriverPackFiles", "EmptyCatalog.Message"), true);
        models_->activated = [this] { press(); };
        search_ = gtk_search_entry_new();
        gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search_), S("SearchModel.Message").c_str());
        gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search_), 300);
        on(search_, "search-changed", [this] {
            std::vector<std::string> words;
            for (auto &w : split(gtk_editable_get_text(GTK_EDITABLE(search_)), " ")) if (!trim(w).empty()) words.push_back(lower(trim(w)));
            models_->set_filter([words](const Json &j) {
                std::string t = lower(j["model"].str() + " " + j["system"].str() + " " + j["ids"].str());
                return std::ranges::all_of(words, [&](auto &w) { return t.find(w) != std::string::npos; });
            });
        });
        note_ = label("", "dim-label");
        GtkWidget *b = vbox(12, {label(S("lblModelIntro.Text")), search_, models_->widget, note_});
        margins(b, 18);
        gtk_widget_add_css_class(models_->widget, "card");
        step(S("ComputerModel.Label"), S("ChooseModelPack.Message"), b);
        items_intro_ = label("");
        items_group_ = group();
        x86_ = switch_row(S("chkX86.Text"));
        enabled_ = switch_row(S("chkEnabled.Text"), "", true);
        step(S("Drivers.Label"), S("ChooseDriversAdd.Message"), pref_page({items_intro_, items_group_, group("", "", {x86_.row, enabled_.row})}));
        review_ = label("");
        selectable(review_);
        step(S("ReadyAddDrivers.Label"), S("ReviewYourChoices.Message"), pref_page({label(S("lblReview.Text"), "dim-label"), review_}), S("Add.Label"));
        stage_ = label("");
        bar_ = gtk_progress_bar_new();
        run_note_ = label("", "dim-label");
        step(S("AddingDrivers.Label"), S("DriversAreAdded.Message"), pref_page({stage_, bar_, run_note_}));
        done_ = label("");
        details_ = label("", "caption");
        selectable(details_);
        step(S("lblDoneTitle.Text"), "", pref_page({done_, details_, label(S("lblDoneNext.Text"), "dim-label")}), S("Finish.Label"));
    }
    bool can_go_back(size_t n) override { return n > Welcome && n < Run; }
    size_t before(size_t n) override { return n == Drivers && file_.active() ? size_t(From) : n - 1; }
    void entered(size_t n) override {
        gtk_widget_set_visible(cancel_button, n != Done);
        if (n == Run) { set_next(S("Finish.Label"), false); start(); }
    }
    Task<size_t> leave(size_t n) override {
        if (n == From && file_.active()) {
            co_await open_pack();
            co_return Drivers;
        }
        if (n == From) co_await load_catalog();
        else if (n == Model) co_await download();
        else if (n == Drivers) {
            if (chosen().empty()) throw std::runtime_error(S("SelectLeastOneItem.Message"));
            groups_ = (co_await api_->get("api/driver-groups")).arr();
            gtk_label_set_text(GTK_LABEL(review_), describe().c_str());
        }
        co_return n + 1;
    }
    bool may_close() override {
        if (!sending_) return Wizard::may_close();
        g_cancellable_cancel(sending_.get()); // the last page tells what was added until then
        gtk_widget_set_sensitive(cancel_button, FALSE);
        return false;
    }
    void dismissed() override {
        open_ = false;
        forget();
        result.done = !result.jobs.empty() || result.group_created;
    }
};
} // namespace

Task<WizardResult> driver_pack_wizard(GtkWidget *parent, ClientPtr api, std::string file) {
    auto d = make<PackWizard>(std::move(api), file);
    (void)co_await d->run(parent);
    co_return d->result;
}

} // namespace sds
