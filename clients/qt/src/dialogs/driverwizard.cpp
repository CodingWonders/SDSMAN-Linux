#include "common.h"

#include "driverresult.h"
#include "ui/sourcepicker.h"

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QRadioButton>
#include <QSet>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("DriverAddWizard");

class DriverWizard : public WizardDialog
{
    enum PageIndex { Location, Groups, Settings, Review, Run, Done };

public:
    DriverWizard(Api &api, const QString &localFile, QWidget *parent)
        : WizardDialog(loc("Form.Text"), u"package-x-generic"_s, parent)
        , m_api(api)
    {
        QVBoxLayout *location = addPage(loc("DriverLocation.Label"), loc("ChooseWhereDriversAre.Message"));
        location->addWidget(makeLabel(loc("lblSourceIntro.Text")));
        m_local = new QRadioButton(loc("rbLocalSource.Text"));
        m_server = new QRadioButton(loc("rbServerSource.Text"));
        m_source = new SourcePicker(api, loc("srcSource.FileFilter"), {});
        m_source->setServerPathAllowed(false);
        m_source->setLocalCaption(loc("srcSource.LocalCaption"));
        m_source->setLocalFile(localFile);
        m_serverPath = new QLineEdit;
        m_serverPath->setPlaceholderText(u"D:\\drivers\\nic"_s);
        auto *pathLabel = makeLabel(loc("lblServerPath.Text"));
        for (QWidget *widget : std::initializer_list<QWidget *>{m_local, m_source, m_server, pathLabel, m_serverPath})
            location->addWidget(widget);
        location->addStretch(1);
        connect(m_local, &QRadioButton::toggled, this, [this, pathLabel](bool local) {
            m_source->setEnabled(local);
            pathLabel->setEnabled(!local);
            m_serverPath->setEnabled(!local);
        });
        pathLabel->setEnabled(false);
        m_serverPath->setEnabled(false);
        m_local->setChecked(true);

        QVBoxLayout *groups = addPage(loc("DriverGroups.Label"), loc("ChooseWhichDriverGroupsGive.Message"));
        groups->addWidget(makeLabel(loc("lblGroupsIntro.Text")));
        m_existing = new QRadioButton(loc("rbExistingGroups.Text"));
        m_new = new QRadioButton(loc("rbNewGroup.Text"));
        m_none = new QRadioButton(loc("rbNoGroup.Text"));
        m_groupList = new CheckList({loc("lblGroupName.Text"), Loc("DriverGroupsPage")("colDescription.HeaderText")});
        m_newGroup = new FieldsForm({Field::text("name", loc("lblGroupName.Text")), Field::text("description", loc("lblGroupDescription.Text"))});
        groups->addWidget(m_existing);
        groups->addWidget(m_groupList, 1);
        for (QWidget *widget : std::initializer_list<QWidget *>{m_new, m_newGroup, m_none, makeLabel(loc("lblNoGroupNote.Text"), true)})
            groups->addWidget(widget);
        connect(m_existing, &QRadioButton::toggled, m_groupList, &QWidget::setEnabled);
        connect(m_new, &QRadioButton::toggled, m_newGroup, &QWidget::setEnabled);
        m_newGroup->setEnabled(false);
        m_existing->setChecked(true);

        QVBoxLayout *settings = addPage(loc("DriverSettings.Label"), loc("ChooseWhichDriversAddWhether.Message"));
        settings->addWidget(makeLabel(loc("lblSettingsIntro.Text")));
        m_all = new QRadioButton(loc("rbAllArchitectures.Text"));
        auto *some = new QRadioButton(loc("rbSomeArchitectures.Text"));
        settings->addWidget(m_all);
        settings->addWidget(some);
        auto *row = new QHBoxLayout;
        row->addSpacing(24);
        for (const auto &[value, key] : {std::pair{u"amd64"_s, "chkAmd64.Text"}, std::pair{u"arm64"_s, "chkArm64.Text"}, std::pair{u"x86"_s, "chkX86.Text"}}) {
            auto *box = new QCheckBox(loc(key));
            box->setProperty("value", value);
            box->setChecked(value == "amd64"_L1);
            box->setEnabled(false);
            connect(m_all, &QRadioButton::toggled, box, &QWidget::setDisabled);
            m_architectures << box;
            row->addWidget(box);
        }
        row->addStretch(1);
        settings->addLayout(row);
        m_all->setChecked(true);
        settings->addSpacing(12);
        settings->addWidget(makeLabel(loc("lblEnabled.Text")));
        m_enabled = new QCheckBox(loc("chkEnabled.Text"));
        m_enabled->setChecked(true);
        settings->addWidget(m_enabled);
        settings->addWidget(makeLabel(loc("lblEnabledNote.Text"), true));
        settings->addStretch(1);

        QVBoxLayout *review = addPage(loc("ReadyAddDrivers.Label"), loc("ReviewYourChoices.Message"));
        review->addWidget(makeLabel(loc("lblReview.Text")));
        m_summary = summaryView();
        review->addWidget(m_summary, 1);

        QVBoxLayout *run = addPage(loc("AddingDrivers.Label"), loc("ServerAddingDriversDriverStore.Message"));
        m_panel = new JobPanel(api);
        run->addWidget(m_panel);
        run->addWidget(makeLabel(loc("lblRunNote.Text")));
        run->addStretch(1);

        QVBoxLayout *done = addPage(loc("lblDoneTitle.Text"), {});
        m_done = makeLabel();
        m_result = summaryView();
        done->addWidget(m_done);
        done->addWidget(m_result, 1);
        done->addStretch(0);
        showPage(Location);
    }

    ~DriverWizard() override
    {
        for (const QString &id : std::as_const(m_uploads))
            spawn(discardUpload(m_api, id));
    }

    Json job;
    bool groupCreated() const { return !m_createdGroup.isEmpty(); }

protected:
    Task<int> leave(int page) override
    {
        switch (page) {
        case Location:
            co_await readSource();
            co_return Groups;
        case Groups:
            checkGroups();
            co_return Settings;
        case Settings:
            if (!m_all->isChecked() && architectures().isEmpty())
                throw AppError(loc("SelectLeastOneArchitecture.Message"));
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
    QString serverPath() const
    {
        QString path = m_serverPath->text().trimmed();
        return path.remove(u'"').trimmed();
    }

    Task<> readSource()
    {
        if (m_local->isChecked()) {
            if (m_source->localFile().isEmpty())
                throw AppError(loc("ChooseZIPFileContainsDrivers.Message"));
            if (!m_source->localFile().endsWith(".zip"_L1, Qt::CaseInsensitive))
                throw AppError(loc("OnlyZIPFileCanSent.Message"));
            try {
                m_from = co_await m_source->resolve();
            } catch (const Cancelled &) {
                throw AppError(loc("UploadWasCancelledServerTook.Message"));
            }
            m_uploads.insert(m_from.uploadId);
        } else {
            if (serverPath().isEmpty())
                throw AppError(loc("EnterPathDriversServer.Message"));
            m_from = {serverPath(), {}};
        }
        const QStringList picked = pickedGroups();
        const JsonList groups = co_await m_api.getList(u"api/driver-groups"_s);
        m_groups = groups;
        m_groupList->clear();
        for (const Json &group : groups) {
            const QString name = str(group, "name");
            m_groupList->add(group, {flag(group, "enabled") ? name : loc.f("Disabled.Label", name), str(group, "description")}, picked.contains(name));
        }
        m_groupList->resizeColumnToContents(0);
        m_existing->setEnabled(!groups.isEmpty());
        if (groups.isEmpty() && m_existing->isChecked())
            m_new->setChecked(true);
    }

    QStringList pickedGroups() const
    {
        QStringList names;
        const JsonList picked = m_groupList->checkedItems();
        for (const Json &group : picked)
            names << str(group, "name");
        return names;
    }
    bool isCreated(const QString &name) const { return !m_createdGroup.isEmpty() && sameText(m_createdGroup, name); }
    QStringList targets() const
    {
        if (m_existing->isChecked())
            return pickedGroups();
        if (!m_new->isChecked())
            return {};
        const QString name = m_newGroup->text("name");
        return {isCreated(name) ? m_createdGroup : name};
    }
    QStringList architectures() const
    {
        QStringList values;
        for (const QCheckBox *box : m_architectures) {
            if (box->isChecked())
                values << box->property("value").toString();
        }
        return values;
    }

    void checkGroups()
    {
        if (m_existing->isChecked() && pickedGroups().isEmpty())
            throw AppError(loc("SelectLeastOneDriverGroup.Message"));
        if (!m_new->isChecked())
            return;
        const QString name = m_newGroup->text("name");
        if (name.isEmpty())
            throw AppError(loc("EnterNameGroup.Message"));
        if (!isCreated(name) && std::any_of(m_groups.begin(), m_groups.end(), [&name](const Json &g) { return sameText(str(g, "name"), name); }))
            throw AppError(loc.f("GroupAlreadyExistsSelectList.Message", name));
    }

    QString summary() const
    {
        const QStringList groups = targets();
        QStringList lines{m_local->isChecked() ? loc.f("FileComputer.Label", m_source->localFile()) : loc.f("PathServer.Label", serverPath()), {}};
        if (groups.isEmpty()) {
            lines << loc("DriverGroupsNoneComputersDo.Message");
        } else if (m_new->isChecked()) {
            lines << loc.f("DriverGroup.Label", groups.first(), isCreated(groups.first()) ? QString() : loc("New.Label"));
            if (const QString description = m_newGroup->text("description"); !description.isEmpty())
                lines << loc.f("Description.Label", description);
        } else {
            lines << loc(groups.size() == 1 ? "DriverGroup2.Label" : "DriverGroups2.Label");
            for (const QString &group : groups)
                lines << "    "_L1 + group;
        }
        lines << QString() << loc.f("Architectures.Label", m_all->isChecked() ? loc("AllDriversSupport.Label") : architectures().join(", "_L1))
              << loc.f("Enabled.Label", loc(m_enabled->isChecked() ? "Yes.Label" : "No.Label"));
        return lines.join(u'\n');
    }

    Task<> queue()
    {
        const QStringList groups = targets();
        if (m_new->isChecked() && !isCreated(groups.first())) {
            Json group = m_newGroup->toJson();
            group.insert(u"enabled"_s, true);
            group.insert(u"applicability"_s, u"Matching"_s);
            group.insert(u"filters"_s, QJsonArray());
            co_await m_api.post(u"api/driver-groups"_s, group);
            m_createdGroup = groups.first();
        }
        const Json request{{u"sourcePath"_s, orNull(m_from.sourcePath)},
                           {u"architectures"_s, m_all->isChecked() ? QJsonValue(QJsonValue::Null) : QJsonValue(toArray(architectures()))},
                           {u"driverGroups"_s, toArray(groups)},
                           {u"enabled"_s, m_enabled->isChecked()}};
        // GCC 14 crashes when a list with a member in it is part of a co_await.
        const QString path = u"api/drivers/import"_s + Api::query({{"uploadId", m_from.uploadId}});
        job = co_await m_api.post(path, request);
        m_uploads.remove(m_from.uploadId);
    }

    Task<> follow()
    {
        job = co_await m_panel->follow(job);
        showResult();
        showPage(Done);
    }

    void showResult()
    {
        m_result->hide();
        if (!succeeded(job)) {
            setLabelColor(m_done, Theme::bad());
            m_done->setText(loc.f("ServerStoppedAddingDrivers.Message", has(job, "error") ? str(job, "error") : loc("ServerGaveNoReason.Message")));
            return;
        }
        if (!jobResult(job).isObject()) {
            m_done->setText(loc("ServerFinishedAddingDrivers.Message"));
            return;
        }
        ImportResult result;
        result.add(job);
        const QString details = result.details(m_local->isChecked());
        m_result->setPlainText(details);
        m_result->setVisible(!details.isEmpty());
        if (result.isEmpty()) {
            setLabelColor(m_done, Theme::bad());
            m_done->setText(loc(result.skipped.isEmpty() ? "NoDriversWereFoundLocation.Message" : "NoDriversWereAddedList.Message"));
            return;
        }
        const int added = int(result.imported.size());
        QString text = added == 0 ? loc("ServerAlreadyHadTheseDriver.Message") : added == 1 ? loc("1DriverPackageWasAdded.Message") : loc.f("DriverPackagesWereAdded.Message", added);
        const QStringList groups = targets();
        if (groups.isEmpty())
            text += loc("GiveNewPackagesComputersAdd.Message");
        else
            text += loc.f(added + result.duplicates.size() == 1 ? "ItIsIn.Message" : "TheyAre.Message", groups.join(", "_L1));
        if (!m_enabled->isChecked() && added > 0)
            text += loc("NewPackagesAreDisabledEnable.Message");
        if (!result.skipped.isEmpty())
            text += loc("SomeFilesWereSkippedList.Message");
        m_done->setText(text);
    }

    Api &m_api;
    Source m_from;
    QSet<QString> m_uploads;
    JsonList m_groups;
    QString m_createdGroup;
    QRadioButton *m_local;
    QRadioButton *m_server;
    SourcePicker *m_source;
    QLineEdit *m_serverPath;
    QRadioButton *m_existing;
    QRadioButton *m_new;
    QRadioButton *m_none;
    CheckList *m_groupList;
    FieldsForm *m_newGroup;
    QRadioButton *m_all;
    QList<QCheckBox *> m_architectures;
    QCheckBox *m_enabled;
    QPlainTextEdit *m_summary;
    JobPanel *m_panel;
    QLabel *m_done;
    QPlainTextEdit *m_result;
};
}

void ImportResult::add(const Json &job)
{
    const Json result = jobResult(job).toObject();
    imported << list(result, "imported");
    duplicates << list(result, "duplicates");
    skipped << list(result, "skipped");
}

QString ImportResult::details(bool onlyFileNames) const
{
    QStringList lines;
    const auto addPackages = [&lines](const char *title, const JsonList &packages) {
        if (packages.isEmpty())
            return;
        lines << u"%1 (%2):"_s.arg(loc(title)).arg(packages.size());
        for (const Json &package : packages)
            lines << u"    %1 (%2, %3)"_s.arg(str(package, "displayName"), str(package, "className"), str(package, "architecture"));
        lines << QString();
    };
    addPackages("Added.Label", imported);
    addPackages("AlreadyServer.Label", duplicates);
    if (!skipped.isEmpty()) {
        lines << loc.f("Skipped.Label", int(skipped.size()));
        for (const Json &file : skipped) {
            const QString inf = str(file, "inf");
            lines << u"    %1: %2"_s.arg(onlyFileNames ? inf.sliced(inf.lastIndexOf(u'\\') + 1) : inf, str(file, "reason"));
        }
    }
    return lines.join(u'\n').trimmed();
}

bool addDriversWizard(QWidget *parent, Api &api, const QString &localFile, Json *job, bool *groupCreated)
{
    DriverWizard wizard(api, localFile, parent);
    wizard.exec();
    *job = wizard.job;
    *groupCreated = wizard.groupCreated();
    return !wizard.job.isEmpty() || wizard.groupCreated();
}
