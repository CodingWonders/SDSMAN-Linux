#include "common.h"

#include "ui/sourcepicker.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace
{
QString groupPath(const Json &group)
{
    return "api/image-groups/"_L1 + Api::seg(str(group, "name"));
}

QString imagePath(const Json &image, const QString &rest = {})
{
    return "api/images/"_L1 + str(image, "id") + rest;
}

QStringList names(const JsonList &items)
{
    QStringList result;
    for (const Json &item : items)
        result << str(item, "name");
    return result;
}

class GroupDialog : public AsyncDialog
{
    static constexpr Loc loc{"ImageGroupEditDialog"};

public:
    GroupDialog(Api &api, const Json &group, QWidget *parent)
        : AsyncDialog(group.isEmpty() ? loc("Form.Text") : loc.f("Edit.Label", str(group, "name")), parent)
        , m_api(api)
        , m_group(group)
        , m_form(new FieldsForm({Field::text("name", loc(group.isEmpty() ? "lblName.Text" : "NameRenamesFolder.Label"), str(group, "name")),
                                 Field::text("description", loc("lblDescription.Text"), str(group, "description"))}))
    {
        setMinimumWidth(460);
        body()->addWidget(m_form);
        setSubmitButton(loc(group.isEmpty() ? "btnOk.Text" : "Save.Label"));
    }

protected:
    Task<> submit() override
    {
        if (m_group.isEmpty()) {
            co_await m_api.post(u"api/image-groups"_s, m_form->toJson());
            co_return;
        }
        const QString name = m_form->text("name");
        co_await m_api.patch(groupPath(m_group), Json{{u"name"_s, name == str(m_group, "name") ? QJsonValue(QJsonValue::Null) : orNull(name)},
                                                      {u"description"_s, m_form->text("description")}});
    }

private:
    Api &m_api;
    Json m_group;
    FieldsForm *m_form;
};

class DeleteGroupsDialog : public BatchDialog
{
    static constexpr Loc loc{"ImageGroupDeleteDialog"};

public:
    DeleteGroupsDialog(Api &api, const JsonList &groups, QWidget *parent)
        : BatchDialog(groups.size() == 1 ? loc.f("Delete.Label", str(groups.first(), "name")) : loc.f("DeleteImageGroups.Label", int(groups.size())), groups, parent)
        , m_api(api)
        , m_images(new QCheckBox)
    {
        qint64 images = 0;
        for (const Json &group : groups)
            images += num(group, "imageCount");
        const bool one = groups.size() == 1;
        QVBoxLayout *texts = addWarning(one ? loc.f("DeleteImageGroupFolder.Message", str(groups.first(), "name")) : loc.f("DeleteTheseImageGroupsTheir.Message", names(groups).join(", "_L1)));
        m_images->setText(loc.f(one ? "AlsoDeleteImageSContains.Message" : "AlsoDeleteImageSThey.Message", images));
        texts->addWidget(m_images);
        texts->addStretch(1);
        setDeleteButton(loc("btnOk.Text"));
    }

protected:
    Task<> submit() override
    {
        const bool force = m_images->isChecked();
        const auto work = [this, force](Json group) -> Task<> { co_await m_api.remove(groupPath(group) + Api::query({{"force", force ? u"true"_s : QString()}})); };
        co_await runAll(work, [](const Json &g) { return str(g, "name") + ": "_L1; });
    }

private:
    Api &m_api;
    QCheckBox *m_images;
};

class ExportDialog : public AsyncDialog
{
    static constexpr Loc loc{"ImageExportDialog"};

public:
    ExportDialog(Api &api, const Json &image, QWidget *parent)
        : AsyncDialog(loc.f("Export.Label", str(image, "name")), parent)
        , m_api(api)
        , m_image(image)
        , m_download(new QRadioButton(loc("rbDownload.Text")))
        , m_server(new QRadioButton(loc("rbServer.Text")))
        , m_path(new QLineEdit)
        , m_append(new QCheckBox(loc("chkAppend.Text")))
        , m_form(new FieldsForm({Field::text("name", loc("lblExportName.Text"), str(image, "name")), Field::text("description", loc("lblExportDescription.Text"), str(image, "description"))}))
    {
        setMinimumWidth(480);
        m_path->setPlaceholderText(loc("ExampleDExportsInstallWim.Message"));
        for (QWidget *widget : std::initializer_list<QWidget *>{m_download, m_server, m_path, m_append})
            body()->addWidget(widget);
        body()->addWidget(moreButton(loc("lnkMore.Text"), m_form, {"name", "description"}, this), 0, Qt::AlignLeft);
        body()->addWidget(m_form);
        body()->addStretch(1);
        connect(m_server, &QRadioButton::toggled, this, [this](bool onServer) {
            m_path->setVisible(onServer);
            m_append->setVisible(onServer);
            if (onServer)
                m_path->setFocus();
            adjustSize();
        });
        m_path->hide();
        m_append->hide();
        m_download->setChecked(true);
        setSubmitButton(loc("btnOk.Text"), u"document-export"_s);
    }
    Json job;

protected:
    Task<> submit() override
    {
        const bool onServer = m_server->isChecked();
        const QJsonValue path = onServer ? orNull(m_path->text()) : QJsonValue(QJsonValue::Null);
        if (onServer && path.isNull())
            throw AppError(loc("EnterWhereSaveFileServer.Message"));
        Json request = m_form->toJson();
        request.insert(u"destinationPath"_s, path);
        request.insert(u"append"_s, onServer && m_append->isChecked());
        job = co_await m_api.post(imagePath(m_image, u"/export"_s), request);
    }

private:
    Api &m_api;
    Json m_image;
    QRadioButton *m_download;
    QRadioButton *m_server;
    QLineEdit *m_path;
    QCheckBox *m_append;
    FieldsForm *m_form;
};

class CopyDialog : public BatchDialog
{
    static constexpr Loc loc{"ImageCopyDialog"};

    static QString title(const JsonList &images, bool move)
    {
        return images.size() == 1 ? loc.f(move ? "Move2.Label" : "Copy.Label", str(images.first(), "name")) : loc.f(move ? "MoveImages.Label" : "CopyImages.Label", int(images.size()));
    }

public:
    CopyDialog(Api &api, const JsonList &images, bool move, const QStringList &targets, const QString &target, QWidget *parent)
        : BatchDialog(title(images, move), images, parent)
        , m_api(api)
        , m_move(move)
        , m_form(new FieldsForm)
    {
        Choices groups;
        for (const QString &group : targets)
            groups.append({group, group});
        const Json one = images.size() == 1 ? images.first() : Json();
        m_form->setFields({Field::choice("targetGroup", loc("lblTargetGroup.Text"), groups, target), Field::text("name", loc("lblImageName.Text"), str(one, "name")),
                           Field::text("fileName", loc("lblFileName.Text"), {}, loc("DefaultsCurrentName.Label")),
                           Field::text("description", loc("lblDescription.Text"), str(one, "description"))});
        body()->addWidget(m_form);
        QPushButton *more = moreButton(loc("lnkMore.Text"), m_form, {"name", "fileName", "description"}, this);
        body()->addWidget(more, 0, Qt::AlignLeft);
        more->setVisible(!one.isEmpty());
        body()->addStretch(1);
        setSubmitButton(loc(move ? "Move.Label" : "btnOk.Text"), move ? u"edit-move go-jump"_s : u"edit-copy"_s);
    }
    JsonList jobs;

protected:
    Task<> submit() override
    {
        const Json request = m_form->toJson();
        const auto work = [this, request](Json image) -> Task<> { jobs << co_await m_api.post(imagePath(image, m_move ? u"/move"_s : u"/copy"_s), request); };
        co_await runAll(work, [](const Json &i) { return str(i, "name") + ": "_L1; });
    }

private:
    Api &m_api;
    bool m_move;
    FieldsForm *m_form;
};

class ReplaceDialog : public AsyncDialog
{
    static constexpr Loc loc{"ImageReplaceDialog"};

public:
    ReplaceDialog(Api &api, const Json &image, QWidget *parent)
        : AsyncDialog(loc.f("Replace.Label", str(image, "name")), parent)
        , m_api(api)
        , m_image(image)
        , m_source(new SourcePicker(api, loc("srcSource.FileFilter"), {}))
        , m_form(new FieldsForm({Field::number("index", loc("lblIndex.Text"), 1)}))
    {
        setMinimumWidth(520);
        m_source->setServerCaption(loc("srcSource.ServerCaption"));
        m_source->setLocalCaption(loc("srcSource.LocalCaption"));
        body()->addWidget(makeLabel(loc("lblLead.Text")));
        body()->addWidget(m_source);
        body()->addWidget(m_form);
        body()->addStretch(1);
        setSubmitButton(loc("btnOk.Text"));
    }
    Json job;

protected:
    Task<> submit() override
    {
        const int index = m_form->value("index").toInt(1);
        const Source source = co_await m_source->resolve();
        job = co_await m_api.post(imagePath(m_image, "/replace"_L1 + Api::query({{"uploadId", source.uploadId}})), Json{{u"sourcePath"_s, orNull(source.sourcePath)}, {u"index"_s, index}});
    }

private:
    Api &m_api;
    Json m_image;
    SourcePicker *m_source;
    FieldsForm *m_form;
};

class AclDialog : public AsyncDialog
{
    static constexpr Loc loc{"AclEditorDialog"};

public:
    AclDialog(Api &api, const QString &title, const QString &path, const Json &acl, QWidget *parent)
        : AsyncDialog(title, parent)
        , m_api(api)
        , m_path(path)
        , m_inherit(new QCheckBox(loc("chkInheritFromParent.Text")))
        , m_entries(new RowsTable({{loc("colIdentity.HeaderText"), {}},
                                   {loc("colAccess.HeaderText"), describeAll("Access", Values::AclAccess)},
                                   {loc("colType.HeaderText"), describeAll("EntryType", {u"Allow"_s, u"Deny"_s})}}))
    {
        resize(640, 520);
        m_inherit->setChecked(flag(acl, "inheritFromParent"));
        body()->addWidget(m_inherit);
        body()->addWidget(makeLabel(loc("lblInherited.Text")));
        QStringList inherited;
        const JsonList entries = list(acl, "entries");
        for (const Json &entry : entries) {
            const QString type = flag(entry, "allow") ? u"Allow"_s : u"Deny"_s;
            if (flag(entry, "inherited"))
                inherited << u"%1: %2, %3"_s.arg(str(entry, "identity"), describe("EntryType", type), describe("Access", str(entry, "access")));
            else
                m_entries->addRow({str(entry, "identity"), str(entry, "access"), type});
        }
        body()->addWidget(makeLabel(inherited.isEmpty() ? loc("None.Message") : inherited.join(u'\n'), true));
        body()->addWidget(makeLabel(loc("lblEntries.Text")));
        body()->addWidget(m_entries, 1);
        body()->addLayout(m_entries->buttonRow(loc("btnAddEntry.Text"), loc("btnRemoveEntry.Text")));
        setSubmitButton(loc("btnOk.Text"));
    }

protected:
    Task<> submit() override
    {
        QJsonArray entries;
        const QList<QStringList> rows = m_entries->rows();
        for (const QStringList &row : rows) {
            if (!row.at(0).isEmpty())
                entries.append(Json{{u"identity"_s, row.at(0)}, {u"access"_s, row.at(1)}, {u"allow"_s, row.at(2) != "Deny"_L1}});
        }
        co_await m_api.put(m_path, Json{{u"inheritFromParent"_s, m_inherit->isChecked()}, {u"entries"_s, entries}});
    }

private:
    Api &m_api;
    QString m_path;
    QCheckBox *m_inherit;
    RowsTable *m_entries;
};

class FilterDialog : public AsyncDialog
{
    static constexpr Loc loc{"ImageFilterDialog"};

public:
    FilterDialog(bool canEdit, const Json &filter, QWidget *parent)
        : AsyncDialog(loc(filter.isEmpty() ? "Form.Text" : canEdit ? "EditFilter.Label" : "Filter.Label"), parent)
        , m_form(new FieldsForm({Field::choice("type", caption(loc("lblType.Text")), describeAll("FilterType", Values::ImageFilterTypes), str(filter, "type")),
                                 Field::choice("policy", caption(loc("lblOperator.Text")), describeAll("FilterOperator", Values::FilterPolicies), str(filter, "policy"))}))
        , m_hint(makeLabel({}, true))
        , m_value(new QComboBox)
        , m_valuesLabel(new QLabel)
        , m_values(new QListWidget)
        , m_remove(new QPushButton(Theme::icon(u"list-remove"_s), loc("btnRemoveValue.Text")))
    {
        setMinimumWidth(500);
        m_value->setEditable(true);
        m_value->setInsertPolicy(QComboBox::NoInsert);
        auto *add = new QPushButton(Theme::icon(u"list-add"_s), loc("btnAddValue.Text"));
        body()->addWidget(m_form);
        body()->addWidget(m_hint);
        auto *row = new QHBoxLayout;
        row->addWidget(m_value, 1);
        row->addWidget(add);
        body()->addLayout(row);
        body()->addWidget(m_valuesLabel);
        m_valuesLabel->setBuddy(m_values);
        m_values->addItems(strs(filter, "values"));
        body()->addWidget(m_values, 1);
        body()->addWidget(m_remove, 0, Qt::AlignRight);
        for (QPushButton *button : {add, m_remove})
            button->setAutoDefault(false);
        connect(m_form, &FieldsForm::changed, this, &FilterDialog::updateTexts);
        connect(add, &QPushButton::clicked, this, [this] { runAction([this] { return addNow(); }); });
        connect(m_remove, &QPushButton::clicked, this, [this] { delete m_values->currentItem(); });
        connect(m_values, &QListWidget::itemSelectionChanged, this, [this, canEdit] { m_remove->setEnabled(canEdit && !m_values->selectedItems().isEmpty()); });
        m_remove->setEnabled(false);
        updateTexts();
        if (canEdit) {
            setSubmitButton(loc("btnOk.Text"));
            return;
        }
        m_form->setReadOnly();
        m_value->setEnabled(false);
        add->setEnabled(false);
        buttons()->addButton(loc("btnOk.Text"), QDialogButtonBox::RejectRole);
    }
    Json result;

protected:
    Task<> submit() override
    {
        // A value that was typed but not added is meant as well; a chassis type is always preselected.
        if (type() != "ChassisType"_L1 || m_values->count() == 0)
            addValue();
        if (m_values->count() == 0)
            throw AppError(loc("AddLeastOneValue.Message"));
        QStringList values;
        for (int i = 0; i < m_values->count(); ++i) {
            values << m_values->item(i)->text();
            if (type() == "Uuid"_L1 && QUuid::fromString(values.last()).isNull())
                throw AppError(loc.f("NotUUIDRemoveChooseAnother.Message", values.last()));
        }
        result = Json{{u"type"_s, type()}, {u"policy"_s, m_form->text("policy")}, {u"values"_s, toArray(values)}};
        co_return;
    }

private:
    QString type() const { return m_form->text("type"); }

    Task<> addNow()
    {
        addValue();
        m_value->setFocus();
        co_return;
    }

    void addValue()
    {
        const QString value = m_value->currentText().trimmed();
        if (value.isEmpty())
            return;
        if (type() == "Uuid"_L1 && QUuid::fromString(value).isNull())
            throw AppError(loc.f("NotUUIDEnterAsGUID.Message", value));
        const QList<QListWidgetItem *> same = m_values->findItems(value, Qt::MatchFixedString);
        if (same.isEmpty())
            m_values->addItem(value);
        else
            m_values->setCurrentItem(same.first());
        if (m_value->isEditable())
            m_value->clearEditText();
    }

    void updateTexts()
    {
        static const QHash<QString, const char *> examples{
            {u"Manufacturer"_s, "ManufacturerComputersSMBIOSDataExample.Message"}, {u"Model"_s, "ModelComputersSMBIOSDataExample.Message"},
            {u"ChassisType"_s, "ChassisTypeComputerReportsPick.Message"},          {u"BiosVendor"_s, "BIOSVendorExampleAmericanMegatrends.Message"},
            {u"BiosVersion"_s, "BIOSVersionComputerReports.Message"},              {u"Uuid"_s, "ComputersSMBIOSUUIDAsGUID.Message"},
        };
        static const QStringList chassis{
            u"Advanced TCA"_s, u"All-in-One"_s, u"Bus Expansion Chassis"_s, u"Compact PCI"_s, u"Desktop"_s, u"Docking Station"_s, u"Expansion Chassis"_s,
            u"Handheld"_s, u"Laptop"_s, u"Low Profile Desktop"_s, u"Lunch Box"_s, u"Main System Chassis"_s, u"Mini Tower"_s, u"Multi System Chassis"_s,
            u"Notebook"_s, u"Other"_s, u"Peripheral Chassis"_s, u"Pizza Box"_s, u"Portable"_s, u"Rack Mount Chassis"_s, u"Sealed Case Computer"_s,
            u"Space Saving"_s, u"Storage Chassis"_s, u"Sub Chassis"_s, u"Sub-Notebook"_s, u"Tower"_s, u"Unknown Chassis"_s,
        };
        const char *example = examples.value(type());
        m_hint->setText(loc.f("CaseIgnoredComputerDoesNot.Message", example ? loc(example) : QString()));
        m_valuesLabel->setText(loc(m_form->text("policy") == "Exclude"_L1 ? "ClientsValueMustNoneThese.Message" : "lblValues.Text"));
        const bool isChassis = type() == "ChassisType"_L1;
        if (isChassis == m_value->isEditable()) {
            m_value->clear();
            m_value->setEditable(!isChassis);
            if (isChassis)
                m_value->addItems(chassis);
        }
    }

    FieldsForm *m_form;
    QLabel *m_hint;
    QComboBox *m_value;
    QLabel *m_valuesLabel;
    QListWidget *m_values;
    QPushButton *m_remove;
};
}

bool editImageGroup(QWidget *parent, Api &api, const Json &group)
{
    return GroupDialog(api, group, parent).exec() == QDialog::Accepted;
}

BatchResult deleteImageGroups(QWidget *parent, Api &api, const JsonList &groups)
{
    return DeleteGroupsDialog(api, groups, parent).run();
}

Json exportImage(QWidget *parent, Api &api, const Json &image)
{
    ExportDialog dialog(api, image, parent);
    dialog.exec();
    return dialog.job;
}

JsonList copyImages(QWidget *parent, Api &api, const JsonList &images, bool move, const QStringList &targets, const QString &target)
{
    CopyDialog dialog(api, images, move, targets, target, parent);
    dialog.exec();
    return dialog.jobs;
}

Json replaceImage(QWidget *parent, Api &api, const Json &image)
{
    ReplaceDialog dialog(api, image, parent);
    dialog.exec();
    return dialog.job;
}

bool editAcl(QWidget *parent, Api &api, const QString &title, const QString &path, const Json &acl)
{
    return AclDialog(api, title, path, acl, parent).exec() == QDialog::Accepted;
}

bool editImageFilter(QWidget *parent, bool canEdit, Json *filter)
{
    FilterDialog dialog(canEdit, *filter, parent);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    *filter = dialog.result;
    return true;
}
