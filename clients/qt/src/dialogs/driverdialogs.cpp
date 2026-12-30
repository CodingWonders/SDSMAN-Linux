#include "common.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSet>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace
{
QString groupPath(const QString &group, const QString &rest = {})
{
    return "api/driver-groups/"_L1 + Api::seg(group) + rest;
}

QString titleOf(const Json &package)
{
    return has(package, "displayName") && !str(package, "displayName").isEmpty() ? str(package, "displayName") : str(package, "infName");
}

QStringList idsOf(const JsonList &packages)
{
    QStringList ids;
    for (const Json &package : packages)
        ids << str(package, "id");
    return ids;
}

Json packageIds(const QStringList &ids)
{
    return Json{{u"packageIds"_s, toArray(ids)}};
}

Choices applicabilityChoices(const Loc &loc)
{
    Choices choices;
    for (const QString &value : Values::DriverApplicability)
        choices.append({value, loc("Applicability."_L1 + value + ".Label"_L1)});
    return choices;
}

void clickOnDelete(QTreeWidget *list, QPushButton *button)
{
    auto *action = new QAction(list);
    action->setShortcut(Qt::Key_Delete);
    action->setShortcutContext(Qt::WidgetShortcut);
    list->addAction(action);
    QObject::connect(action, &QAction::triggered, button, &QPushButton::click);
}

class PackageProperties : public PropertiesDialog
{
    static constexpr Loc loc{"DriverPackagePropertiesDialog"};

public:
    PackageProperties(Api &api, const Json &package, bool canEdit, QWidget *parent)
        : PropertiesDialog({}, canEdit, parent)
        , m_api(api)
    {
        QVBoxLayout *general = addTab(loc("tpGeneral.Text"));
        m_name = new FieldsForm({Field::text("name", Loc("DriversPage")("colName.HeaderText")), Field::check("enabled", loc("chkEnabled.Text"))});
        addHeader(general, u"package-x-generic"_s, m_name);
        m_details = new FieldsForm({
            Field::info("provider", caption(loc("lblProviderCaption.Text")), {}),
            Field::info("class", caption(loc("lblClassCaption.Text")), {}),
            Field::info("classGuid", caption(loc("lblClassGuidCaption.Text")), {}),
            Field::info("version", caption(loc("lblVersionCaption.Text")), {}),
            Field::info("date", caption(loc("lblDateCaption.Text")), {}),
            Field::info("architecture", caption(loc("lblArchitectureCaption.Text")), {}),
            Field::info("signed", caption(loc("lblSignedCaption.Text")), {}),
            Field::info("bootCritical", caption(loc("lblBootCriticalCaption.Text")), {}),
            Field::info("size", caption(loc("lblSizeCaption.Text")), {}),
            Field::info("imported", caption(loc("lblImportedCaption.Text")), {}),
            Field::info("id", caption(loc("lblIdCaption.Text")), {}),
            Field::info("inf", caption(loc("lblInfCaption.Text")), {}),
            Field::info("catalog", caption(loc("lblCatalogCaption.Text")), {}),
            Field::info("location", caption(loc("lblLocationCaption.Text")), {}),
        });
        general->addWidget(m_details);
        general->addStretch(1);
        if (!canEdit)
            m_name->setReadOnly();
        connect(m_name, &FieldsForm::changed, this, [this] { markDirty(m_generalDirty); });

        QVBoxLayout *drivers = addTab(loc("tpDrivers.Text"));
        m_driversIntro = makeLabel();
        drivers->addWidget(m_driversIntro);
        m_hardwareIds = new QTreeWidget;
        m_hardwareIds->setHeaderLabels({loc("colHardwareId.Text"), loc("colHardwareDescription.Text")});
        m_hardwareIds->setRootIsDecorated(false);
        m_hardwareIds->setUniformRowHeights(true);
        drivers->addWidget(m_hardwareIds, 1);

        QVBoxLayout *groups = addTab(loc("tpGroups.Text"));
        m_groupsIntro = makeLabel(loc("lblGroupsIntro.Text"));
        groups->addWidget(m_groupsIntro);
        m_groupList = new QTreeWidget;
        m_groupList->setHeaderLabels({loc("colGroup.Text"), loc("colGroupDescription.Text")});
        m_groupList->setRootIsDecorated(false);
        m_groupList->setSelectionMode(QAbstractItemView::ExtendedSelection);
        groups->addWidget(m_groupList, 1);
        auto *row = new QHBoxLayout;
        m_candidates = new QComboBox;
        m_add = new QPushButton(Theme::icon(u"list-add"_s), loc("btnAddGroup.Text"));
        m_remove = new QPushButton(Theme::icon(u"list-remove"_s), loc("btnRemoveGroup.Text"));
        row->addWidget(m_candidates, 1);
        for (QPushButton *button : {m_add, m_remove}) {
            button->setAutoDefault(false);
            row->addWidget(button);
        }
        groups->addLayout(row);
        clickOnDelete(m_groupList, m_remove);
        connect(m_groupList, &QTreeWidget::itemSelectionChanged, this, [this] { updateGroupButtons(); });
        connect(m_add, &QPushButton::clicked, this, [this] {
            m_groups << m_candidates->currentText();
            showGroups();
            markDirty(m_groupsDirty);
        });
        connect(m_remove, &QPushButton::clicked, this, [this] {
            const QList<QTreeWidgetItem *> selected = m_groupList->selectedItems();
            for (const QTreeWidgetItem *item : selected)
                m_groups.removeAll(item->text(0));
            showGroups();
            markDirty(m_groupsDirty);
        });
        addSettingsTab(loc("tpAllSettings.Text"), loc("btnCopyJson.Text"));
        showPackage(package);
        QTimer::singleShot(0, this, [this] { spawn(loadGroups()); });
    }

protected:
    bool isDirty() const override { return m_generalDirty || m_groupsDirty; }

    Task<> save() override
    {
        // Several requests: after the first one something has changed, whatever becomes of the others.
        if (m_generalDirty) {
            const QString name = m_name->text("name");
            if (name.isEmpty())
                throw AppError(loc("EnterNameDriverPackage.Message"));
            Json changes;
            if (name != str(m_package, "displayName"))
                changes.insert(u"displayName"_s, name);
            if (m_name->isChecked("enabled") != flag(m_package, "enabled"))
                changes.insert(u"enabled"_s, m_name->isChecked("enabled"));
            if (!changes.isEmpty())
                co_await m_api.patch(path(), changes);
            m_savedPartly = true;
        }
        if (m_groupsDirty) {
            const QStringList before = strs(m_package, "groups");
            const QStringList after = m_groups;
            const Json ids = packageIds({str(m_package, "id")});
            for (const QString &group : after) {
                if (!before.contains(group, Qt::CaseInsensitive))
                    co_await m_api.post(groupPath(group, u"/packages"_s), ids);
                m_savedPartly = true;
            }
            for (const QString &group : before) {
                if (!after.contains(group, Qt::CaseInsensitive))
                    co_await m_api.post(groupPath(group, u"/packages/remove"_s), ids);
                m_savedPartly = true;
            }
        }
        showPackage(co_await m_api.getObject(path()));
    }

private:
    QString path() const { return "api/drivers/"_L1 + Api::seg(str(m_package, "id")); }

    void markDirty(bool &what)
    {
        if (m_filling)
            return;
        what = true;
        updateApply();
    }

    Task<> loadGroups()
    {
        try {
            m_allGroups = co_await m_api.getList(u"api/driver-groups"_s);
            showGroups();
        } catch (const std::exception &e) {
            m_groupsIntro->setText(loc.f("DriverGroupsCouldNotRead.Message", describeError(e)));
            setLabelColor(m_groupsIntro, Theme::bad());
        }
    }

    void showPackage(const Json &package)
    {
        m_package = package;
        const QScopedValueRollback filling(m_filling, true);
        const auto yesNo = [&package](const char *key) { return loc(flag(package, key) ? "Yes.Label" : "No.Label"); };
        setWindowTitle(loc.f("Properties.Label", titleOf(package)));
        m_name->setValue("name", str(package, "displayName"));
        m_name->setValue("enabled", flag(package, "enabled"));
        const qint64 size = num(package, "sizeBytes");
        const QString folder = str(package, "folderName");
        m_details->setValue("provider", str(package, "provider"));
        m_details->setValue("class", str(package, "className"));
        m_details->setValue("classGuid", str(package, "classGuid"));
        m_details->setValue("version", str(package, "version"));
        m_details->setValue("date", str(package, "driverDate"));
        m_details->setValue("architecture", str(package, "architecture"));
        m_details->setValue("signed", yesNo("signed"));
        m_details->setValue("bootCritical", yesNo("bootCritical"));
        m_details->setValue("size", loc.f("Bytes.Label", formatBytes(size), size));
        m_details->setValue("imported", formatLongDate(when(package, "importedUtc")));
        m_details->setValue("id", str(package, "id"));
        m_details->setValue("inf", folder.isEmpty() ? str(package, "infName") : folder + u'\\' + str(package, "infName"));
        m_details->setValue("catalog", str(package, "catalogFile"));
        m_details->setValue("location", str(package, "uncPath"));

        const JsonList ids = list(package, "hardwareIds");
        m_driversIntro->setText(loc.f("HardwareIDsPackageInstallsDrivers.Message", int(ids.size())));
        m_hardwareIds->clear();
        QList<QTreeWidgetItem *> rows;
        for (const Json &id : ids)
            rows << new QTreeWidgetItem({str(id, "hardwareId"), str(id, "description")});
        m_hardwareIds->addTopLevelItems(rows);
        m_hardwareIds->resizeColumnToContents(0);

        m_groups = strs(package, "groups");
        showGroups();
        showSettings(package);
        m_generalDirty = false;
        m_groupsDirty = false;
        updateApply();
    }

    void showGroups()
    {
        m_groupList->clear();
        for (const QString &name : std::as_const(m_groups)) {
            QString description;
            for (const Json &group : std::as_const(m_allGroups)) {
                if (sameText(str(group, "name"), name))
                    description = str(group, "description");
            }
            new QTreeWidgetItem(m_groupList, {name, description});
        }
        m_groupList->resizeColumnToContents(0);
        QStringList candidates;
        for (const Json &group : std::as_const(m_allGroups)) {
            if (!m_groups.contains(str(group, "name"), Qt::CaseInsensitive))
                candidates << str(group, "name");
        }
        candidates.sort(Qt::CaseInsensitive);
        m_candidates->clear();
        m_candidates->addItems(candidates);
        updateGroupButtons();
    }

    void updateGroupButtons()
    {
        const bool canAdd = canEdit() && m_candidates->count() > 0;
        m_candidates->setEnabled(canAdd);
        m_add->setEnabled(canAdd);
        m_remove->setEnabled(canEdit() && !m_groupList->selectedItems().isEmpty());
    }

    Api &m_api;
    Json m_package;
    JsonList m_allGroups;
    QStringList m_groups;
    bool m_filling = false;
    bool m_generalDirty = false;
    bool m_groupsDirty = false;
    FieldsForm *m_name;
    FieldsForm *m_details;
    QLabel *m_driversIntro;
    QTreeWidget *m_hardwareIds;
    QLabel *m_groupsIntro;
    QTreeWidget *m_groupList;
    QComboBox *m_candidates;
    QPushButton *m_add;
    QPushButton *m_remove;
};

class AddToGroupDialog : public AsyncDialog
{
    static constexpr Loc loc{"DriverAddToGroupDialog"};

public:
    AddToGroupDialog(Api &api, const JsonList &packages, const QStringList &groups, QWidget *parent)
        : AsyncDialog(packages.size() == 1 ? loc.f("AddGroup.Label", str(packages.first(), "displayName")) : loc.f("AddPackagesGroup.Label", int(packages.size())), parent)
        , m_api(api)
        , m_ids(idsOf(packages))
    {
        setMinimumWidth(420);
        Choices choices;
        for (const QString &group : groups)
            choices.append({group, group});
        m_form = new FieldsForm({Field::choice("group", loc("lblGroup.Text"), choices)});
        body()->addWidget(m_form);
        setSubmitButton(loc("btnOk.Text"), u"list-add"_s);
    }

protected:
    Task<> submit() override { co_await m_api.post(groupPath(m_form->text("group"), u"/packages"_s), packageIds(m_ids)); }

private:
    Api &m_api;
    QStringList m_ids;
    FieldsForm *m_form;
};

/// Picks packages for a group, and adds them when it has a server to do so.
class AddPackagesDialog : public AsyncDialog
{
    static constexpr Loc loc{"DriverGroupAddPackagesDialog"};

public:
    AddPackagesDialog(Api *api, const QString &group, const JsonList &packages, QWidget *parent)
        : AsyncDialog(loc.f("AddPackages.Label", group), parent)
        , m_api(api)
        , m_group(group)
        , m_list(new CheckList({loc("colPackage.Text"), loc("colClass.Text"), loc("colVersion.Text"), loc("colArchitecture.Text"), u"INF"_s}))
    {
        resize(720, 520);
        body()->addWidget(makeLabel(loc("lblPackages.Text")));
        for (const Json &package : packages)
            m_list->add(package, {titleOf(package), str(package, "className"), str(package, "version"), str(package, "architecture"), str(package, "infName")}, false);
        for (int i = 0; i < 4; ++i)
            m_list->resizeColumnToContents(i);
        m_list->setSortingEnabled(true);
        m_list->sortByColumn(0, Qt::AscendingOrder);
        body()->addWidget(m_list, 1);
        setSubmitButton(loc("btnOk.Text"), u"list-add"_s);
    }
    JsonList picked;

protected:
    Task<> submit() override
    {
        picked = m_list->checkedItems();
        if (picked.isEmpty())
            throw AppError(loc("TickPackagesAdd.Message"));
        if (m_api)
            co_await m_api->post(groupPath(m_group, u"/packages"_s), packageIds(idsOf(picked)));
    }

private:
    Api *m_api;
    QString m_group;
    CheckList *m_list;
};

class NewGroupDialog : public AsyncDialog
{
    static constexpr Loc loc{"DriverGroupEditDialog"};

public:
    NewGroupDialog(Api &api, QWidget *parent)
        : AsyncDialog(loc("Form.Text"), parent)
        , m_api(api)
        , m_form(new FieldsForm({Field::text("name", loc("lblName.Text")), Field::text("description", loc("lblDescription.Text")),
                                 Field::choice("applicability", loc("lblApplicability.Text"), applicabilityChoices(loc), u"Matching"_s), Field::check("enabled", loc("chkEnabled.Text"), true)}))
        , m_filters(driverFilterTable(loc))
    {
        resize(620, 520);
        body()->addWidget(m_form);
        body()->addWidget(makeLabel(loc("lblFilters.Text")));
        body()->addWidget(m_filters, 1);
        body()->addLayout(m_filters->buttonRow(loc("btnAddFilter.Text"), loc("btnRemoveFilter.Text")));
        setSubmitButton(loc("btnOk.Text"));
    }

protected:
    Task<> submit() override
    {
        Json request = m_form->toJson();
        request.insert(u"filters"_s, readDriverFilters(m_filters));
        co_await m_api.post(u"api/driver-groups"_s, request);
    }

private:
    Api &m_api;
    FieldsForm *m_form;
    RowsTable *m_filters;
};

class GroupProperties : public PropertiesDialog
{
    static constexpr Loc loc{"DriverGroupPropertiesDialog"};

public:
    GroupProperties(Api &api, const Json &group, bool canEdit, QWidget *parent)
        : PropertiesDialog({}, canEdit, parent)
        , m_api(api)
    {
        QVBoxLayout *general = addTab(loc("tpGeneral.Text"));
        m_name = new FieldsForm({Field::text("name", Loc("DriverGroupsPage")("colName.HeaderText")), Field::check("enabled", loc("chkEnabled.Text"))});
        addHeader(general, u"folder-development folder"_s, m_name);
        m_details = new FieldsForm({
            Field::text("description", caption(loc("lblDescriptionCaption.Text"))),
            Field::choice("applicability", caption(loc("lblApplicabilityCaption.Text")), applicabilityChoices(loc)),
            Field::info("packages", caption(loc("lblPackagesCaption.Text")), {}),
            Field::info("filters", caption(loc("lblFiltersCaption.Text")), {}),
            Field::info("created", caption(loc("lblCreatedCaption.Text")), {}),
            Field::info("id", caption(loc("lblIdCaption.Text")), {}),
        });
        general->addWidget(m_details);
        general->addStretch(1);

        QVBoxLayout *filters = addTab(loc("tpFilters.Text"));
        filters->addWidget(makeLabel(loc("lblFiltersIntro.Text")));
        m_filters = driverFilterTable(loc);
        filters->addWidget(m_filters, 1);
        filters->addLayout(m_filters->buttonRow(loc("btnAddFilter.Text"), loc("btnRemoveFilter.Text")));
        m_filters->setEditable(canEdit);

        QVBoxLayout *packages = addTab(loc("tpPackages.Text"));
        m_packagesIntro = makeLabel(loc("lblPackagesIntro.Text"));
        packages->addWidget(m_packagesIntro);
        m_packageList = new QTreeWidget;
        m_packageList->setHeaderLabels({loc("colPackage.Text"), loc("colClass.Text"), loc("colVersion.Text"), loc("colArchitecture.Text")});
        m_packageList->setRootIsDecorated(false);
        m_packageList->setSelectionMode(QAbstractItemView::ExtendedSelection);
        packages->addWidget(m_packageList, 1);
        auto *row = new QHBoxLayout;
        m_add = new QPushButton(Theme::icon(u"list-add"_s), loc("btnAddPackage.Text"));
        m_remove = new QPushButton(Theme::icon(u"list-remove"_s), loc("btnRemovePackage.Text"));
        for (QPushButton *button : {m_add, m_remove}) {
            button->setAutoDefault(false);
            row->addWidget(button);
        }
        row->addStretch(1);
        packages->addLayout(row);
        clickOnDelete(m_packageList, m_remove);
        addSettingsTab(loc("tpAllSettings.Text"), loc("btnCopyJson.Text"));

        if (!canEdit) {
            m_name->setReadOnly();
            m_details->setReadOnly();
        }
        for (FieldsForm *form : {m_name, m_details})
            connect(form, &FieldsForm::changed, this, [this] { markDirty(m_groupDirty); });
        connect(m_filters, &RowsTable::changed, this, [this] { markDirty(m_groupDirty); });
        connect(m_packageList, &QTreeWidget::itemSelectionChanged, this, [this] { updateButtons(); });
        connect(m_add, &QPushButton::clicked, this, [this] { runAction([this] { return pickPackages(); }); });
        connect(m_remove, &QPushButton::clicked, this, [this] {
            const QList<QTreeWidgetItem *> selected = m_packageList->selectedItems();
            for (const QTreeWidgetItem *item : selected) {
                const QString id = item->data(0, Qt::UserRole).toString();
                m_packages.removeIf([&id](const Json &p) { return str(p, "id") == id; });
            }
            showPackages();
            markDirty(m_packagesDirty);
        });
        showGroup(group);
        updateButtons();
        QTimer::singleShot(0, this, [this] { spawn(loadPackages()); });
    }
    QString name() const { return str(m_group, "name"); }

protected:
    bool isDirty() const override { return m_groupDirty || m_packagesDirty; }

    Task<> save() override
    {
        if (m_groupDirty) {
            const QString name = m_name->text("name");
            if (name.isEmpty())
                throw AppError(loc("EnterNameDriverGroup.Message"));
            const Json request{{u"name"_s, name},
                               {u"description"_s, m_details->value("description")},
                               {u"enabled"_s, m_name->isChecked("enabled")},
                               {u"applicability"_s, m_details->value("applicability")},
                               {u"filters"_s, readDriverFilters(m_filters)}};
            showGroup(co_await m_api.put(groupPath(this->name()), request));
            m_savedPartly = true;
        }
        if (!m_packagesDirty)
            co_return;
        const QStringList before = idsOf(m_savedPackages);
        const QStringList after = idsOf(m_packages);
        const auto without = [](QStringList ids, const QStringList &others) {
            const QSet<QString> known(others.begin(), others.end());
            ids.removeIf([&known](const QString &id) { return known.contains(id); });
            return ids;
        };
        const QStringList added = without(after, before);
        const QStringList removed = without(before, after);
        Json group = m_group;
        if (!added.isEmpty()) {
            group = co_await m_api.post(groupPath(name(), u"/packages"_s), packageIds(added));
            m_savedPartly = true;
        }
        if (!removed.isEmpty()) {
            group = co_await m_api.post(groupPath(name(), u"/packages/remove"_s), packageIds(removed));
            m_savedPartly = true;
        }
        showGroup(group);
        setPackages(co_await m_api.getList(groupPath(name(), u"/packages"_s)));
    }

private:
    void markDirty(bool &what)
    {
        if (m_filling)
            return;
        what = true;
        updateApply();
    }

    Task<> loadPackages()
    {
        try {
            setPackages(co_await m_api.getList(groupPath(name(), u"/packages"_s)));
        } catch (const std::exception &e) {
            m_packagesIntro->setText(loc.f("PackagesCouldNotRead.Message", describeError(e)));
            setLabelColor(m_packagesIntro, Theme::bad());
        }
    }

    Task<> pickPackages()
    {
        const JsonList all = co_await m_api.getList(u"api/drivers"_s);
        const QStringList listed = idsOf(m_packages);
        const QSet<QString> known(listed.begin(), listed.end());
        JsonList others = all;
        others.removeIf([&known](const Json &p) { return known.contains(str(p, "id")); });
        if (others.isEmpty())
            throw AppError(loc(all.isEmpty() ? "NoDriverPackages.Message" : "EveryPackageInGroup.Message"));
        AddPackagesDialog dialog(nullptr, name(), others, this);
        if (dialog.exec() != QDialog::Accepted)
            co_return;
        m_packages << dialog.picked;
        showPackages();
        markDirty(m_packagesDirty);
    }

    void showGroup(const Json &group)
    {
        m_group = group;
        const QScopedValueRollback filling(m_filling, true);
        setWindowTitle(loc.f("Properties.Label", str(group, "name")));
        const JsonList filters = list(group, "filters");
        m_name->setValue("name", str(group, "name"));
        m_name->setValue("enabled", flag(group, "enabled"));
        m_details->setValue("description", str(group, "description"));
        m_details->setValue("applicability", str(group, "applicability"));
        m_details->setValue("packages", num(group, "packageCount"));
        m_details->setValue("filters", filters.size());
        m_details->setValue("created", formatLongDate(when(group, "createdUtc")));
        m_details->setValue("id", str(group, "id"));
        showDriverFilters(m_filters, filters);
        showSettings(group);
        m_groupDirty = false;
        updateApply();
    }

    void setPackages(const JsonList &packages)
    {
        m_savedPackages = packages;
        m_packages = packages;
        m_packagesLoaded = true;
        m_packagesDirty = false;
        showPackages();
        updateApply();
    }

    void showPackages()
    {
        m_packagesIntro->setText(loc.f("PackagesInGroup.Message", int(m_packages.size())));
        m_packageList->clear();
        for (const Json &package : std::as_const(m_packages)) {
            auto *item = new QTreeWidgetItem(m_packageList, {titleOf(package), str(package, "className"), str(package, "version"), str(package, "architecture")});
            item->setData(0, Qt::UserRole, str(package, "id"));
        }
        m_packageList->sortItems(0, Qt::AscendingOrder);
        for (int i = 0; i < 3; ++i)
            m_packageList->resizeColumnToContents(i);
        updateButtons();
    }

    void updateButtons()
    {
        m_add->setEnabled(canEdit() && m_packagesLoaded);
        m_remove->setEnabled(canEdit() && !m_packageList->selectedItems().isEmpty());
    }

    Api &m_api;
    Json m_group;
    JsonList m_savedPackages;
    JsonList m_packages;
    bool m_packagesLoaded = false;
    bool m_filling = false;
    bool m_groupDirty = false;
    bool m_packagesDirty = false;
    FieldsForm *m_name;
    FieldsForm *m_details;
    RowsTable *m_filters;
    QLabel *m_packagesIntro;
    QTreeWidget *m_packageList;
    QPushButton *m_add;
    QPushButton *m_remove;
};
}

bool showDriverProperties(QWidget *parent, Api &api, const Json &package, bool isAdmin)
{
    return PackageProperties(api, package, isAdmin, parent).run();
}

bool addDriversToGroup(QWidget *parent, Api &api, const JsonList &packages, const QStringList &groups)
{
    return AddToGroupDialog(api, packages, groups, parent).exec() == QDialog::Accepted;
}

bool createDriverGroup(QWidget *parent, Api &api)
{
    return NewGroupDialog(api, parent).exec() == QDialog::Accepted;
}

bool showDriverGroupProperties(QWidget *parent, Api &api, const Json &group, bool isAdmin, QString *newName)
{
    GroupProperties dialog(api, group, isAdmin, parent);
    const bool saved = dialog.run();
    *newName = dialog.name();
    return saved;
}

bool addPackagesToGroup(QWidget *parent, Api &api, const QString &group, const JsonList &packages)
{
    return AddPackagesDialog(&api, group, packages, parent).exec() == QDialog::Accepted;
}

namespace
{
/// Deletes driver groups, and their packages when the user asks for it.
class DeleteDriverGroupsDialog : public BatchDialog
{
    static constexpr Loc loc{"DriverGroupsPage"};
    static constexpr Loc own{"LinuxDrivers"};

public:
    DeleteDriverGroupsDialog(Api &api, const QString &question, const JsonList &groups, const JsonList &packages, QWidget *parent)
        : BatchDialog(loc(groups.size() == 1 ? "DeleteDriverGroup.Label" : "DeleteDriverGroups.Label"), groups, parent)
        , m_api(api)
        , m_packages(packages)
        , m_withPackages(new QCheckBox)
        , m_note(makeLabel())
    {
        QVBoxLayout *texts = addWarning(question);
        texts->addWidget(m_withPackages);
        texts->addWidget(m_note);
        texts->addStretch(1);

        int shared = 0;
        QStringList others; // groups that stay and would lose packages
        for (const Json &package : packages) {
            bool isShared = false;
            const QStringList in = strs(package, "groups");
            for (const QString &name : in) {
                if (std::any_of(groups.begin(), groups.end(), [&name](const Json &g) { return sameText(str(g, "name"), name); }))
                    continue;
                isShared = true;
                if (!others.contains(name))
                    others << name;
            }
            shared += isShared ? 1 : 0;
        }
        if (others.size() > 4)
            others = others.first(4) << u"\u2026"_s;
        if (shared > 0)
            m_warning = own.f("SharedPackages.Message", shared, others.join(", "_L1));
        m_kept = loc(groups.size() == 1 ? "PackagesAreKept.Message" : "TheirPackagesAreKept.Message");
        m_withPackages->setText(own.f(groups.size() == 1 ? "AlsoPackages.One" : "AlsoPackages.Many", int(packages.size())));
        m_withPackages->setEnabled(!packages.isEmpty());
        connect(m_withPackages, &QCheckBox::toggled, this, &DeleteDriverGroupsDialog::showNote);
        showNote(false);
        setDeleteButton(loc("btnDelete.Text"));
    }

protected:
    Task<> submit() override
    {
        // The packages first: when one of them stays, so do the groups, and this can be done again.
        if (m_withPackages->isChecked()) {
            m_withPackages->setEnabled(false);
            const JsonList all = std::exchange(m_packages, {});
            QStringList problems;
            for (const Json &package : all) {
                const QString problem = co_await removePackage(str(package, "id"));
                if (problem.isEmpty())
                    continue;
                m_packages << package;
                problems << str(package, "displayName") + ": "_L1 + problem;
            }
            if (!problems.isEmpty())
                throw AppError(problems.join(u'\n'));
        }
        const auto work = [this](Json group) -> Task<> { co_await m_api.remove("api/driver-groups/"_L1 + Api::seg(str(group, "name"))); };
        co_await runAll(work, [](const Json &g) { return str(g, "name") + ": "_L1; });
    }

private:
    /// Gives what went wrong. A package that is gone already is no problem.
    Task<QString> removePackage(QString id)
    {
        try {
            co_await m_api.remove("api/drivers/"_L1 + Api::seg(id));
        } catch (const ApiError &e) {
            if (e.status() != 404)
                co_return describeError(e);
        }
        setChanged();
        co_return QString();
    }

    void showNote(bool withPackages)
    {
        setLabelColor(m_note, withPackages ? Theme::warn() : Theme::muted());
        m_note->setText(withPackages ? m_warning : m_kept);
        layout()->activate();
        resize(width(), std::max(height(), layout()->totalHeightForWidth(width())));
    }

    Api &m_api;
    JsonList m_packages;
    QCheckBox *m_withPackages;
    QLabel *m_note;
    QString m_warning;
    QString m_kept;
};
}

BatchResult deleteDriverGroups(QWidget *parent, Api &api, const QString &question, const JsonList &groups, const JsonList &packages)
{
    return DeleteDriverGroupsDialog(api, question, groups, packages, parent).run();
}
