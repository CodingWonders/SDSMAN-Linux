#include "common.h"

#include "ui/sourcepicker.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSet>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("ImageAddWizard");

/// Characters that a file name of Windows cannot have.
bool isFileName(const QString &name)
{
    return std::none_of(name.begin(), name.end(), [](QChar c) { return c < u' ' || "\\/:*?\"<>|"_L1.contains(c); });
}

class ImageWizard : public WizardDialog
{
    enum PageIndex { Group, SourceFile, Images, Settings, Review, Run, Done };

public:
    ImageWizard(Api &api, const QString &group, const QString &localFile, QWidget *parent)
        : WizardDialog(loc("Form.Text"), u"media-optical drive-optical"_s, parent)
        , m_api(api)
        , m_initialGroup(group)
    {
        createGroupPage();

        QVBoxLayout *source = addPage(loc("ImageFile.Label"), loc("ChooseFileContainsImages.Message"));
        source->addWidget(makeLabel(loc("lblSourceIntro.Text")));
        m_source = new SourcePicker(api, loc("srcSource.FileFilter"), {});
        m_source->setServerPathAllowed(false);
        m_source->setLocalCaption(loc("srcSource.LocalCaption"));
        m_source->setLocalFile(localFile);
        source->addWidget(m_source);
        source->addStretch(1);

        QVBoxLayout *images = addPage(loc("AvailableImages.Label"), loc("ChooseWhichImagesFileAdd.Message"));
        images->addWidget(makeLabel(loc("lblImagesIntro.Text")));
        m_images = new CheckList({loc("colName.Text"), loc("colArchitecture.Text"), loc("colVersion.Text"), loc("colLanguages.Text"), loc("colSize.Text")});
        images->addWidget(m_images, 1);
        auto *row = new QHBoxLayout;
        auto *all = new QPushButton(Theme::icon(u"edit-select-all"_s), loc("btnSelectAll.Text"));
        auto *none = new QPushButton(Theme::icon(u"edit-select-none"_s), loc("btnSelectNone.Text"));
        m_selection = new QLabel;
        row->addWidget(all);
        row->addWidget(none);
        row->addStretch(1);
        row->addWidget(m_selection);
        images->addLayout(row);
        connect(all, &QPushButton::clicked, this, [this] { m_images->checkAll(true); });
        connect(none, &QPushButton::clicked, this, [this] { m_images->checkAll(false); });
        connect(m_images, &QTreeWidget::itemChanged, this, [this] { updateSelection(); });

        QVBoxLayout *settings = addPage(loc("ImageSettings.Label"), loc("ChooseHowImagesAreShown.Message"));
        m_settings = new FieldsForm;
        settings->addWidget(m_settings);
        m_enabled = new QCheckBox(loc("chkEnabled.Text"));
        m_enabled->setChecked(true);
        settings->addWidget(m_enabled);
        settings->addSpacing(12);
        settings->addWidget(new QLabel(loc("lblUnattend.Text")));
        m_unattend = new UnattendPicker(loc, "PrepareUnattendedAnswerFileImage.Message", [this](const QString &text) {
            if (text.isEmpty())
                messages()->clear();
            else
                messages()->showMessage(text, MessageBar::Error);
        });
        settings->addWidget(m_unattend);
        settings->addStretch(1);
        acceptFileDrops(settings->parentWidget(), {u".xml"_s}, [this](const QString &file) { m_unattend->load(file); });

        QVBoxLayout *review = addPage(loc("ReadyAddImages.Label"), loc("ReviewYourChoices.Message"));
        review->addWidget(makeLabel(loc("lblReview.Text")));
        m_summary = summaryView();
        review->addWidget(m_summary, 1);

        QVBoxLayout *run = addPage(loc("AddingImages.Label"), loc("ServerCopyingImagesGroup.Message"));
        m_panel = new JobPanel(api);
        run->addWidget(m_panel);
        run->addWidget(makeLabel(loc("lblRunNote.Text")));
        run->addStretch(1);

        QVBoxLayout *done = addPage(loc("lblDoneTitle.Text"), {});
        m_done = makeLabel();
        done->addWidget(m_done);
        done->addStretch(1);
        showPage(Group);
        runAction([this] { return loadGroups(); });
    }

    ~ImageWizard() override
    {
        // The server keeps an upload until it is used; one that is not wanted goes away now.
        for (const QString &id : std::as_const(m_uploads))
            spawn(discardUpload(m_api, id));
    }

    Json job;
    bool groupCreated() const { return !m_createdGroup.isEmpty(); }

protected:
    Task<int> leave(int page) override
    {
        switch (page) {
        case Group:
            if (!m_groupsLoaded)
                co_await loadGroups();
            checkGroup();
            co_return SourceFile;
        case SourceFile:
            co_await readSource();
            co_return Images;
        case Images:
            if (m_images->checkedItems().isEmpty())
                throw AppError(loc("SelectLeastOneImage.Message"));
            prepareSettings();
            co_return Settings;
        case Settings:
            if (!isFileName(m_settings->text("fileName")))
                throw AppError(loc("FileNameCannotContain.Message"));
            m_settings->value("priority");
            m_summary->setPlainText(summary());
            co_return Review;
        default:
            co_await queue();
            co_return Run;
        }
    }

    QString nextText(int page) const override { return page == Review ? loc("Add.Label") : QString(); }

    void entered(int page) override
    {
        if (page != Run)
            return;
        setFinished();
        spawn(follow());
    }

private:
    void createGroupPage()
    {
        QVBoxLayout *layout = addPage(loc("ImageGroup.Label"), loc("ChooseGroupWillHoldImages.Message"));
        layout->addWidget(makeLabel(loc("lblGroupIntro.Text")));
        m_existing = new QRadioButton(loc("rbExistingGroup.Text"));
        m_new = new QRadioButton(loc("rbNewGroup.Text"));
        m_groupBox = new QComboBox;
        m_newGroup = new FieldsForm({Field::text("name", loc("lblGroupName.Text")), Field::text("description", loc("lblGroupDescription.Text"))});
        for (QWidget *widget : std::initializer_list<QWidget *>{m_existing, m_groupBox, m_new, m_newGroup})
            layout->addWidget(widget);
        layout->addStretch(1);
        connect(m_existing, &QRadioButton::toggled, this, [this](bool existing) {
            m_groupBox->setEnabled(existing);
            m_newGroup->setEnabled(!existing);
        });
        m_existing->setChecked(true);
        m_newGroup->setEnabled(false);
    }

    Task<> loadGroups()
    {
        try {
            m_groups = co_await m_api.getList(u"api/image-groups"_s);
        } catch (const std::exception &e) {
            throw AppError(loc.f("ImageGroupsCouldNotRead.Message", describeError(e)));
        }
        m_groupsLoaded = true;
        for (const Json &group : std::as_const(m_groups))
            m_groupBox->addItem(str(group, "name"));
        const int index = m_groupBox->findText(m_initialGroup, Qt::MatchFixedString);
        m_groupBox->setCurrentIndex(m_groupBox->count() == 0 ? -1 : std::max(0, index));
        m_existing->setEnabled(m_groupBox->count() > 0);
        if (m_groupBox->count() == 0)
            m_new->setChecked(true);
    }

    bool isCreated(const QString &name) const { return !m_createdGroup.isEmpty() && sameText(m_createdGroup, name); }
    QString target() const { return m_existing->isChecked() ? m_groupBox->currentText() : m_newGroup->text("name"); }

    void checkGroup()
    {
        const QString name = target();
        if (m_existing->isChecked()) {
            if (name.isEmpty())
                throw AppError(loc("ChooseImageGroup.Message"));
            return;
        }
        if (name.isEmpty())
            throw AppError(loc("EnterNameGroup.Message"));
        if (!isFileName(name))
            throw AppError(loc("GroupFolderServerNameCannot.Message"));
        if (!isCreated(name) && std::any_of(m_groups.begin(), m_groups.end(), [&name](const Json &g) { return sameText(str(g, "name"), name); }))
            throw AppError(loc.f("GroupAlreadyExistsChooseAbove.Message", name));
    }

    Task<> readSource()
    {
        QString uploadId;
        try {
            uploadId = (co_await m_source->resolve()).uploadId;
        } catch (const Cancelled &) {
            throw AppError(loc("UploadWasCancelledServerTook.Message"));
        }
        m_uploads.insert(uploadId);
        if (uploadId == m_uploadId)
            co_return;
        const JsonList images = toList(co_await m_api.client().post("api/images/inspect"_L1 + Api::query({{"uploadId", uploadId}}), Json{{u"sourcePath"_s, QJsonValue::Null}}));
        if (images.isEmpty())
            throw AppError(loc("FileContainsNoImages.Message"));
        m_uploadId = uploadId;
        m_described = {};
        m_images->clear();
        for (const Json &image : images)
            m_images->add(image, {nameOf(image), str(image, "architecture"), str(image, "version"), strs(image, "languages").join(", "_L1), formatBytes(num(image, "totalBytes"))}, true, str(image, "description"));
        for (int i = 0; i < 5; ++i)
            m_images->resizeColumnToContents(i);
        updateSelection();
    }

    static QString nameOf(const Json &image)
    {
        const QString name = str(image, "name");
        return name.isEmpty() ? loc.f("Image.Label", num(image, "index")) : name;
    }

    void updateSelection() { m_selection->setText(loc.f("Selected.Label", int(m_images->checkedItems().size()), m_images->topLevelItemCount())); }

    void prepareSettings()
    {
        // One image can get another name and description; several keep their own.
        const JsonList picked = m_images->checkedItems();
        const bool single = picked.size() == 1;
        const QString described = single ? str(picked.first(), "index") : u"*"_s;
        if (described == m_described)
            return;
        const bool first = m_described.isNull() && !m_settings->input("name");
        const QString fileName = first ? QString() : m_settings->text("fileName");
        const QJsonValue priority = first ? QJsonValue() : m_settings->value("priority");
        m_described = described;
        m_settings->setFields({
            Field::text("name", loc(single ? "lblImageName.Text" : "ImageNameOnlySingleImage.Message"), single ? str(picked.first(), "name") : QString()),
            Field::text("description", loc(single ? "lblDescription.Text" : "DescriptionOnlySingleImage.Message"), single ? str(picked.first(), "description") : QString()),
            Field::text("fileName", loc("lblFileName.Text"), fileName, loc("DefaultsSourceName.Label")),
            Field::number("priority", loc("lblPriority.Text"), priority),
        });
        m_settings->setFieldEnabled("name", single);
        m_settings->setFieldEnabled("description", single);
    }

    QString summary() const
    {
        const JsonList picked = m_images->checkedItems();
        QStringList lines{loc.f("ImageGroup2.Label", target(), m_new->isChecked() && !isCreated(target()) ? loc("New.Label") : QString()), loc.f("Source.Label", m_source->localFile()), {},
                          picked.size() == 1 ? loc("Image2.Label") : loc.f("Images.Label", int(picked.size()))};
        for (const Json &image : picked) {
            const QString given = picked.size() == 1 ? m_settings->text("name") : QString();
            lines << u"    %1 (%2, %3, %4)"_s.arg(given.isEmpty() ? nameOf(image) : given, str(image, "architecture"), str(image, "version"), formatBytes(num(image, "totalBytes")));
        }
        lines << QString();
        const auto add = [&lines](const char *key, const QString &value) {
            if (!value.isEmpty())
                lines << loc.f(key, value);
        };
        add("Description.Label", m_settings->text("description"));
        add("FileName.Label", m_settings->text("fileName"));
        if (const QJsonValue priority = m_settings->value("priority"); !priority.isNull())
            add("Priority.Label", QString::number(priority.toInt()));
        add("OfferedComputersRightAway.Label", loc(m_enabled->isChecked() ? "Yes.Label" : "No.Label"));
        add("ImageUnattend.Label", loc(m_unattend->xml().isEmpty() ? "None.Label" : "Yes.Label"));
        return lines.join(u'\n');
    }

    Task<> queue()
    {
        Json request = m_settings->toJson();
        request.insert(u"enabled"_s, m_enabled->isChecked());
        request.insert(u"unattendXml"_s, orNull(m_unattend->xml()));
        QJsonArray indexes;
        const JsonList picked = m_images->checkedItems();
        for (const Json &image : picked)
            indexes.append(num(image, "index"));
        request.insert(u"indexes"_s, indexes);
        const QString group = target();
        if (m_new->isChecked() && !isCreated(group)) {
            co_await m_api.post(u"api/image-groups"_s, m_newGroup->toJson());
            m_createdGroup = group;
        }
        // GCC 14 crashes when a list with a member in it is part of a co_await.
        const QString path = "api/image-groups/"_L1 + Api::seg(group) + "/images"_L1 + Api::query({{"uploadId", m_uploadId}});
        job = co_await m_api.post(path, request);
        m_uploads.remove(m_uploadId);
    }

    Task<> follow()
    {
        job = co_await m_panel->follow(job);
        if (succeeded(job)) {
            m_done->setText(loc.f("ImagesWereAdded.Message", target(), loc(m_enabled->isChecked() ? "ComputersBootNetworkCanInstall.Message" : "TheyAreDisabledEnableThem.Message")));
        } else {
            setLabelColor(m_done, Theme::bad());
            m_done->setText(loc.f("ServerStoppedAddingImages.Message", has(job, "error") ? str(job, "error") : loc("ServerGaveNoReason.Message")));
        }
        showPage(Done);
    }

    Api &m_api;
    QString m_initialGroup;
    QString m_createdGroup;
    JsonList m_groups;
    bool m_groupsLoaded = false;
    QSet<QString> m_uploads;
    QString m_uploadId;
    QString m_described;
    QRadioButton *m_existing;
    QRadioButton *m_new;
    QComboBox *m_groupBox;
    FieldsForm *m_newGroup;
    SourcePicker *m_source;
    CheckList *m_images;
    QLabel *m_selection;
    FieldsForm *m_settings;
    QCheckBox *m_enabled;
    UnattendPicker *m_unattend;
    QPlainTextEdit *m_summary;
    JobPanel *m_panel;
    QLabel *m_done;
};
}

bool addImagesWizard(QWidget *parent, Api &api, const QString &group, const QString &localFile, Json *job)
{
    ImageWizard wizard(api, group, localFile, parent);
    wizard.exec();
    *job = wizard.job;
    return !wizard.job.isEmpty() || wizard.groupCreated();
}
