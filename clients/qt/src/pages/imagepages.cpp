#include "imagepages.h"

#include "dialogs/show.h"

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc groupTexts("ImageGroupsPage");
constexpr Loc imageTexts("ImagesPage");

QString imagePath(const Json &image, const QString &rest = {})
{
    return "api/images/"_L1 + str(image, "id") + rest;
}

QString groupPath(const QString &name, const QString &rest = {})
{
    return "api/image-groups/"_L1 + Api::seg(name) + rest;
}
}

ImageGroupsPage::ImageGroupsPage(PageContext &context)
    : Page(context)
    , m_groups(new ItemTable)
{
    const Loc &loc = groupTexts;
    m_groups->setKey("id");
    m_groups->setEmptyText(loc("gridGroups.EmptyText"));
    m_groups->setColumns({
        {loc("colName.HeaderText"), [](const Json &g) { return str(g, "name"); }},
        {loc("colDescription.HeaderText"), [](const Json &g) { return str(g, "description"); }},
        {loc("colImages.HeaderText"), [](const Json &g) { return str(g, "imageCount"); }},
        {u"Res.RWM"_s, [](const Json &g) { return formatBytes(num(g, "resourceFileBytes")); }, [](const Json &g) { return num(g, "resourceFileBytes"); }},
        {loc("colUncPath.HeaderText"), [](const Json &g) { return str(g, "uncPath"); }, {}, {}, true},
        {loc("colModified.HeaderText"), [](const Json &g) { return formatDate(when(g, "modifiedUtc")); }, [](const Json &g) { return when(g, "modifiedUtc"); }},
    });
    body()->addWidget(m_groups, 1);

    addAdminAction(loc("btnNewGroup.Text"), u"folder-new list-add"_s, Always, [this] { return edit({}); }, QKeySequence(u"Ctrl+N"_s));
    addAdminAction(loc("btnAddImages.Text"), u"list-add"_s, Always, [this] { return addImages(str(m_groups->selectedItem(), "name")); }, QKeySequence(u"Ctrl+Shift+N"_s));
    addPageSeparator();
    const auto show = [this]() -> Task<> {
        this->context().navigate(PageContext::imageGroupKey(str(m_groups->selectedItem(), "name")));
        co_return;
    };
    addPageAction(loc("btnShowImages.Text"), u"view-list-details document-open-folder"_s, Single, show);
    addAdminAction(loc("btnEdit.Text"), u"document-edit"_s, Single, [this] { return edit(m_groups->selectedItem()); }, QKeySequence(u"Alt+Return"_s));
    addAdminAction(loc("btnPermissions.Text"), u"preferences-system-users system-users document-encrypt"_s, Single, [this] {
        const QString name = str(m_groups->selectedItem(), "name");
        return editAcl(groupTexts.f("Permissions.Label", name), groupPath(name, u"/acl"_s));
    });
    addAdminAction(loc("btnCompact.Text"), u"archive-extract run-build-clean edit-clear-all"_s, Selection, [this] { return compact(); });
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    setTable(m_groups);

    connect(m_groups, &ItemTable::itemActivated, this, [this](const Json &group) { this->context().navigate(PageContext::imageGroupKey(str(group, "name"))); });
    if (isAdmin())
        acceptFileDrops(this, {u".wim"_s, u".esd"_s}, [this](const QString &file) { runAction([this, file] { return addImages(str(m_groups->selectedItem(), "name"), file); }); });
}

Task<> ImageGroupsPage::load()
{
    const JsonList groups = co_await api().getList(u"api/image-groups"_s);
    m_groups->setItems(groups);
    context().imageGroupsChanged(groups);
}

Task<> ImageGroupsPage::edit(Json group)
{
    if (!editImageGroup(window(), api(), group))
        co_return;
    notify(groupTexts(group.isEmpty() ? "GroupCreated.Message" : "GroupSaved.Message"));
    co_await load();
}

Task<> ImageGroupsPage::compact()
{
    const JsonList groups = m_groups->selectedItems();
    const QString title = groupTexts(groups.size() == 1 ? "CompactGroup.Label" : "CompactGroups.Label");
    if (!confirm(title, askAbout(u"Group.Compact"_s, namesOf(groups), groupTexts("RebuildsResRWMReclaimSpace.Message"))))
        co_return;
    JsonList jobs;
    QStringList failures;
    for (const Json &group : groups) {
        try {
            jobs << co_await api().post(groupPath(str(group, "name"), u"/compact"_s));
        } catch (const std::exception &e) {
            failures << str(group, "name") + ": "_L1 + describeError(e);
        }
    }
    const JsonList finished = co_await trackJobs(jobs, groups.size() == 1 ? groupTexts.f("Compact.Label", str(groups.first(), "name")) : title);
    if (finished.size() == groups.size() && std::all_of(finished.begin(), finished.end(), succeeded)) {
        qint64 reclaimed = 0;
        for (const Json &job : finished)
            reclaimed += num(jobResult(job).toObject(), "bytesReclaimed");
        notify(countText(groups.size(), u"Group.Compacted"_s, formatBytes(reclaimed)));
    }
    co_await load();
    if (!failures.isEmpty())
        throw AppError(failures.join(u'\n'));
}

Task<> ImageGroupsPage::removeSelected()
{
    const JsonList groups = m_groups->selectedItems();
    const BatchResult result = deleteImageGroups(window(), api(), groups);
    if (result == BatchResult::Cancelled)
        co_return;
    if (result == BatchResult::Done)
        notify(countText(groups.size(), u"Group.Deleted"_s));
    else
        showMessage(groupTexts("OnlySomeGroupsWereDeleted.Message"), MessageBar::Warning);
    co_await load();
}

ImagesPage::ImagesPage(PageContext &context, const QString &group)
    : Page(context)
    , m_group(group)
    , m_images(new ItemTable)
{
    const Loc &loc = imageTexts;
    m_images->setKey("id");
    m_images->setEmptyText(loc("gridImages.EmptyText"));
    m_images->setColumns({
        {loc("colName.HeaderText"), [](const Json &i) { return str(i, "name"); }},
        {loc("colFile.HeaderText"), [](const Json &i) { return str(i, "fileName"); }, {}, {}, true},
        {loc("colArch.HeaderText"), [](const Json &i) { return str(i, "architecture"); }},
        {loc("colVersion.HeaderText"), [](const Json &i) { return QString(str(i, "version") + u' ' + str(i, "editionId")).trimmed(); }},
        {loc("colLanguages.HeaderText"), [](const Json &i) { return strs(i, "languages").join(", "_L1); }},
        {loc("colSize.HeaderText"), [](const Json &i) { return formatBytes(num(i, "totalBytes")); }, [](const Json &i) { return num(i, "totalBytes"); }},
        {loc("colPriority.HeaderText"), [](const Json &i) { return str(i, "priority"); }},
        {loc("colState.HeaderText"),
         [](const Json &i) {
             QStringList parts{imageTexts(flag(i, "enabled") ? "Enabled.Label" : "Disabled.Label"), describe("ImageStatus", str(i, "status"))};
             if (flag(i, "hasUnattend"))
                 parts << imageTexts("Unattend.Label");
             return parts.join(", "_L1);
         },
         {},
         [](const Json &i) { return str(i, "status") != "Ready"_L1 ? Theme::bad() : flag(i, "enabled") ? QColor() : Theme::warn(); }},
    });
    body()->addWidget(m_images, 1);

    addAdminAction(loc("btnAddImages.Text"), u"list-add"_s, Always, [this] { return addImages(m_group); }, QKeySequence(u"Ctrl+N"_s));
    addPageSeparator();
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Single, [this] { return showProperties(); }, QKeySequence(u"Alt+Return"_s));
    m_toggle = addAdminAction(loc("btnToggle.Text"), u"media-playback-pause"_s, Selection, [this] { return toggle(); }, QKeySequence(u"Ctrl+E"_s));
    addAdminAction(loc("btnExport.Text"), u"document-export"_s, Single, [this] { return exportSelected(); }, QKeySequence(u"Ctrl+Shift+E"_s));
    addAdminAction(loc("btnCopy.Text"), u"edit-copy"_s, Selection, [this] { return copy(false); }, QKeySequence(u"Ctrl+Shift+C"_s));
    addAdminAction(loc("btnMove.Text"), u"edit-move go-jump"_s, Selection, [this] { return copy(true); }, QKeySequence(u"Ctrl+Shift+M"_s));
    addAdminAction(loc("btnReplace.Text"), u"edit-find-replace"_s, Single, [this] { return replace(); });
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    setTable(m_images);

    connect(m_images, &ItemTable::itemActivated, this, [this] { runAction([this] { return showProperties(); }); });
    if (!isAdmin())
        return;
    acceptFileDrops(this, {u".wim"_s, u".esd"_s}, [this](const QString &file) { runAction([this, file] { return addImages(m_group, file); }); });
    m_images->setDragEnabled(true);
    connect(m_images, &ItemTable::itemsDragged, this, [this] {
        const auto targetOf = [group = m_group](const QString &key) {
            const QString prefix = PageContext::imageGroupKey({});
            const QString target = key.startsWith(prefix) ? key.sliced(prefix.size()) : QString();
            return sameText(target, group) ? QString() : target;
        };
        dragItems({[targetOf](const QString &key, bool copy) { return targetOf(key).isEmpty() ? Qt::IgnoreAction : copy ? Qt::CopyAction : Qt::MoveAction; },
                   [this, targetOf](const QString &key, Qt::DropAction action) {
                       runAction([this, action, target = targetOf(key)] { return copy(action == Qt::MoveAction, target); });
                   }});
    });
}

void ImagesPage::selectionChanged()
{
    if (!m_toggle)
        return;
    const JsonList images = m_images->selectedItems();
    const bool enable = !images.isEmpty() && std::none_of(images.begin(), images.end(), [](const Json &i) { return flag(i, "enabled"); });
    m_toggle->setText(imageTexts(enable ? "Enable.Label" : "btnToggle.Text"));
    m_toggle->setIcon(Theme::icon(enable ? u"media-playback-start"_s : u"media-playback-pause"_s));
}

bool ImagesPage::groupExists() const
{
    return std::any_of(m_groups.begin(), m_groups.end(), [this](const Json &g) { return sameText(str(g, "name"), m_group); });
}

Task<> ImagesPage::loadImages()
{
    // GCC 14 crashes when a list with a member in it is part of a co_await.
    const QString path = u"api/images"_s + Api::query({{"group", m_group}});
    co_await loadRows(m_images, path);
}

Task<> ImagesPage::load()
{
    m_groups = co_await api().getList(u"api/image-groups"_s);
    if (!groupExists()) {
        m_images->setItems({});
        throw AppError(imageTexts.f("ImageGroupNoLongerExists.Message", m_group));
    }
    co_await loadImages();
    context().imageGroupsChanged(m_groups);
}

Task<> ImagesPage::loadLive()
{
    m_groups = co_await api().getList(u"api/image-groups"_s);
    if (groupExists())
        co_await loadImages();
    // This may close the page, when its group is gone.
    context().imageGroupsChanged(m_groups);
}

Task<> ImagesPage::showProperties()
{
    if (!showImageProperties(window(), api(), m_images->selectedItem(), isAdmin()))
        co_return;
    notify(imageTexts("ImageSaved.Message"));
    co_await loadImages();
}

Task<> ImagesPage::toggle()
{
    JsonList images = m_images->selectedItems();
    const bool enable = std::none_of(images.begin(), images.end(), [](const Json &i) { return flag(i, "enabled"); });
    images.removeIf([enable](const Json &i) { return flag(i, "enabled") == enable; });
    const auto work = [this, enable](Json image) -> Task<> { co_await api().patch(imagePath(image), Json{{u"enabled"_s, enable}}); };
    co_await runBatch(images, [](const Json &i) { return str(i, "name"); }, work, countText(images.size(), enable ? u"Image.Enabled"_s : u"Image.Disabled"_s));
}

Task<> ImagesPage::exportSelected()
{
    const Json image = m_images->selectedItem();
    const Json job = exportImage(window(), api(), image);
    if (job.isEmpty())
        co_return;
    const Json finished = co_await trackJob(job, imageTexts("btnExport.Text") + u' ' + str(image, "name"));
    if (!succeeded(finished))
        co_return;
    const Json result = jobResult(finished).toObject();
    if (flag(result, "staged"))
        co_await downloadJobFile(finished, has(result, "name") ? str(result, "name") : str(image, "fileName"));
    else
        notify(has(result, "path") ? imageTexts.f("Exported.Message", str(result, "path")) : imageTexts("ExportedDestinationPath.Message"));
}

Task<> ImagesPage::copy(bool move, QString target)
{
    const JsonList images = m_images->selectedItems();
    QStringList targets = namesOf(m_groups);
    targets.removeIf([this](const QString &name) { return sameText(name, m_group); });
    if (targets.isEmpty())
        throw AppError(imageTexts("AnotherImageGroupNeeded.Message"));
    const JsonList jobs = copyImages(window(), api(), images, move, targets, target);
    if (jobs.isEmpty())
        co_return;
    const QString title = images.size() == 1 ? imageTexts.f(move ? "Move.Label" : "Copy.Label", str(images.first(), "name")) : imageTexts(move ? "MoveImages.Label" : "CopyImages.Label");
    const JsonList finished = co_await trackJobs(jobs, title);
    if (std::count_if(finished.begin(), finished.end(), succeeded) == jobs.size())
        notify(countText(jobs.size(), move ? u"Image.Moved"_s : u"Image.Copied"_s));
    co_await load();
}

Task<> ImagesPage::replace()
{
    const Json image = m_images->selectedItem();
    const Json job = replaceImage(window(), api(), image);
    if (job.isEmpty())
        co_return;
    const Json finished = co_await trackJob(job, imageTexts("btnReplace.Text") + u' ' + str(image, "name"));
    if (succeeded(finished))
        notify(imageTexts("ImageReplaced.Message"));
    co_await loadImages();
}

Task<> ImagesPage::removeSelected()
{
    const JsonList images = m_images->selectedItems();
    QStringList names;
    for (const Json &image : images)
        names << u"%1 (%2)"_s.arg(str(image, "name"), str(image, "fileName"));
    if (!confirm(imageTexts(images.size() == 1 ? "DeleteImage.Label" : "DeleteImages.Label"),
                 askAbout(u"Image.Delete"_s, names, imageTexts.f("DataStaysResRWMUntil.Message", m_group))))
        co_return;
    const auto work = [this](Json image) -> Task<> { co_await api().remove(imagePath(image)); };
    co_await runBatch(images, [](const Json &i) { return str(i, "name"); }, work, countText(images.size(), u"Image.Deleted"_s));
}
