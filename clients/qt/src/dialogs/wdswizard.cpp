#include "common.h"

#include "wds/migrator.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("WdsMigrationWizard");

class MigrationWizard : public WizardDialog
{
    enum PageIndex { Welcome, Inventory, Options, Confirm, Run, Done };

public:
    MigrationWizard(Api &api, const QString &host, bool isAdmin, QWidget *parent)
        : WizardDialog(loc("Form.Text"), u"network-server"_s, parent)
        , m_api(api)
        , m_host(host)
        , m_isAdmin(isAdmin)
    {
        QVBoxLayout *welcome = addPage(loc("lblWelcomeTitle.Text"), {});
        welcome->addWidget(makeLabel(loc("lblWelcome.Text")));
        welcome->addSpacing(12);
        m_checks = makeLabel(loc.f("Checking.Message", host));
        welcome->addWidget(m_checks);
        welcome->addStretch(1);

        QVBoxLayout *inventory = addPage(loc("ChooseWhatMigrate.Label"), loc("ChooseWhichPartsWDSServer.Message"));
        inventory->addWidget(makeLabel(loc("lblInventory.Text")));
        m_tree = new QTreeWidget;
        m_tree->setHeaderLabels({loc("colItem.Text"), loc("colDetails.Text")});
        m_tree->setUniformRowHeights(true);
        inventory->addWidget(m_tree, 1);
        m_notes = makeLabel({}, true);
        inventory->addWidget(m_notes);
        connect(m_tree, &QTreeWidget::itemChanged, this, &MigrationWizard::keepAllowed);

        QVBoxLayout *options = addPage(loc("Options.Label"), loc("ChooseBootImageWhatHappens.Message"));
        options->addWidget(makeLabel(loc("lblBootImage.Text")));
        m_boot = new QComboBox;
        m_boot->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_boot->setMinimumContentsLength(20);
        options->addWidget(m_boot);
        m_bootNote = makeLabel({}, true);
        options->addWidget(m_bootNote);
        options->addSpacing(16);
        m_stopWds = new QCheckBox(loc("chkStopWds.Text"));
        options->addWidget(m_stopWds);
        options->addWidget(makeLabel(loc("lblStopWdsNote.Text"), true));
        options->addStretch(1);

        QVBoxLayout *confirm = addPage(loc("ReadyMigrate.Label"), loc("ReviewChangesWizardAboutMake.Message"));
        confirm->addWidget(makeLabel(loc("lblConfirm.Text")));
        m_summary = summaryView();
        confirm->addWidget(m_summary, 1);

        QVBoxLayout *run = addPage(loc("Migrating.Label"), loc("WizardBringingWDSServerOver.Message"));
        m_stage = makeLabel();
        m_progress = new QProgressBar;
        m_log = summaryView();
        m_log->setFont(Theme::mono());
        run->addWidget(m_stage);
        run->addWidget(m_progress);
        run->addWidget(m_log, 1);

        QVBoxLayout *done = addPage(loc("lblDoneTitle.Text"), {});
        m_outcome = makeLabel();
        m_finalLog = summaryView();
        m_finalLog->setFont(Theme::mono());
        auto *save = new QPushButton(Theme::icon(u"document-save-as document-save"_s), Dialogs::plain(loc("btnSaveLog.Text")));
        done->addWidget(m_outcome);
        done->addWidget(m_finalLog, 1);
        done->addWidget(save, 0, Qt::AlignLeft);
        connect(save, &QPushButton::clicked, this, &MigrationWizard::saveLog);
        showPage(Welcome);
        setNextEnabled(false);
        runAction([this] { return checkServer(); });
    }
    bool hasRun = false;

protected:
    Task<int> leave(int page) override
    {
        switch (page) {
        case Welcome:
            co_await readInventory();
            co_return Inventory;
        case Inventory:
            co_return Options;
        case Options:
            m_choices = readChoices();
            m_summary->setPlainText(describeChoices());
            co_return Confirm;
        default:
            co_return Run;
        }
    }
    QString nextText(int page) const override { return page == Confirm ? loc("Migrate.Label") : QString(); }
    void entered(int page) override
    {
        if (page == Run)
            spawn(migrate());
    }

private:
    Task<> checkServer()
    {
        QStringList problems;
        if (!m_isAdmin)
            problems << loc("YourSDSAccountNotSDS.Message");
        try {
            const Json status = co_await m_api.wdsStatus();
            if (status.isEmpty())
                problems << loc.f("SDSServerTooOldMigrate.Message", m_host);
            else if (!flag(status, "running"))
                problems << loc.f(flag(status, "installed") ? "WDSServiceWDSServerNotRunning.Message" : "HasNoWindowsDeploymentServices.Message", m_host);
        } catch (const std::exception &e) {
            problems << describeError(e);
        }
        setLabelColor(m_checks, problems.isEmpty() ? QColor() : Theme::bad());
        m_checks->setText(problems.isEmpty() ? loc.f("RunsWDSSDSYouAre.Message", m_host) : loc.f("MigrationCannotStart.Label", bullets(problems)));
        setNextEnabled(problems.isEmpty());
    }

    static QString bullets(QStringList lines)
    {
        for (QString &line : lines)
            line.prepend(u"\u2022 "_s);
        return lines.join(u'\n');
    }

    Task<> readInventory()
    {
        m_checks->setText(loc("ReadingWDSServerCanTake.Message"));
        QString problem;
        try {
            const Json inventory = co_await m_api.slowRequest("GET", u"api/server/wds/inventory"_s);
            const JsonList groups = co_await m_api.getList(u"api/image-groups"_s);
            m_existing.clear();
            for (const Json &group : groups)
                m_existing << str(group, "name");
            m_inventory = inventory;
        } catch (const std::exception &e) {
            problem = describeError(e);
        }
        m_checks->setText(problem.isEmpty() ? loc("WDSServerWasRead.Message") : loc.f("WDSServerCouldNotRead.Message", problem));
        if (!problem.isEmpty())
            throw AppError(problem);
        showInventory();
        showBootImages();
    }

    /// The kinds of rows that can be checked; the position in the inventory is the index.
    enum Kind { Category, Settings, UnattendFiles, ImageGroup, Image, DriverGroup, DriverPackage, Client, Transmission };
    static Kind kindOf(const QTreeWidgetItem *row) { return Kind(row->data(0, Qt::UserRole).toInt()); }
    static int indexOf(const QTreeWidgetItem *row) { return row->data(0, Qt::UserRole + 1).toInt(); }

    template<class Parent>
    static QTreeWidgetItem *addRow(Parent *parent, Kind kind, int index, const QString &text, const QString &details, bool canCheck = true)
    {
        auto *row = new QTreeWidgetItem(parent, {text, details});
        row->setToolTip(1, details);
        row->setData(0, Qt::UserRole, int(kind));
        row->setData(0, Qt::UserRole + 1, index);
        if (kind == Category) {
            row->setFirstColumnSpanned(details.isEmpty());
            QFont font = row->font(0);
            font.setBold(true);
            row->setFont(0, font);
        } else {
            row->setCheckState(0, canCheck ? Qt::Checked : Qt::Unchecked);
        }
        row->setDisabled(!canCheck);
        return row;
    }

    QTreeWidgetItem *addCategory(const char *key, bool isEmpty) { return addRow(m_tree, Category, 0, loc(key), isEmpty ? loc("NoneWDS.Label") : QString()); }

    void showInventory()
    {
        const QSignalBlocker blocker(m_tree);
        m_tree->clear();
        const auto disabled = [](const Json &item) { return Wds::flagOr(item, "enabled", true) ? QString() : loc("Disabled.Label"); };
        const auto afterComma = [](const QString &text) { return text.isEmpty() ? text : ", "_L1 + text; };

        QTreeWidgetItem *server = addCategory("Server.Label", false);
        const Json settings = obj(m_inventory, "settings");
        const char *answer = !Wds::flagOr(settings, "answerClients", true) ? "NoClients.Label" : flag(settings, "answerOnlyKnownClients") ? "KnownClients.Label" : "AllClients.Label";
        addRow(server, Settings, 0, loc("ServerSettings.Label"),
               loc.f("AnswerNamingLoggingMulticast.Label", loc(answer), has(settings, "namingPolicy") ? str(settings, "namingPolicy") : loc("Default.Label"),
                     loc(flag(settings, "clientLoggingEnabled") ? "On.Label" : "Off.Label"), str(settings, "multicastStart"), str(settings, "multicastEnd")));
        if (const QStringList files = obj(m_inventory, "clientUnattend").keys(); !files.isEmpty())
            addRow(server, UnattendFiles, 0, loc("ClientUnattendFiles.Label"), files.join(", "_L1));

        const JsonList groups = list(m_inventory, "imageGroups");
        QTreeWidgetItem *images = addCategory("ImageGroupsInstallImages.Label", groups.isEmpty());
        for (int g = 0; g < groups.size(); ++g) {
            const Json &group = groups.at(g);
            const JsonList inside = list(group, "images");
            const bool isNew = !m_existing.contains(str(group, "name"), Qt::CaseInsensitive);
            QTreeWidgetItem *groupRow = addRow(images, ImageGroup, g, loc.f("Group.Label", str(group, "name")),
                                               isNew ? loc.f("ImageSCopy.Label", int(inside.size()), formatBytes(num(group, "bytes"))) : loc("AlreadyExistsSDSSkipped.Label"), isNew);
            for (int i = 0; i < inside.size(); ++i) {
                const Json &image = inside.at(i);
                addRow(groupRow, Image, i, str(image, "name"),
                       str(image, "fileName") + ", "_L1 + str(image, "architecture") + disabled(image) + (flag(image, "hasUnattend") ? loc("Unattend.Label") : QString())
                           + afterComma(Wds::describeFilters(list(image, "filters"))),
                       isNew);
            }
        }

        const JsonList driverGroups = list(m_inventory, "driverGroups");
        const JsonList packages = list(m_inventory, "driverPackages");
        QTreeWidgetItem *drivers = addCategory("DriverGroupsDriverPackages.Label", driverGroups.isEmpty() && packages.isEmpty());
        for (int i = 0; i < driverGroups.size(); ++i) {
            const Json &group = driverGroups.at(i);
            const QString applicability = sameText(str(group, "applicability"), u"All"_s) ? u"All"_s : u"Matching"_s;
            addRow(drivers, DriverGroup, i, loc.f("Group.Label", str(group, "name")),
                   loc.f("PackageS.Label", describe("DriverApplicability", applicability), int(field(group, "packageIds").toArray().size()), disabled(group), afterComma(Wds::describeFilters(list(group, "filters")))));
        }
        for (int i = 0; i < packages.size(); ++i) {
            const Json &package = packages.at(i);
            const QStringList in = strs(package, "groups");
            addRow(drivers, DriverPackage, i, str(package, "name"),
                   u"%1 %2, %3, %4"_s.arg(str(package, "provider"), str(package, "version"), str(package, "className"), str(package, "architecture")) + (in.isEmpty() ? QString() : loc.f("In.Label", in.join(", "_L1))));
        }

        const JsonList clients = list(m_inventory, "clients");
        QTreeWidgetItem *devices = addCategory("PrestagedDevices.Label", clients.isEmpty());
        for (int i = 0; i < clients.size(); ++i) {
            const QString group = str(clients.at(i), "group");
            addRow(devices, Client, i, str(clients.at(i), "name"), str(clients.at(i), "deviceId") + (group.isEmpty() ? QString() : loc.f("Group2.Label", group)));
        }

        const JsonList transmissions = list(m_inventory, "transmissions");
        QTreeWidgetItem *multicast = addCategory("MulticastTransmissions.Label", transmissions.isEmpty());
        for (int i = 0; i < transmissions.size(); ++i) {
            const Json &one = transmissions.at(i);
            addRow(multicast, Transmission, i, str(one, "name"), u"%1\\%2, %3"_s.arg(str(one, "imageGroup"), str(one, "fileName"), describe("MulticastType", str(one, "type"))));
        }
        m_tree->expandAll();
        m_tree->setColumnWidth(0, 300);
        m_notes->setText(bullets(strs(m_inventory, "warnings") << loc("PendingDeviceRecordsAreNot.Message")));
    }

    /// The images of a group follow it, and a chosen image needs its group.
    void keepAllowed(QTreeWidgetItem *row, int column)
    {
        if (column != 0 || (kindOf(row) != ImageGroup && kindOf(row) != Image))
            return;
        const QSignalBlocker blocker(m_tree);
        if (kindOf(row) == ImageGroup) {
            for (int i = 0; i < row->childCount(); ++i)
                row->child(i)->setCheckState(0, row->checkState(0));
        } else if (row->checkState(0) == Qt::Checked) {
            row->parent()->setCheckState(0, Qt::Checked);
        }
        m_tree->viewport()->update();
    }

    void showBootImages()
    {
        JsonList images = list(m_inventory, "bootImages");
        std::stable_sort(images.begin(), images.end(), [](const Json &a, const Json &b) {
            if (flag(a, "enabled") != flag(b, "enabled"))
                return flag(a, "enabled");
            if (num(a, "priority") != num(b, "priority"))
                return num(a, "priority") < num(b, "priority");
            return str(a, "name").compare(str(b, "name"), Qt::CaseInsensitive) < 0;
        });
        m_boot->clear();
        m_boot->addItem(loc("KeepCurrentSDSBootImage.Message"), QJsonObject());
        for (const Json &image : std::as_const(images)) {
            const bool isEnabled = flag(image, "enabled");
            m_boot->addItem(u"%1 (%2, %3, %4%5)"_s.arg(str(image, "name"), str(image, "architecture"), str(image, "fileName"), formatBytes(num(image, "size")), isEnabled ? QString() : loc("Disabled.Label")), image);
            if (m_boot->currentIndex() == 0 && isEnabled && str(image, "architecture") == "x64"_L1)
                m_boot->setCurrentIndex(m_boot->count() - 1);
        }
        m_bootNote->setText(images.isEmpty() ? loc("WDSHasNoBootImages.Message") : loc.f("SDSServesOneBootImage.Message", int(images.size())));
    }

    Wds::Choices readChoices() const
    {
        Wds::Choices choices;
        const JsonList groups = list(m_inventory, "imageGroups");
        const auto take = [this](const char *key, int index) { return list(m_inventory, key).at(index); };
        for (QTreeWidgetItemIterator it(m_tree, QTreeWidgetItemIterator::Checked); *it; ++it) {
            const int index = indexOf(*it);
            switch (kindOf(*it)) {
            case Category:
                break;
            case Settings:
                choices.settings = true;
                break;
            case UnattendFiles:
                choices.unattend = true;
                break;
            case ImageGroup:
                choices.imageGroups.append({groups.at(index), {}});
                break;
            case Image: // its group is checked too, and comes before it
                choices.imageGroups.last().images << list(choices.imageGroups.last().group, "images").at(index);
                break;
            case DriverGroup:
                choices.driverGroups << take("driverGroups", index);
                break;
            case DriverPackage:
                choices.driverPackages << take("driverPackages", index);
                break;
            case Client:
                choices.clients << take("clients", index);
                break;
            case Transmission:
                choices.transmissions << take("transmissions", index);
                break;
            }
        }
        choices.bootImage = m_boot->currentData().toJsonObject();
        choices.stopWds = m_stopWds->isChecked();
        return choices;
    }

    QString describeChoices() const
    {
        QStringList lines{loc(m_choices.settings ? "ReplaceSDSServerSettingsWDS.Message" : "KeepSDSServerSettings.Message")};
        if (m_choices.unattend)
            lines << loc.f("SetClientUnattendFiles.Message", obj(m_inventory, "clientUnattend").keys().join(", "_L1));
        if (!m_choices.imageGroups.isEmpty()) {
            qint64 bytes = 0;
            qsizetype count = 0;
            QStringList details;
            for (const Wds::Choices::ImageGroup &chosen : m_choices.imageGroups) {
                bytes += num(chosen.group, "bytes");
                count += chosen.images.size();
                QStringList names;
                for (const Json &image : chosen.images) {
                    const QString filters = Wds::describeFilters(list(image, "filters"));
                    names << str(image, "name") + (filters.isEmpty() ? QString() : u" (%1)"_s.arg(filters));
                }
                details << "      "_L1 + str(chosen.group, "name") + ": "_L1 + names.join(", "_L1);
            }
            lines << loc.f("CopyImageGroupSInstall.Message", int(m_choices.imageGroups.size()), int(count), formatBytes(bytes)) << details;
        }
        lines << (m_choices.bootImage.isEmpty() ? loc("KeepSDSBootImage.Message") : loc.f("MakeSDSBootImage.Message", str(m_choices.bootImage, "name")));
        if (!m_choices.driverGroups.isEmpty()) {
            QStringList names;
            for (const Json &group : m_choices.driverGroups)
                names << str(group, "name");
            lines << loc.f("CreateDriverGroupSTheir.Message", int(names.size()), names.join(", "_L1));
        }
        const auto count = [&lines](const JsonList &items, const char *key) {
            if (!items.isEmpty())
                lines << loc.f(key, int(items.size()));
        };
        count(m_choices.driverPackages, "ImportDriverPackageSInto.Message");
        count(m_choices.clients, "AddPrestagedDeviceSAs.Message");
        count(m_choices.transmissions, "CreateMulticastTransmissionS.Message");
        if (m_choices.stopWds)
            lines << loc("StopWDSServiceSetDisabled.Message");
        return lines.join(u'\n');
    }

    Task<> migrate()
    {
        hasRun = true;
        const CancelToken token;
        beginWork(loc("Stop.Label"), [this, token] {
            // The migration goes on while the question is open and may be over by the answer.
            if (!Dialogs::confirm(this, loc("StopMigration.Label"), loc("StopMigrationAfterCurrentStep.Message")) || m_isOver)
                return;
            setStopping();
            m_stage->setText(loc("StoppingAfterCurrentStep.Message"));
            token.cancel();
        });
        Wds::Migrator migrator(m_api, m_inventory, m_choices, token);
        connect(&migrator, &Wds::Migrator::logged, this, &MigrationWizard::log);
        connect(&migrator, &Wds::Migrator::progressed, this, [this, token](const QString &stage, int percent) {
            if (!stage.isEmpty() && !token.isCancelled())
                m_stage->setText(stage);
            m_progress->setValue(percent);
        });
        Wds::Summary summary;
        QString problem;
        try {
            summary = co_await migrator.run();
        } catch (const std::exception &e) {
            problem = describeError(e);
            log(Wds::Level::Error, loc.f("MigrationStopped.Label", problem));
        }
        m_result = problem.isEmpty() ? loc.f("ItemSMigratedSkippedFailed.Message", summary.migrated, summary.skipped, summary.failed) : loc("MigrationStoppedErrorSeeLog.Message");
        setLabelColor(m_outcome, !problem.isEmpty() || summary.failed > 0 ? Theme::bad() : summary.skipped > 0 || summary.wasCancelled ? Theme::warn() : Theme::good());
        m_outcome->setText(m_result);
        m_finalLog->setPlainText(m_log->toPlainText());
        m_isOver = true;
        endWork();
        setFinished();
        showPage(Done);
    }

    void log(Wds::Level level, const QString &message)
    {
        const QString mark = level == Wds::Level::Good ? loc("OK.Label") : level == Wds::Level::Warning ? loc("NOTE.Label") : level == Wds::Level::Error ? loc("ERROR.Label") : QString();
        m_log->appendPlainText(QTime::currentTime().toString(u"HH:mm:ss"_s) + "  "_L1 + mark.leftJustified(9) + message);
    }

    void saveLog()
    {
        const QString file = QFileDialog::getSaveFileName(this, loc("SaveMigrationLog.Label"), loc.f("WDSMigrationTxt.Label", QDateTime::currentDateTime()), Dialogs::fileFilter(loc("TextFilesTxtTxtAll.Message")));
        if (file.isEmpty())
            return;
        QSaveFile target(file);
        if (!target.open(QIODevice::WriteOnly | QIODevice::Text) || target.write((m_result + "\n\n"_L1 + m_log->toPlainText() + u'\n').toUtf8()) < 0 || !target.commit())
            messages()->showMessage(target.errorString(), MessageBar::Error);
    }

    Api &m_api;
    QString m_host;
    bool m_isAdmin;
    bool m_isOver = false;
    Json m_inventory;
    QStringList m_existing;
    Wds::Choices m_choices;
    QString m_result;
    QLabel *m_checks;
    QTreeWidget *m_tree;
    QLabel *m_notes;
    QComboBox *m_boot;
    QLabel *m_bootNote;
    QCheckBox *m_stopWds;
    QPlainTextEdit *m_summary;
    QLabel *m_stage;
    QProgressBar *m_progress;
    QPlainTextEdit *m_log;
    QLabel *m_outcome;
    QPlainTextEdit *m_finalLog;
};
}

bool migrateFromWds(QWidget *parent, Api &api, const QString &serverHost, bool isAdmin)
{
    MigrationWizard wizard(api, serverHost, isAdmin, parent);
    wizard.exec();
    return wizard.hasRun;
}
