// SPDX-License-Identifier: GPL-3.0-or-later
// Image groups, and the images of one group.
#include "dialogs.hpp"
#include "page.hpp"

namespace sds {
namespace {

std::string P(const char *key, std::vector<Arg> args = {}) { return T("ImageGroupsPage", key, args); }
std::string I(const char *key, std::vector<Arg> args = {}) { return T("ImagesPage", key, args); }

class ImageGroupsPage : public Page {
public:
    explicit ImageGroupsPage(ContextPtr c) : Page(std::move(c), T("MainForm", "ImageGroupsToolStripMenuItem.Text")) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(P("colName.HeaderText"), "name"), text_column(P("colDescription.HeaderText"), "description", false, true),
            number_column(P("colImages.HeaderText"), "imageCount"),
            {.title = "Res.RWM", .text = [](const Json &g) { return format_bytes(g["resourceFileBytes"].i64()); }, .sort = [](const Json &g) { return g["resourceFileBytes"]; }, .css = {}},
            text_column(P("colUncPath.HeaderText"), "uncPath", true), date_column(P("colModified.HeaderText"), "modifiedUtc")}, P("gridGroups.EmptyText")));
        add_action({.id = "new", .text = P("btnNewGroup.Text"), .icon = "folder-new-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return create(); }, .primary = true});
        add_action({.id = "add", .text = P("btnAddImages.Text"), .icon = "list-add-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control><Shift>n", .run = [this] { return add_images(grid_->single()["name"].str()); }});
        add_action({.id = "show", .text = P("btnShowImages.Text"), .icon = "folder-open-symbolic", .need = Need::One, .admin = false, .accel = "", .run = [this] { return show(); }});
        add_action({.id = "edit", .text = P("btnEdit.Text"), .icon = "document-edit-symbolic", .need = Need::One, .admin = true, .accel = "<Alt>Return", .run = [this] { return edit(); }});
        add_action({.id = "acl", .text = P("btnPermissions.Text"), .icon = "security-high-symbolic", .need = Need::One, .admin = true, .accel = "", .run = [this] { return permissions(); }});
        add_action({.id = "compact", .text = P("btnCompact.Text"), .icon = "drive-harddisk-symbolic", .need = Need::Any, .admin = true, .accel = "", .run = [this] { return compact(); }});
        add_action({.id = "delete", .text = P("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        grid_->activated = [this] { ctx->navigate(ImageGroupKey + grid_->single()["name"].str()); };
        finish(grid_->widget, grid_, "Group");
        if (admin()) accept_files(root, {"wim", "esd"}, [this](std::string f) { run([this, f] { return add_images(grid_->single()["name"].str(), f); }); });
    }
    std::vector<std::string> topics() const override { return {"imageGroups", "images"}; }

private:
    Grid *grid_;
    Task<> load() override {
        auto groups = (co_await api()->get("api/image-groups")).arr();
        grid_->set_items(groups);
        if (ctx->image_groups_changed) ctx->image_groups_changed(groups);
    }
    Task<> create() {
        if (!co_await edit_image_group(root, api(), {})) co_return;
        notify(P("GroupCreated.Message"));
        co_await load();
    }
    Task<> show() {
        ctx->navigate(ImageGroupKey + grid_->single()["name"].str());
        co_return;
    }
    Task<> edit() {
        if (!co_await edit_image_group(root, api(), grid_->single())) co_return;
        notify(P("GroupSaved.Message"));
        co_await load();
    }
    Task<> permissions() {
        std::string name = grid_->single()["name"].str(), path = "api/image-groups/" + seg(name) + "/acl";
        Json acl = co_await api()->get(path);
        auto client = api();
        auto save = [client, path](Json changed) -> Task<> { co_await client->put(path, changed); };
        if (co_await edit_acl(root, P("Permissions.Label", {name}), acl, save)) notify(T("SdsPage", "PermissionsSaved.Message"));
    }
    Task<> compact() {
        auto groups = grid_->selected();
        auto names = names_in(groups, "name");
        std::string text = ask_about("Group.Compact", names, P("RebuildsResRWMReclaimSpace.Message"));
        if (!co_await ask(root, P(names.size() == 1 ? "CompactGroup.Label" : "CompactGroups.Label"), text, P("btnCompact.Text"))) co_return;
        std::vector<Json> jobs;
        for (auto &n : names) jobs.push_back(co_await api()->post("api/image-groups/" + seg(n) + "/compact"));
        auto done = co_await track_all(jobs, P("Compact.Label", {join(names)}));
        co_await load();
        int64_t bytes = 0;
        size_t good = 0;
        for (auto &j : done)
            if (j["status"].str() == "Succeeded") good++, bytes += job_result(j)["bytesReclaimed"].i64();
        if (good) notify(count_text(good, "Group.Compacted", format_bytes(bytes)));
    }
    Task<> remove() {
        auto groups = grid_->selected();
        auto r = co_await delete_image_groups(root, api(), groups);
        if (!r.changed && !r.done) co_return;
        co_await load();
        notify(r.done ? count_text(groups.size(), "Group.Deleted") : P("OnlySomeGroupsWereDeleted.Message"));
    }
};

class ImagesPage : public Page {
public:
    ImagesPage(ContextPtr c, const std::string &group) : Page(std::move(c), group), group_(group) {
        grid_ = add_grid(std::make_unique<Grid>("id", std::vector<Column>{
            text_column(I("colName.HeaderText"), "name", false, true), text_column(I("colFile.HeaderText"), "fileName", true), text_column(I("colArch.HeaderText"), "architecture"),
            {.title = I("colVersion.HeaderText"), .text = [](const Json &i) { return trim(i["version"].str() + " " + i["editionId"].str()); }, .sort = {}, .css = {}},
            {.title = I("colLanguages.HeaderText"), .text = [](const Json &i) { return join(i["languages"].strings()); }, .sort = {}, .css = {}},
            {.title = I("colSize.HeaderText"), .text = [](const Json &i) { return format_bytes(i["totalBytes"].i64()); }, .sort = [](const Json &i) { return i["totalBytes"]; }, .css = {}},
            number_column(I("colPriority.HeaderText"), "priority"),
            {.title = I("colState.HeaderText"), .text = [](const Json &i) {
                 std::vector<std::string> s = {I(i["enabled"].b() ? "Enabled.Label" : "Disabled.Label")};
                 if (i["status"].str() != "Ready") s.push_back(value_text("ImageStatus", i["status"].str()));
                 if (i["hasUnattend"].b()) s.push_back(I("Unattend.Label"));
                 return join(s);
             }, .sort = {}, .css = [](const Json &i) -> const char * { return i["status"].str() != "Ready" ? "error" : i["enabled"].b() ? nullptr : "warning"; }}}, I("gridImages.EmptyText")));
        add_action({.id = "add", .text = I("btnAddImages.Text"), .icon = "list-add-symbolic", .need = Need::Nothing, .admin = true, .accel = "<Control>n", .run = [this] { return add_images(group_); }, .primary = true});
        add_action({.id = "details", .text = I("btnDetails.Text"), .icon = "document-properties-symbolic", .need = Need::One, .admin = false, .accel = "<Alt>Return", .run = [this] { return details(); }});
        add_action({.id = "toggle", .text = I("btnToggle.Text"), .icon = "process-stop-symbolic", .need = Need::Any, .admin = true, .accel = "<Control>e", .run = [this] { return toggle(); }});
        add_action({.id = "export", .text = I("btnExport.Text"), .icon = "folder-download-symbolic", .need = Need::One, .admin = true, .accel = "<Control><Shift>e", .run = [this] { return export_one(); }});
        add_action({.id = "copy", .text = I("btnCopy.Text"), .icon = "edit-copy-symbolic", .need = Need::Any, .admin = true, .accel = "<Control><Shift>c", .run = [this] { return copy(false); }});
        add_action({.id = "move", .text = I("btnMove.Text"), .icon = "document-send-symbolic", .need = Need::Any, .admin = true, .accel = "<Control><Shift>m", .run = [this] { return copy(true); }});
        add_action({.id = "replace", .text = I("btnReplace.Text"), .icon = "view-refresh-symbolic", .need = Need::One, .admin = true, .accel = "", .run = [this] { return replace(); }});
        add_action({.id = "delete", .text = I("btnDelete.Text"), .icon = "user-trash-symbolic", .need = Need::Any, .admin = true, .accel = "Delete", .run = [this] { return remove(); }, .danger = true});
        grid_->activated = [this] { run([this] { return details(); }); };
        finish(grid_->widget, grid_, "Image");
        if (!admin()) return;
        accept_files(root, {"wim", "esd"}, [this](std::string f) { run([this, f] { return add_images(group_, f); }); });
        grid_->set_draggable([this](bool started) {
            if (!started) { ctx->drag.reset(); return; }
            ctx->drag = Drag{[this](const std::string &key) { return key.starts_with(ImageGroupKey) && !same(key.substr(ImageGroupKey.size()), group_); },
                             [this](const std::string &key, bool copied) { run([this, copied, target = key.substr(ImageGroupKey.size())] { return copy(!copied, target); }); }};
        });
    }
    std::vector<std::string> topics() const override { return {"images", "imageGroups"}; }

private:
    std::string group_;
    Grid *grid_;
    Task<> load() override {
        auto groups = (co_await api()->get("api/image-groups")).arr();
        if (std::ranges::none_of(groups, [this](const Json &g) { return same(g["name"].str(), group_); })) {
            if (ctx->image_groups_changed) ctx->image_groups_changed(groups); // the sidebar leaves this page
            throw std::runtime_error(I("ImageGroupNoLongerExists.Message", {group_}));
        }
        co_await load_live();
    }
    Task<> load_live() override {
        std::string path = "api/images" + query("group", group_);
        grid_->set_items((co_await api()->get(path)).arr());
    }
    bool all_disabled() const { return std::ranges::none_of(grid_->selected(), [](const Json &i) { return i["enabled"].b(); }); }
    void selection_changed() override {
        bool enabling = !grid_->selected().empty() && all_disabled();
        relabel("toggle", I(enabling ? "Enable.Label" : "btnToggle.Text"), enabling ? "object-select-symbolic" : "process-stop-symbolic");
    }
    Task<> details() {
        Json image = grid_->single();
        if (image.null() || !co_await image_properties(root, api(), image, admin())) co_return;
        notify(I("ImageSaved.Message"));
        co_await load_live();
    }
    Task<> toggle() {
        auto images = grid_->selected();
        bool enabling = all_disabled();
        co_await batch(images, [](const Json &i) { return i["name"].str(); },
                       [this, enabling](const Json &i) -> Task<> { co_await api()->patch("api/images/" + i["id"].str(), Json::object({{"enabled", enabling}})); },
                       count_text(images.size(), enabling ? "Image.Enabled" : "Image.Disabled"));
    }
    Task<> export_one() {
        Json image = grid_->single(), job = co_await export_image(root, api(), image);
        if (job.null()) co_return;
        std::string name = image["name"].str();
        Json done = co_await track(job, I("btnExport.Text") + " " + name);
        if (done["status"].str() != "Succeeded") co_return;
        Json result = job_result(done);
        if (result["staged"].b()) co_await download_job(done, name.empty() ? image["fileName"].str() : name);
        else notify(result["path"].str().empty() ? I("ExportedDestinationPath.Message") : I("Exported.Message", {result["path"].str()}));
    }
    Task<> copy(bool move, std::string target = "") {
        auto images = grid_->selected();
        std::vector<std::string> targets;
        for (auto &g : (co_await api()->get("api/image-groups")).arr())
            if (!same(g["name"].str(), group_)) targets.push_back(g["name"].str());
        if (targets.empty()) throw std::runtime_error(I("AnotherImageGroupNeeded.Message"));
        auto r = co_await copy_images(root, api(), images, move, targets, target);
        if (r.jobs.empty()) co_return;
        std::string title = images.size() == 1 ? I(move ? "Move.Label" : "Copy.Label", {images[0]["name"].str()}) : I(move ? "MoveImages.Label" : "CopyImages.Label");
        auto done = co_await track_all(r.jobs, title);
        co_await load_live();
        auto good = size_t(std::ranges::count_if(done, [](const Json &j) { return j["status"].str() == "Succeeded"; }));
        if (good) notify(count_text(good, move ? "Image.Moved" : "Image.Copied"));
    }
    Task<> replace() {
        Json image = grid_->single(), job = co_await replace_image(root, api(), image);
        if (job.null()) co_return;
        Json done = co_await track(job, I("btnReplace.Text") + " " + image["name"].str());
        co_await load_live();
        if (done["status"].str() == "Succeeded") notify(I("ImageReplaced.Message"));
    }
    Task<> remove() {
        auto images = grid_->selected();
        std::vector<std::string> names;
        for (auto &i : images) names.push_back(i["name"].str() + " (" + i["fileName"].str() + ")");
        std::string text = ask_about("Image.Delete", names, I("DataStaysResRWMUntil.Message", {group_}));
        if (!co_await ask(root, I(names.size() == 1 ? "DeleteImage.Label" : "DeleteImages.Label"), text, I("btnDelete.Text"), true)) co_return;
        co_await batch(images, [](const Json &i) { return i["name"].str(); }, [this](const Json &i) { return api()->del("api/images/" + i["id"].str()); }, count_text(images.size(), "Image.Deleted"));
    }
};
} // namespace

Page *image_groups_page(ContextPtr c) { return new ImageGroupsPage(std::move(c)); }
Page *images_page(ContextPtr c, const std::string &group) { return new ImagesPage(std::move(c), group); }

} // namespace sds
