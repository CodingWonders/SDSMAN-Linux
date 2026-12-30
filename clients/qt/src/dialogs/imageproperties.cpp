#include "common.h"

#include <QCheckBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QTimer>
#include <QTreeWidget>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("ImagePropertiesDialog");

/// Permissions of a user or group. The ranks are 0 for none up to 3 for full control.
struct Identity {
    QString name;
    int allow = 0;
    int deny = 0;
    int inheritedAllow = 0;
    int inheritedDeny = 0;
};

class ImageProperties : public PropertiesDialog
{
public:
    ImageProperties(Api &api, const Json &image, bool canEdit, QWidget *parent)
        : PropertiesDialog({}, canEdit, parent)
        , m_api(api)
    {
        createGeneralTab();
        createFiltersTab();
        createPermissionsTab();
        addSettingsTab(loc("tpAllSettings.Text"), loc("btnCopyJson.Text"));
        showImage(image);
        if (has(image, "filters"))
            showFilters(list(image, "filters"));
        updateFilterButtons();
        showPermissions();
        QTimer::singleShot(0, this, [this] { spawn(loadRest()); });
    }

protected:
    bool isDirty() const override { return m_generalDirty || m_unattendDirty || m_filtersDirty || m_aclDirty; }

    Task<> save() override
    {
        const bool imageChanged = m_generalDirty || m_unattendDirty || m_filtersDirty;
        if (m_generalDirty) {
            const QString name = m_name->text("name");
            if (name.isEmpty())
                throw AppError(loc("EnterNameImage.Message"));
            const QJsonValue priority = m_general->value("priority");
            if (priority.isNull())
                throw AppError(loc("PriorityEnterWholeNumber.Message"));
            co_await m_api.patch(path(), Json{{u"name"_s, name}, {u"description"_s, m_general->text("description")}, {u"priority"_s, priority}});
            m_generalDirty = false;
            m_savedPartly = true;
        }
        if (m_unattendDirty) {
            const bool stored = flag(m_image, "hasUnattend");
            if (!m_unattend->isUsed()) {
                if (stored)
                    co_await m_api.setXml(path(u"/unattend"_s), {});
            } else if (!m_unattend->xml().isEmpty()) {
                co_await m_api.setXml(path(u"/unattend"_s), m_unattend->xml());
            } else if (!stored) {
                throw AppError(loc("SelectUnattendFileImageInstalls.Message"));
            }
            m_unattendDirty = false;
            m_savedPartly = true;
        }
        if (m_filtersDirty) {
            showFilters(toList(co_await m_api.putArray(path(u"/filters"_s), toArray(m_filters))));
            m_filtersDirty = false;
            m_savedPartly = true;
        }
        if (m_aclDirty) {
            readAcl(co_await m_api.put(path(u"/acl"_s), buildAcl()));
            m_savedPartly = true;
        }
        if (!imageChanged)
            co_return;
        const JsonList images = co_await m_api.getList(u"api/images"_s + Api::query({{"group", str(m_image, "groupName")}}));
        for (const Json &image : images) {
            if (num(image, "id") == num(m_image, "id"))
                showImage(image);
        }
    }

private:
    QString path(const QString &rest = {}) const { return "api/images/"_L1 + str(m_image, "id") + rest; }

    void createGeneralTab()
    {
        QVBoxLayout *layout = addTab(loc("tpGeneral.Text"));
        m_name = new FieldsForm({Field::text("name", loc("colIdentity.Text"))});
        addHeader(layout, u"media-optical drive-optical"_s, m_name);
        m_general = new FieldsForm({
            Field::info("type", caption(loc("lblImageTypeCaption.Text")), loc("lblImageType.Text")),
            Field::info("state", caption(loc("lblStateCaption.Text")), {}),
            Field::info("architecture", caption(loc("lblArchitectureCaption.Text")), {}),
            Field::text("description", caption(loc("lblDescriptionCaption.Text"))),
            Field::number("priority", caption(loc("lblPriorityCaption.Text"))),
            Field::info("group", caption(loc("lblGroupCaption.Text")), {}),
            Field::info("format", caption(loc("lblFormatCaption.Text")), u"Res.RWM"_s),
            Field::info("file", caption(loc("lblFileNameCaption.Text")), {}),
            Field::info("size", caption(loc("lblSizeCaption.Text")), {}),
            Field::info("created", caption(loc("lblCreatedCaption.Text")), {}),
            Field::info("modified", caption(loc("lblModifiedCaption.Text")), {}),
            Field::info("hal", caption(loc("lblHalCaption.Text")), {}),
        });
        layout->addWidget(m_general);
        m_unattend = new UnattendOption(loc, loc("SelectUnattendFile.Label"), canEdit(), [this](const QString &text) { showError(text); });
        layout->addWidget(m_unattend);
        layout->addStretch(1);
        if (!canEdit()) {
            m_name->setReadOnly();
            m_general->setReadOnly();
        }
        for (FieldsForm *form : {m_name, m_general})
            connect(form, &FieldsForm::changed, this, [this] { markDirty(m_generalDirty); });
        connect(m_unattend, &UnattendOption::changed, this, [this] { markDirty(m_unattendDirty); });
        acceptFileDrops(tabs()->widget(0), {u".xml"_s}, [this](const QString &file) { m_unattend->load(file); }, [this] { return canEdit(); });
    }

    void createFiltersTab()
    {
        QVBoxLayout *layout = addTab(loc("tpFilters.Text"));
        layout->addWidget(makeLabel(loc("lblFiltersIntro.Text")));
        m_filterList = new QTreeWidget;
        m_filterList->setHeaderLabels({loc("colFilterType.Text"), loc("colFilterOperator.Text"), loc("colFilterValue.Text")});
        m_filterList->setRootIsDecorated(false);
        layout->addWidget(m_filterList, 1);
        auto *row = new QHBoxLayout;
        m_addFilter = new QPushButton(Theme::icon(u"list-add"_s), loc("btnAddFilter.Text"));
        m_editFilter = new QPushButton(Theme::icon(u"document-edit"_s), loc(canEdit() ? "btnEditFilter.Text" : "View.Message"));
        m_removeFilter = new QPushButton(Theme::icon(u"list-remove"_s), loc("btnRemoveFilter.Text"));
        for (QPushButton *button : {m_addFilter, m_editFilter, m_removeFilter}) {
            button->setAutoDefault(false);
            row->addWidget(button);
        }
        row->addStretch(1);
        layout->addLayout(row);
        connect(m_filterList, &QTreeWidget::itemSelectionChanged, this, &ImageProperties::updateFilterButtons);
        connect(m_filterList, &QTreeWidget::itemDoubleClicked, this, &ImageProperties::editFilter);
        connect(m_editFilter, &QPushButton::clicked, this, &ImageProperties::editFilter);
        connect(m_addFilter, &QPushButton::clicked, this, [this] {
            Json filter;
            if (!editImageFilter(this, true, &filter))
                return;
            m_filters << filter;
            listFilters(int(m_filters.size()) - 1);
            markDirty(m_filtersDirty);
        });
        connect(m_removeFilter, &QPushButton::clicked, this, [this] {
            const int row = selectedFilter();
            if (row < 0)
                return;
            m_filters.removeAt(row);
            listFilters(std::min(row, int(m_filters.size()) - 1));
            markDirty(m_filtersDirty);
        });
    }

    void createPermissionsTab()
    {
        QVBoxLayout *layout = addTab(loc("tpPermissions.Text"));
        auto *title = new QLabel(loc("lblIdentities.Text"));
        layout->addWidget(title);
        m_identityList = new QListWidget;
        title->setBuddy(m_identityList);
        layout->addWidget(m_identityList, 1);
        auto *row = new QHBoxLayout;
        m_newIdentity = new QLineEdit;
        m_newIdentity->setPlaceholderText(loc("DOMAINUserGroup.Label"));
        m_addIdentity = new QPushButton(Theme::icon(u"list-add"_s), loc("btnAddIdentity.Text"));
        m_removeIdentity = new QPushButton(Theme::icon(u"list-remove"_s), loc("btnRemoveIdentity.Text"));
        row->addWidget(m_newIdentity, 1);
        for (QPushButton *button : {m_addIdentity, m_removeIdentity}) {
            button->setAutoDefault(false);
            row->addWidget(button);
        }
        layout->addLayout(row);
        m_permissionsFor = makeLabel();
        layout->addWidget(m_permissionsFor);
        m_permissions = new QTreeWidget;
        m_permissions->setHeaderLabels({loc("colPermission.HeaderText"), loc("colAllow.HeaderText"), loc("colDeny.HeaderText")});
        m_permissions->setRootIsDecorated(false);
        m_permissions->setSelectionMode(QAbstractItemView::NoSelection);
        m_permissions->header()->setStretchLastSection(false);
        m_permissions->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int i = 2; i >= 0; --i)
            new QTreeWidgetItem(m_permissions, {describe("Access", Values::AclAccess.at(i))});
        m_permissions->setMaximumHeight(m_permissions->fontMetrics().lineSpacing() * 7);
        layout->addWidget(m_permissions);
        m_inherit = new QCheckBox(loc("chkInherit.Text"));
        layout->addWidget(m_inherit);
        m_permissionStatus = makeLabel(loc("lblPermissionsStatus.Text"), true);
        layout->addWidget(m_permissionStatus);

        connect(m_identityList, &QListWidget::currentRowChanged, this, [this] { showPermissions(); });
        connect(m_addIdentity, &QPushButton::clicked, this, &ImageProperties::addIdentity);
        connect(m_newIdentity, &QLineEdit::returnPressed, this, &ImageProperties::addIdentity);
        connect(m_removeIdentity, &QPushButton::clicked, this, &ImageProperties::removeIdentity);
        connect(m_permissions, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) { togglePermission(3 - m_permissions->indexOfTopLevelItem(item), column == 1); });
        connect(m_inherit, &QCheckBox::toggled, this, [this] { markDirty(m_aclDirty); });
    }

    void showError(const QString &text)
    {
        if (text.isEmpty())
            messages()->clear();
        else
            messages()->showMessage(text, MessageBar::Error);
    }

    void markDirty(bool &what)
    {
        if (m_filling)
            return;
        what = true;
        updateApply();
    }

    Task<> loadRest()
    {
        if (!has(m_image, "filters")) {
            try {
                showFilters(co_await m_api.getList(path(u"/filters"_s)));
            } catch (const std::exception &e) {
                showError(loc.f("FiltersCouldNotRead.Message", describeError(e)));
            }
        }
        try {
            readAcl(co_await m_api.getObject(path(u"/acl"_s)));
        } catch (const std::exception &e) {
            m_permissionStatus->setText(loc.f("PermissionsCouldNotRead.Message", describeError(e)));
        }
    }

    void showImage(const Json &image)
    {
        m_image = image;
        const QScopedValueRollback filling(m_filling, true);
        setWindowTitle(loc.f("Properties.Label", str(image, "name")));
        const QString status = str(image, "status");
        QString state = loc(flag(image, "enabled") ? "Online.Label" : "Offline.Label");
        if (!status.isEmpty() && status != "Ready"_L1)
            state += u" (%1)"_s.arg(describe("ImageStatus", status));
        const qint64 size = num(image, "totalBytes");
        m_name->setValue("name", str(image, "name"));
        m_general->setValue("state", state);
        m_general->setValue("architecture", str(image, "architecture"));
        m_general->setValue("description", str(image, "description"));
        m_general->setValue("priority", num(image, "priority"));
        m_general->setValue("group", str(image, "groupName"));
        m_general->setValue("file", str(image, "fileName"));
        m_general->setValue("size", loc.f("MBBytes.Label", size / 1048576, size));
        m_general->setValue("created", formatLongDate(when(image, "createdUtc")));
        m_general->setValue("modified", formatLongDate(when(image, "modifiedUtc")));
        m_general->setValue("hal", str(image, "hal"));
        m_unattend->show(flag(image, "hasUnattend"), str(image, "unattendUnc"));
        showSettings(image);
        m_generalDirty = false;
        m_unattendDirty = false;
        updateApply();
    }

    void showFilters(const JsonList &filters)
    {
        m_filters = filters;
        m_filtersLoaded = true;
        listFilters(-1);
    }

    void listFilters(int current)
    {
        m_filterList->clear();
        for (const Json &filter : std::as_const(m_filters))
            new QTreeWidgetItem(m_filterList, {describe("FilterType", str(filter, "type")), describe("FilterOperator", str(filter, "policy")), strs(filter, "values").join("; "_L1)});
        m_filterList->resizeColumnToContents(0);
        if (current >= 0)
            m_filterList->setCurrentItem(m_filterList->topLevelItem(current));
        updateFilterButtons();
    }

    int selectedFilter() const
    {
        const QList<QTreeWidgetItem *> selected = m_filterList->selectedItems();
        return selected.isEmpty() ? -1 : m_filterList->indexOfTopLevelItem(selected.first());
    }

    void updateFilterButtons()
    {
        const bool selected = selectedFilter() >= 0;
        m_addFilter->setEnabled(canEdit() && m_filtersLoaded);
        m_editFilter->setEnabled(selected);
        m_removeFilter->setEnabled(canEdit() && selected);
    }

    void editFilter()
    {
        const int row = selectedFilter();
        if (row < 0)
            return;
        Json filter = m_filters.at(row);
        if (!editImageFilter(this, canEdit(), &filter) || !canEdit())
            return;
        m_filters[row] = filter;
        listFilters(row);
        markDirty(m_filtersDirty);
    }

    static int rank(const QString &access) { return int(Values::AclAccess.indexOf(access, 0, Qt::CaseInsensitive)) + 1; }

    void readAcl(const Json &acl)
    {
        m_identities.clear();
        const JsonList entries = list(acl, "entries");
        for (const Json &entry : entries) {
            const QString name = str(entry, "identity");
            auto it = std::find_if(m_identities.begin(), m_identities.end(), [&name](const Identity &i) { return sameText(i.name, name); });
            if (it == m_identities.end())
                it = m_identities.insert(m_identities.end(), Identity{name});
            const bool allow = flag(entry, "allow");
            int &value = flag(entry, "inherited") ? (allow ? it->inheritedAllow : it->inheritedDeny) : (allow ? it->allow : it->deny);
            value = std::max(value, rank(str(entry, "access")));
        }
        {
            const QScopedValueRollback filling(m_filling, true);
            m_inherit->setChecked(flag(acl, "inheritFromParent"));
            m_identityList->clear();
            for (const Identity &identity : std::as_const(m_identities))
                m_identityList->addItem(identity.name);
            m_identityList->setCurrentRow(m_identities.isEmpty() ? -1 : 0);
        }
        m_aclLoaded = true;
        m_aclDirty = false;
        m_permissionStatus->clear();
        showPermissions();
        updateApply();
    }

    Json buildAcl() const
    {
        QJsonArray entries;
        for (const Identity &identity : m_identities) {
            if (identity.allow > 0)
                entries.append(Json{{u"identity"_s, identity.name}, {u"access"_s, Values::AclAccess.at(identity.allow - 1)}, {u"allow"_s, true}});
            if (identity.deny > 0)
                entries.append(Json{{u"identity"_s, identity.name}, {u"access"_s, Values::AclAccess.at(identity.deny - 1)}, {u"allow"_s, false}});
        }
        return Json{{u"inheritFromParent"_s, m_inherit->isChecked()}, {u"entries"_s, entries}};
    }

    Identity *current()
    {
        const int row = m_identityList->currentRow();
        return row >= 0 && row < m_identities.size() ? &m_identities[row] : nullptr;
    }

    void showPermissions()
    {
        const Identity *identity = current();
        const bool editable = canEdit() && m_aclLoaded;
        m_permissionsFor->setText(identity ? loc.f("Permissions.Label", identity->name) : loc("lblPermissionsFor.Text"));
        const QSignalBlocker blocker(m_permissions);
        for (int i = 0; i < 3; ++i) {
            QTreeWidgetItem *item = m_permissions->topLevelItem(i);
            const int rank = 3 - i;
            item->setCheckState(1, identity && std::max(identity->allow, identity->inheritedAllow) >= rank ? Qt::Checked : Qt::Unchecked);
            item->setCheckState(2, identity && std::max(identity->deny, identity->inheritedDeny) >= rank ? Qt::Checked : Qt::Unchecked);
            item->setFlags(editable && identity ? Qt::ItemIsEnabled | Qt::ItemIsUserCheckable : Qt::NoItemFlags);
        }
        m_newIdentity->setEnabled(editable);
        m_addIdentity->setEnabled(editable);
        m_removeIdentity->setEnabled(editable && identity);
        m_inherit->setEnabled(editable);
    }

    void togglePermission(int rank, bool allow)
    {
        Identity *identity = current();
        if (!identity)
            return;
        int &value = allow ? identity->allow : identity->deny;
        const int inherited = allow ? identity->inheritedAllow : identity->inheritedDeny;
        m_permissionStatus->clear();
        if (value >= rank) {
            value = rank - 1;
        } else if (inherited >= rank) {
            m_permissionStatus->setText(loc("PermissionInheritedImageGroupClear.Message"));
            showPermissions();
            return;
        } else {
            value = rank;
            (allow ? identity->deny : identity->allow) = 0;
        }
        markDirty(m_aclDirty);
        showPermissions();
    }

    void addIdentity()
    {
        const QString name = m_newIdentity->text().trimmed();
        if (name.isEmpty()) {
            m_newIdentity->setFocus();
            return;
        }
        auto it = std::find_if(m_identities.begin(), m_identities.end(), [&name](const Identity &i) { return sameText(i.name, name); });
        const int row = int(it - m_identities.begin());
        if (it == m_identities.end()) {
            m_identities.append(Identity{name, 1});
            m_identityList->addItem(name);
            markDirty(m_aclDirty);
        }
        m_identityList->setCurrentRow(row);
        m_newIdentity->clear();
        showPermissions();
    }

    void removeIdentity()
    {
        Identity *identity = current();
        if (!identity)
            return;
        m_permissionStatus->clear();
        if (identity->inheritedAllow > 0 || identity->inheritedDeny > 0) {
            identity->allow = 0;
            identity->deny = 0;
            m_permissionStatus->setText(loc.f("KeepsPermissionsInheritsImageGroup.Message", identity->name));
        } else {
            const int row = m_identityList->currentRow();
            m_identities.removeAt(row);
            delete m_identityList->takeItem(row);
        }
        markDirty(m_aclDirty);
        showPermissions();
    }

    Api &m_api;
    Json m_image;
    bool m_filling = false;
    bool m_generalDirty = false;
    bool m_unattendDirty = false;
    bool m_filtersDirty = false;
    bool m_aclDirty = false;
    bool m_filtersLoaded = false;
    bool m_aclLoaded = false;
    FieldsForm *m_name;
    FieldsForm *m_general;
    UnattendOption *m_unattend;
    JsonList m_filters;
    QTreeWidget *m_filterList;
    QPushButton *m_addFilter;
    QPushButton *m_editFilter;
    QPushButton *m_removeFilter;
    QList<Identity> m_identities;
    QListWidget *m_identityList;
    QLineEdit *m_newIdentity;
    QPushButton *m_addIdentity;
    QPushButton *m_removeIdentity;
    QLabel *m_permissionsFor;
    QTreeWidget *m_permissions;
    QCheckBox *m_inherit;
    QLabel *m_permissionStatus;
};
}

bool showImageProperties(QWidget *parent, Api &api, const Json &image, bool isAdmin)
{
    return ImageProperties(api, image, isAdmin, parent).run();
}
