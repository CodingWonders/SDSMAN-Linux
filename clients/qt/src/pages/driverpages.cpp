#include "driverpages.h"

#include "dialogs/show.h"
#include "pages.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc driverTexts("DriversPage");
constexpr Loc groupsTexts("DriverGroupsPage");
constexpr Loc groupTexts("DriverGroupPage");

QString driverPath(const Json &package)
{
    return "api/drivers/"_L1 + Api::seg(str(package, "id"));
}
}

QList<Column> driverColumns(const Loc &loc, bool full)
{
    QList<Column> columns{
        {loc("colName.HeaderText"), [](const Json &p) { return str(p, "displayName"); }},
        {loc("colFolder.HeaderText"), [](const Json &p) { return str(p, "folderName"); }, {}, {}, true},
        {u"INF"_s, [](const Json &p) { return str(p, "infName"); }},
        {loc("colClass.HeaderText"), [](const Json &p) { return str(p, "className"); }},
        {loc("colProvider.HeaderText"), [](const Json &p) { return str(p, "provider"); }},
        {loc("colVersion.HeaderText"), [](const Json &p) { return has(p, "driverDate") ? u"%1 (%2)"_s.arg(str(p, "version"), str(p, "driverDate")) : str(p, "version"); }},
        {loc("colArch.HeaderText"), [](const Json &p) { return str(p, "architecture"); }},
    };
    if (full)
        columns << Column{loc("colHardwareIds.HeaderText"), [](const Json &p) { return str(p, "hardwareIdCount"); }};
    columns << Column{loc("colSize.HeaderText"), [](const Json &p) { return formatBytes(num(p, "sizeBytes")); }, [](const Json &p) { return num(p, "sizeBytes"); }};
    if (full)
        columns << Column{loc("colGroups.HeaderText"), [](const Json &p) { return strs(p, "groups").join(", "_L1); }};
    columns << Column{loc("colState.HeaderText"),
                      [](const Json &p) {
                          QStringList parts{driverTexts(flag(p, "enabled") ? "Enabled.Label" : "Disabled.Label"), driverTexts(flag(p, "signed") ? "Signed.Label" : "Unsigned.Label")};
                          if (flag(p, "bootCritical"))
                              parts << driverTexts("BootCritical.Label");
                          return parts.join(", "_L1);
                      },
                      {},
                      [](const Json &p) { return flag(p, "enabled") && flag(p, "signed") ? QColor() : Theme::warn(); }};
    return columns;
}

DriversPage::DriversPage(PageContext &context)
    : Page(context)
    , m_drivers(new ItemTable)
    , m_architecture(new QComboBox)
    , m_groupFilter(new QComboBox)
    , m_enabled(new QComboBox)
    , m_class(new QLineEdit)
{
    const Loc &loc = driverTexts;
    const auto addFilter = [this](const QString &caption, QWidget *input) {
        if (filterRow()->count() > 0)
            filterRow()->addSpacing(8);
        auto *label = new QLabel(caption + u':');
        label->setBuddy(input);
        filterRow()->addWidget(label);
        filterRow()->addWidget(input);
    };
    m_search = addSearch(loc("NameProviderHardwareId.Label"));
    // In a row of its own: there is no room for it next to the filters in every language.
    filterRow()->removeWidget(m_search);
    body()->insertWidget(body()->indexOf(filterRow()), m_search);
    addFilter(loc("lblArchitecture.Text"), m_architecture);
    addFilter(loc("lblClass.Text"), m_class);
    addFilter(loc("lblDriverGroup.Text"), m_groupFilter);
    addFilter(loc("lblEnabled.Text"), m_enabled);
    auto *apply = new QPushButton(Theme::icon(u"view-filter"_s), loc("btnApplyFilters.Text"));
    filterRow()->addSpacing(8);
    filterRow()->addWidget(apply);
    filterRow()->addStretch(1);

    const QString examples = loc("NetSCSIAdapter.Message");
    m_class->setPlaceholderText(examples.section(u',', 0, 0));
    m_class->setToolTip(examples);
    m_class->setFixedWidth(m_class->fontMetrics().averageCharWidth() * 14);

    m_architecture->addItem(loc("Any.Label"), QString());
    for (const QString &architecture : Values::Architectures)
        m_architecture->addItem(architecture, architecture);
    m_enabled->addItem(loc("Any.Label"), QString());
    m_enabled->addItem(loc("Enabled.Label"), u"true"_s);
    m_enabled->addItem(loc("Disabled.Label"), u"false"_s);
    showGroupFilter();

    const auto query = [this] { runAction([this] { return loadPackages(); }); };
    connect(apply, &QPushButton::clicked, this, query);
    connect(m_search, &QLineEdit::returnPressed, this, query);
    connect(m_class, &QLineEdit::returnPressed, this, query);
    for (QComboBox *box : {m_architecture, m_groupFilter, m_enabled})
        connect(box, &QComboBox::currentIndexChanged, this, query);

    m_drivers->setKey("id");
    m_drivers->setEmptyText(loc("gridDrivers.EmptyText"));
    m_drivers->setColumns(driverColumns(loc, true));
    body()->addWidget(m_drivers, 1);

    addAdminAction(loc("btnImport.Text"), u"list-add"_s, Always, [this] { return addDrivers(); }, QKeySequence(u"Ctrl+N"_s));
    addAdminAction(loc("btnAddPack.Text"), u"archive-insert package-x-generic"_s, Always, [this] { return addDriverPack(); }, QKeySequence(u"Ctrl+Shift+N"_s));
    addPageSeparator();
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Single, [this] { return showProperties(); }, QKeySequence(u"Alt+Return"_s));
    m_toggle = addAdminAction(loc("btnToggle.Text"), u"media-playback-pause"_s, Selection, [this] { return toggle(); }, QKeySequence(u"Ctrl+E"_s));
    addAdminAction(loc("btnAddToGroup.Text"), u"folder-add folder-new"_s, Selection, [this] { return addToGroup(); }, QKeySequence(u"Ctrl+G"_s));
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    setTable(m_drivers);

    connect(m_drivers, &ItemTable::itemActivated, this, [this] { runAction([this] { return showProperties(); }); });
    if (!isAdmin())
        return;
    m_drivers->setDragEnabled(true);
    connect(m_drivers, &ItemTable::itemsDragged, this, [this] { dragPackages({}); });
    acceptFileDrops(this, {u".zip"_s, u".dtdrvpak"_s}, [this](const QString &file) {
        runAction([this, file] { return file.endsWith(".zip"_L1, Qt::CaseInsensitive) ? addDrivers(file) : addDriverPack(file); });
    });
}

bool DriversPage::canRefresh() const
{
    const auto isOpen = [](const QComboBox *box) { return box->view()->isVisible(); };
    return Page::canRefresh() && !isOpen(m_architecture) && !isOpen(m_groupFilter) && !isOpen(m_enabled);
}

void DriversPage::selectionChanged()
{
    if (!m_toggle)
        return;
    const JsonList packages = m_drivers->selectedItems();
    const bool enable = !packages.isEmpty() && std::none_of(packages.begin(), packages.end(), [](const Json &p) { return flag(p, "enabled"); });
    m_toggle->setText(driverTexts(enable ? "Enable.Label" : "btnToggle.Text"));
    m_toggle->setIcon(Theme::icon(enable ? u"media-playback-start"_s : u"media-playback-pause"_s));
}

void DriversPage::showGroupFilter()
{
    const QSignalBlocker blocker(m_groupFilter);
    const QString current = m_groupFilter->currentData().toString();
    m_groupFilter->clear();
    m_groupFilter->addItem(driverTexts("Any.Label"), QString());
    for (const Json &group : std::as_const(m_groups))
        m_groupFilter->addItem(str(group, "name"), str(group, "name"));
    m_groupFilter->setCurrentIndex(std::max(0, m_groupFilter->findData(current)));
}

Task<> DriversPage::load()
{
    m_groups = co_await api().getList(u"api/driver-groups"_s);
    showGroupFilter();
    co_await loadPackages();
}

Task<> DriversPage::loadLive()
{
    const QStringList before = namesOf(m_groups);
    m_groups = co_await api().getList(u"api/driver-groups"_s);
    if (namesOf(m_groups) != before)
        showGroupFilter();
    co_await loadRows(m_drivers, u"api/drivers"_s + m_query);
}

Task<> DriversPage::loadPackages()
{
    const QString query = Api::query({{"architecture", m_architecture->currentData().toString()},
                                      {"class", m_class->text().trimmed()},
                                      {"group", m_groupFilter->currentData().toString()},
                                      {"search", m_search->text().trimmed()},
                                      {"enabled", m_enabled->currentData().toString()}});
    m_query = query;
    co_await loadRows(m_drivers, u"api/drivers"_s + query);
}

Task<> DriversPage::showProperties()
{
    const Json package = co_await api().getObject(driverPath(m_drivers->selectedItem()));
    if (!showDriverProperties(window(), api(), package, isAdmin()))
        co_return;
    notify(driverTexts("DriverPackageSaved.Message"));
    co_await load();
}

Task<> DriversPage::toggle()
{
    JsonList packages = m_drivers->selectedItems();
    const bool enable = std::none_of(packages.begin(), packages.end(), [](const Json &p) { return flag(p, "enabled"); });
    packages.removeIf([enable](const Json &p) { return flag(p, "enabled") == enable; });
    const auto work = [this, enable](Json package) -> Task<> { co_await api().patch(driverPath(package), Json{{u"enabled"_s, enable}}); };
    co_await runBatch(packages, [](const Json &p) { return str(p, "displayName"); }, work, countText(packages.size(), enable ? u"Package.Enabled"_s : u"Package.Disabled"_s));
}

Task<> DriversPage::addToGroup()
{
    const JsonList packages = m_drivers->selectedItems();
    QStringList candidates = namesOf(m_groups);
    candidates.removeIf([&packages](const QString &group) {
        return std::all_of(packages.begin(), packages.end(), [&group](const Json &p) { return strs(p, "groups").contains(group); });
    });
    if (candidates.isEmpty())
        throw AppError(driverTexts(m_groups.isEmpty()          ? "CreateDriverGroupFirst.Message"
                                       : packages.size() == 1 ? "PackageAlreadyEveryDriverGroup.Message"
                                                              : "PackagesAreAlreadyEveryDriver.Message"));
    if (!addDriversToGroup(window(), api(), packages, candidates))
        co_return;
    notify(countText(packages.size(), u"Package.Added"_s));
    co_await loadPackages();
}

Task<> DriversPage::removeSelected()
{
    const JsonList packages = m_drivers->selectedItems();
    const bool one = packages.size() == 1;
    if (!confirm(driverTexts(one ? "DeleteDriverPackage.Label" : "DeleteDriverPackages.Label"),
                 askAbout(u"Package.Delete"_s, namesOf(packages, "folderName"), driverTexts(one ? "FolderDeletedToo.Message" : "TheirFoldersAreDeletedToo.Message"))))
        co_return;
    const auto work = [this](Json package) -> Task<> { co_await api().remove(driverPath(package)); };
    co_await runBatch(packages, [](const Json &p) { return str(p, "displayName"); }, work, countText(packages.size(), u"Package.Deleted"_s));
}

DriverGroupsPage::DriverGroupsPage(PageContext &context)
    : Page(context)
    , m_groups(new ItemTable)
{
    const Loc &loc = groupsTexts;
    body()->addWidget(makeLabel(loc("lblLead.Text"), true));
    m_groups->setKey("id");
    m_groups->setEmptyText(loc("gridGroups.EmptyText"));
    m_groups->setColumns({
        {loc("colName.HeaderText"), [](const Json &g) { return str(g, "name"); }},
        {loc("colDescription.HeaderText"), [](const Json &g) { return str(g, "description"); }},
        {loc("colEnabled.HeaderText"), [](const Json &g) { return groupsTexts(flag(g, "enabled") ? "colEnabled.HeaderText" : "Disabled.Label"); }, {},
         [](const Json &g) { return flag(g, "enabled") ? Theme::good() : Theme::warn(); }},
        {loc("colApplicability.HeaderText"), [](const Json &g) { return describe("DriverApplicability", str(g, "applicability")); }},
        {loc("colFilters.HeaderText"), [](const Json &g) { return describeDriverFilters(list(g, "filters")); }},
        {loc("colPackages.HeaderText"), [](const Json &g) { return str(g, "packageCount"); }},
        {loc("colCreated.HeaderText"), [](const Json &g) { return formatDate(when(g, "createdUtc")); }, [](const Json &g) { return when(g, "createdUtc"); }},
    });
    body()->addWidget(m_groups, 1);

    addAdminAction(loc("btnNewGroup.Text"), u"folder-new list-add"_s, Always, [this]() -> Task<> {
        if (!createDriverGroup(window(), api()))
            co_return;
        notify(groupsTexts("DriverGroupSaved.Message"));
        co_await load();
    }, QKeySequence(u"Ctrl+N"_s));
    addPageSeparator();
    addPageAction(loc("btnPackages.Text"), u"view-list-details document-open-folder"_s, Single, [this]() -> Task<> {
        this->context().navigate(PageContext::driverGroupKey(str(m_groups->selectedItem(), "name")));
        co_return;
    });
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Single, [this]() -> Task<> {
        QString name;
        if (!showDriverGroupProperties(window(), api(), m_groups->selectedItem(), isAdmin(), &name))
            co_return;
        notify(groupsTexts("DriverGroupSaved.Message"));
        co_await load();
    }, QKeySequence(u"Alt+Return"_s));
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this]() -> Task<> {
        const JsonList groups = m_groups->selectedItems();
        JsonList packages;
        QSet<QString> known;
        for (const Json &group : groups) {
            const JsonList inside = co_await api().getList("api/driver-groups/"_L1 + Api::seg(str(group, "name")) + "/packages"_L1);
            for (const Json &package : inside) {
                if (!known.contains(str(package, "id")))
                    packages << package;
                known.insert(str(package, "id"));
            }
        }
        const BatchResult result = deleteDriverGroups(window(), api(), askAbout(u"Group.Delete"_s, namesOf(groups)), groups, packages);
        if (result == BatchResult::Cancelled)
            co_return;
        if (result == BatchResult::Done)
            notify(countText(groups.size(), u"Group.Deleted"_s));
        co_await load();
    }, QKeySequence(Qt::Key_Delete));
    setTable(m_groups);
    connect(m_groups, &ItemTable::itemActivated, this, [this](const Json &group) { this->context().navigate(PageContext::driverGroupKey(str(group, "name"))); });
}

Task<> DriverGroupsPage::load()
{
    const JsonList groups = co_await api().getList(u"api/driver-groups"_s);
    m_groups->setItems(groups);
    context().driverGroupsChanged(groups);
}

DriverGroupPage::DriverGroupPage(PageContext &context, const QString &group)
    : Page(context)
    , m_group(group)
    , m_lead(makeLabel(groupTexts("lblLead.Text"), true))
    , m_packages(new ItemTable)
{
    const Loc &loc = groupTexts;
    body()->addWidget(m_lead);
    m_packages->setKey("id");
    m_packages->setEmptyText(loc("gridPackages.EmptyText"));
    m_packages->setColumns(driverColumns(loc, false));
    body()->addWidget(m_packages, 1);

    addAdminAction(loc("btnAddPackages.Text"), u"list-add"_s, Always, [this] { return addPackages(); }, QKeySequence(u"Ctrl+N"_s));
    m_properties = addPageAction(loc("btnGroupProperties.Text"), u"configure"_s, Always, [this] { return showGroup(); }, QKeySequence(u"Ctrl+P"_s));
    addPageSeparator();
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Single, [this] { return showPackage(); }, QKeySequence(u"Alt+Return"_s));
    addAdminAction(loc("btnRemove.Text"), u"list-remove"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    setTable(m_packages);
    connect(m_packages, &ItemTable::itemActivated, this, [this] { runAction([this] { return showPackage(); }); });
    if (isAdmin()) {
        m_packages->setDragEnabled(true);
        connect(m_packages, &ItemTable::itemsDragged, this, [this] { dragPackages(m_group); });
    }
}

QString DriverGroupPage::path(const QString &rest) const
{
    return "api/driver-groups/"_L1 + Api::seg(m_group) + rest;
}

Json DriverGroupPage::find(const JsonList &groups, const QString &name)
{
    for (const Json &group : groups) {
        if (sameText(str(group, "name"), name))
            return group;
    }
    return {};
}

Task<> DriverGroupPage::load()
{
    const JsonList groups = co_await api().getList(u"api/driver-groups"_s);
    const Json group = find(groups, m_group);
    m_properties->setEnabled(!group.isEmpty());
    if (group.isEmpty()) {
        m_lead->setText(groupTexts.f("DriverGroupNoLongerExists.Message", m_group));
        m_packages->setItems({});
        co_return;
    }
    const QString description = str(group, "description");
    m_lead->setText(groupTexts.f("Filters.Label", str(group, "name"), description.isEmpty() ? QString() : " - "_L1 + description,
                                 groupTexts(flag(group, "enabled") ? "Enabled.Label" : "Disabled.Label"),
                                 groupTexts(str(group, "applicability") == "All"_L1 ? "AllPackages.Label" : "MatchingPackages.Label"),
                                 describeDriverFilters(list(group, "filters"))));
    co_await loadRows(m_packages, path(u"/packages"_s));
    context().driverGroupsChanged(groups);
}

Task<> DriverGroupPage::showGroup()
{
    const Json group = find(co_await api().getList(u"api/driver-groups"_s), m_group);
    if (group.isEmpty())
        throw AppError(groupTexts.f("DriverGroupNoLongerExists.Message", m_group));
    QString name;
    if (!showDriverGroupProperties(window(), api(), group, isAdmin(), &name))
        co_return;
    if (name == m_group) {
        notify(groupTexts("DriverGroupSaved.Message"));
        co_await load();
        co_return;
    }
    // Another name is another page; this one goes away with its node.
    const JsonList groups = co_await api().getList(u"api/driver-groups"_s);
    PageContext &shell = context();
    shell.driverGroupsChanged(groups);
    shell.navigate(PageContext::driverGroupKey(name));
}

Task<> DriverGroupPage::addPackages()
{
    const JsonList members = co_await api().getList(path(u"/packages"_s));
    const JsonList all = co_await api().getList(u"api/drivers"_s);
    const QStringList memberIds = namesOf(members, "id");
    const QSet<QString> ids(memberIds.begin(), memberIds.end());
    JsonList others = all;
    others.removeIf([&ids](const Json &p) { return ids.contains(str(p, "id")); });
    if (others.isEmpty())
        throw AppError(groupTexts(all.isEmpty() ? "ThereAreNoDriverPackages.Message" : "EveryDriverPackageAlreadyGroup.Message"));
    if (!addPackagesToGroup(window(), api(), m_group, others))
        co_return;
    notify(groupTexts("PackagesAddedGroup.Message"));
    co_await load();
}

Task<> DriverGroupPage::showPackage()
{
    const Json package = co_await api().getObject(driverPath(m_packages->selectedItem()));
    if (!showDriverProperties(window(), api(), package, isAdmin()))
        co_return;
    notify(groupTexts("DriverPackageSaved.Message"));
    co_await load();
}

Task<> DriverGroupPage::removeSelected()
{
    const JsonList packages = m_packages->selectedItems();
    const QString note = groupTexts.f(packages.size() == 1 ? "LeavesGroupPackageItselfKept.Message" : "TheyLeaveGroupPackagesThemselves.Message", m_group);
    if (!confirm(groupTexts("btnRemove.Text"), askAbout(u"Package.Remove"_s, namesOf(packages, "displayName"), note)))
        co_return;
    co_await api().post(path(u"/packages/remove"_s), Json{{u"packageIds"_s, QJsonArray::fromStringList(namesOf(packages, "id"))}});
    notify(countText(packages.size(), u"Package.Removed"_s));
    co_await load();
}
