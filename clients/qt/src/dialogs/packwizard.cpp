#include "common.h"

#include "drivers/download.h"
#include "drivers/driverpack.h"
#include "driverresult.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("DriverPackWizard");

/// Runs blocking work on another thread, which can say how far it is and be cancelled.
template<class Work>
auto runWork(std::function<void(int)> progress, CancelToken token, Work work) -> Task<std::invoke_result_t<Work, const WorkControl &>>
{
    WorkControl control;
    control.progress = [progress](int percent) { QMetaObject::invokeMethod(QCoreApplication::instance(), [progress, percent] { progress(percent); }, Qt::QueuedConnection); };
    token.throwIfCancelled();
    const auto registration = token.onCancel([cancelled = control.cancelled] { cancelled->store(true); });
    co_return co_await runInThread([control, work = std::move(work)] { return work(control); });
}

class PackWizard : public WizardDialog
{
    enum PageIndex { From, Model, Drivers, Review, Run, Done };

public:
    PackWizard(Api &api, const QString &localFile, QWidget *parent)
        : WizardDialog(loc("Form.Text"), u"package-x-generic"_s, parent)
        , m_api(api)
    {
        createSourcePage(localFile);
        createModelPage();

        QVBoxLayout *drivers = addPage(loc("Drivers.Label"), loc("ChooseDriversAdd.Message"));
        m_driversIntro = makeLabel();
        drivers->addWidget(m_driversIntro);
        m_items = new CheckList({loc("Computers.Label"), u"INF"_s});
        m_items->header()->setStretchLastSection(false);
        m_items->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        drivers->addWidget(m_items, 1);
        auto *row = new QHBoxLayout;
        for (const bool all : {true, false}) {
            auto *button = new QPushButton(Dialogs::plain(Loc("ImageAddWizard")(all ? "btnSelectAll.Text" : "btnSelectNone.Text")));
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, this, [this, all] { m_items->checkAll(all); });
            row->addWidget(button);
        }
        row->addStretch(1);
        drivers->addLayout(row);
        m_with32Bit = new QCheckBox(loc("chkX86.Text"));
        m_enabled = new QCheckBox(loc("chkEnabled.Text"));
        m_enabled->setChecked(true);
        drivers->addWidget(m_with32Bit);
        drivers->addWidget(m_enabled);

        QVBoxLayout *review = addPage(loc("ReadyAddDrivers.Label"), loc("ReviewYourChoices.Message"));
        review->addWidget(makeLabel(loc("lblReview.Text")));
        m_summary = summaryView();
        review->addWidget(m_summary, 1);

        QVBoxLayout *run = addPage(loc("AddingDrivers.Label"), loc("DriversAreAdded.Message"));
        m_stage = makeLabel();
        m_part = makeLabel({}, true);
        m_progress = new QProgressBar;
        m_problem = makeLabel();
        setLabelColor(m_problem, Theme::bad());
        m_note = makeLabel(loc("KeepOpen.Message"));
        for (QWidget *widget : std::initializer_list<QWidget *>{m_stage, m_progress, m_part, m_problem, m_note})
            run->addWidget(widget);
        run->addStretch(1);

        QVBoxLayout *done = addPage(loc("lblDoneTitle.Text"), {});
        m_done = makeLabel();
        m_result = summaryView();
        done->addWidget(m_done);
        done->addWidget(m_result, 1);
        done->addStretch(0);
        showPage(From);
    }

    JsonList jobs;
    bool groupsCreated = false;

protected:
    Task<int> leave(int page) override
    {
        switch (page) {
        case From:
            if (m_fromFile->isChecked()) {
                co_await readFile();
                co_return Drivers;
            }
            co_await readCatalog();
            co_return Model;
        case Model:
            co_await fetchPack();
            co_return Drivers;
        case Drivers:
            if (m_items->checkedItems().isEmpty())
                throw AppError(loc("SelectLeastOneItem.Message"));
            m_groups = co_await m_api.getList(u"api/driver-groups"_s);
            m_summary->setPlainText(summary());
            co_return Review;
        default:
            co_return Run;
        }
    }
    int previousPage(int page) const override { return page == Drivers && m_fromFile->isChecked() ? int(From) : page - 1; }
    QString nextText(int page) const override { return page == Review ? loc("Add.Label") : QString(); }
    void entered(int page) override
    {
        if (page == Model)
            m_search->setFocus();
        if (page == Run)
            spawn(send());
    }

private:
    void createSourcePage(const QString &localFile)
    {
        QVBoxLayout *page = addPage(loc("PackSource.Label"), loc("ChooseWherePackIs.Message"));
        page->addWidget(makeLabel(loc("lblSourceIntro.Text")));
        m_fromFile = new QRadioButton(loc("rbFile.Text"));
        page->addWidget(m_fromFile);
        auto *fileBox = new QWidget;
        auto *fileLayout = new QVBoxLayout(fileBox);
        fileLayout->setContentsMargins(24, 0, 0, 8);
        fileLayout->addWidget(makeLabel(loc("lblFile.Text")));
        auto *row = new QHBoxLayout;
        m_file = new QLineEdit(localFile);
        m_file->setPlaceholderText(loc("BrowseDropFileHere.Message"));
        auto *browse = new QPushButton(Theme::icon(u"document-open"_s), Dialogs::plain(loc("btnBrowse.Text")));
        browse->setAutoDefault(false);
        row->addWidget(m_file, 1);
        row->addWidget(browse);
        fileLayout->addLayout(row);
        page->addWidget(fileBox);
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString file = QFileDialog::getOpenFileName(this, loc("PackSource.Label"), m_file->text(), Dialogs::fileFilter(loc("DriverPacks.Filter")));
            if (!file.isEmpty())
                m_file->setText(file);
        });
        acceptFileDrops(page->parentWidget(), {u".dtdrvpak"_s}, [this](const QString &file) {
            m_fromFile->setChecked(true);
            m_file->setText(file);
        });

        auto *fromCatalog = new QRadioButton(loc("rbCatalog.Text"));
        page->addWidget(fromCatalog);
        auto *catalogBox = new QWidget;
        auto *catalogLayout = new QVBoxLayout(catalogBox);
        catalogLayout->setContentsMargins(24, 0, 0, 0);
        m_maker = new QComboBox;
        m_maker->addItems({u"Dell"_s, u"HP"_s, u"Lenovo"_s});
        auto *makerRow = new QHBoxLayout;
        makerRow->addWidget(new QLabel(loc("lblMaker.Text")));
        makerRow->addWidget(m_maker);
        makerRow->addStretch(1);
        catalogLayout->addLayout(makerRow);
        catalogLayout->addWidget(makeLabel(loc("lblCatalogNote.Text"), true));
        page->addWidget(catalogBox);
        page->addStretch(1);
        connect(m_fromFile, &QRadioButton::toggled, this, [fileBox, catalogBox](bool isFile) {
            fileBox->setEnabled(isFile);
            catalogBox->setEnabled(!isFile);
        });
        catalogBox->setEnabled(false);
        m_fromFile->setChecked(true);
    }

    void createModelPage()
    {
        QVBoxLayout *page = addPage(loc("ComputerModel.Label"), loc("ChooseModelPack.Message"));
        page->addWidget(makeLabel(loc("lblModelIntro.Text")));
        m_search = new QLineEdit;
        m_search->setPlaceholderText(loc("SearchModel.Message"));
        m_search->setClearButtonEnabled(true);
        page->addWidget(m_search);
        m_models = new QTreeWidget;
        m_models->setHeaderLabels({loc("colModel.Text"), loc("colSystem.Text"), loc("colSize.Text")});
        m_models->setRootIsDecorated(false);
        m_models->setUniformRowHeights(true);
        m_models->setAllColumnsShowFocus(true);
        m_models->header()->setStretchLastSection(false);
        m_models->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        page->addWidget(m_models, 1);
        m_modelNote = makeLabel(Loc("LinuxDrivers")("LenovoNote.Message"), true);
        page->addWidget(m_modelNote);
        connect(m_search, &QLineEdit::textChanged, this, &PackWizard::filterModels);
        connect(m_models, &QTreeWidget::itemActivated, this, [this] { buttons()->findChild<QPushButton *>(u"next"_s)->click(); });
    }

    void filterModels()
    {
        const QStringList words = m_search->text().split(u' ', Qt::SkipEmptyParts);
        for (int i = 0; i < m_models->topLevelItemCount(); ++i) {
            const CatalogPack &pack = m_catalog.at(i);
            const QString all = pack.model + u' ' + pack.system + u' ' + pack.ids;
            m_models->topLevelItem(i)->setHidden(!std::all_of(words.begin(), words.end(), [&all](const QString &word) { return all.contains(word, Qt::CaseInsensitive); }));
        }
    }

    Task<> readFile()
    {
        const QString path = m_file->text().trimmed();
        if (path.isEmpty())
            throw AppError(loc("ChoosePackFile.Message"));
        const QFileInfo file(path);
        if (!file.isFile())
            throw AppError(loc.f("FileDoesNotExist.Message", path));
        const QString key = u"%1|%2|%3"_s.arg(path).arg(file.lastModified().toMSecsSinceEpoch()).arg(file.size());
        if (key == m_contentKey)
            co_return;
        m_contentKey.clear();
        m_folder = std::make_unique<TemporaryFolder>();
        const QString target = m_folder->path() + "/p"_L1;
        DriverPackContent content;
        co_await Dialogs::transfer(this, loc("Unpacking.Label"), loc.f("UnpackingFile.Message", file.fileName()),
                                   [&content, path, target, name = file.fileName()](std::function<void(int)> progress, CancelToken token) -> Task<Json> {
                                       content = co_await runWork(progress, token, [=](const WorkControl &control) {
                                           DriverPacks::unpack(path, target, {}, control);
                                           return DriverPacks::readPack(target, name);
                                       });
                                       co_return Json();
                                   });
        use(content, key, false, loc.f("SelectComputers.Message", content.name));
    }

    Task<> readCatalog()
    {
        static QHash<QString, QList<CatalogPack>> catalogs; // of this run of the program
        const QString maker = m_maker->currentText();
        if (!catalogs.contains(maker)) {
            const TemporaryFolder folder;
            const QString url = DriverPacks::catalogUrl(maker);
            const QString file = folder.path() + url.sliced(url.lastIndexOf(u'/'));
            co_await Dialogs::transfer(this, loc("Downloading.Label"), loc.f("DownloadingCatalog.Message", maker),
                                       [url, file, maker](std::function<void(int)> progress, CancelToken token) -> Task<Json> {
                                           co_await downloadPublic(url, file, {}, {}, progress, token);
                                           catalogs.insert(maker, co_await runInThread([maker, file] { return DriverPacks::readCatalog(maker, file); }));
                                           co_return Json();
                                       });
        }
        if (maker == m_catalogMaker)
            co_return;
        m_catalogMaker = maker;
        m_catalog = catalogs.value(maker);
        m_models->clear();
        m_search->clear();
        QList<QTreeWidgetItem *> rows;
        for (const CatalogPack &pack : std::as_const(m_catalog)) {
            auto *row = new QTreeWidgetItem({pack.model, pack.system, pack.size > 0 ? formatBytes(pack.size) : QString()});
            row->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            rows << row;
        }
        m_models->addTopLevelItems(rows);
        m_models->setColumnWidth(1, 220);
        m_modelNote->setVisible(maker == "Lenovo"_L1);
    }

    Task<> fetchPack()
    {
        const QTreeWidgetItem *row = m_models->currentItem();
        if (!row || row->isHidden() || !row->isSelected())
            throw AppError(loc("SelectModel.Message"));
        m_pack = m_catalog.at(m_models->indexOfTopLevelItem(m_models->currentItem()));
        const QString key = m_pack.url + u'|' + m_pack.model;
        if (key == m_contentKey)
            co_return;
        m_contentKey.clear();
        m_folder = std::make_unique<TemporaryFolder>();
        QString name = QUrl(m_pack.url).fileName();
        if (name.isEmpty() || name.startsWith(u'.'))
            name = u"pack"_s;
        const QString archive = m_folder->path() + u'/' + name;
        const QString target = m_folder->path() + "/p"_L1;
        const QString group = DriverTarget(m_pack.maker, m_pack.model).groupName;
        co_await Dialogs::transfer(this, loc("Downloading.Label"), loc.f("DownloadingPack.Message", group, m_pack.size > 0 ? u" (%1)"_s.arg(formatBytes(m_pack.size)) : QString()),
                                   [pack = m_pack, archive](std::function<void(int)> progress, CancelToken token) -> Task<Json> {
                                       co_await downloadPublic(pack.url, archive, pack.sha256, pack.md5, progress, token);
                                       co_return Json();
                                   });
        DriverPackContent content;
        co_await Dialogs::transfer(this, loc("Unpacking.Label"), loc.f("UnpackingFile.Message", name),
                                   [&content, pack = m_pack, archive, target](std::function<void(int)> progress, CancelToken token) -> Task<Json> {
                                       content = co_await runWork(progress, token, [=](const WorkControl &control) {
                                           DriverPacks::unpack(archive, target, pack.maker, control);
                                           QFile::remove(archive);
                                           return DriverPacks::readFolder(target, pack);
                                       });
                                       co_return Json();
                                   });
        use(content, key, m_pack.only32Bit, loc.f("SelectCategories.Message", group));
    }

    void use(const DriverPackContent &content, const QString &key, bool only32Bit, const QString &intro)
    {
        m_content = content;
        m_contentKey = key;
        m_with32Bit->setChecked(only32Bit);
        m_driversIntro->setText(intro);
        m_items->clear();
        m_items->setHeaderLabels({loc(m_fromFile->isChecked() ? "Computers.Label" : "Category.Label"), u"INF"_s});
        for (int i = 0; i < content.items.size(); ++i) {
            const DriverPackItem &item = content.items.at(i);
            m_items->add(Json{{u"index"_s, i}}, {item.name, QString::number(item.infFiles.size())}, true);
        }
    }

    QList<DriverPackItem> chosen() const
    {
        QList<DriverPackItem> items;
        const JsonList checked = m_items->checkedItems();
        for (const Json &row : checked)
            items << m_content.items.at(num(row, "index"));
        return items;
    }

    QString findGroup(const QString &name) const
    {
        for (const Json &group : m_groups) {
            if (sameText(str(group, "name"), name))
                return str(group, "name");
        }
        return {};
    }

    QString summary() const
    {
        const QList<DriverPackItem> items = chosen();
        QList<TargetPtr> targets;
        bool withoutGroup = false;
        for (const DriverPackItem &item : items) {
            if (!item.target)
                withoutGroup = true;
            else if (!targets.contains(item.target))
                targets << item.target;
        }
        qsizetype count = 0;
        const QList<DriverBatch> batches = DriverPacks::createBatches(items);
        for (const DriverBatch &batch : batches)
            count += batch.infFiles.size();
        QStringList lines{m_fromFile->isChecked() ? loc.f("PackFile.Label", m_file->text().trimmed()) : loc.f("PackOf.Label", items.first().target->groupName, m_pack.system),
                          loc.f("DriverCount.Label", int(count)),
                          loc.f("Architectures.Label", m_with32Bit->isChecked() ? u"x64, ARM64, x86"_s : u"x64, ARM64"_s),
                          loc.f("Enabled.Label", loc(m_enabled->isChecked() ? "Yes.Label" : "No.Label")),
                          {}};
        bool createsGroup = false;
        bool createsWithoutModel = false;
        if (!targets.isEmpty())
            lines << loc("DriverGroups.Label");
        for (const TargetPtr &target : std::as_const(targets)) {
            const bool isNew = findGroup(target->groupName).isEmpty();
            createsGroup = createsGroup || isNew;
            createsWithoutModel = createsWithoutModel || (isNew && target->models.isEmpty());
            lines << "    "_L1 + target->groupName + (isNew ? loc("New.Label") : QString());
        }
        lines << QString();
        if (createsGroup)
            lines << loc("GroupsOnlyApply.Message");
        if (createsWithoutModel)
            lines << loc("GroupsWithoutModel.Message");
        if (withoutGroup)
            lines << loc("DriversWithoutGroup.Message");
        return lines.join(u'\n').trimmed();
    }

    /// Sends the drivers in one archive for each set of groups, then follows the jobs.
    Task<> send()
    {
        const CancelToken token;
        beginWork(loc("btnCancel.Text"), [this, token] {
            setStopping();
            token.cancel();
        });
        QString failure;
        try {
            const QList<DriverBatch> batches = DriverPacks::createBatches(chosen());
            for (qsizetype i = 0; i < batches.size(); ++i) {
                m_part->setText(batches.size() > 1 ? loc.f("PartOf.Label", int(i + 1), int(batches.size())) : QString());
                co_await sendBatch(batches.at(i), token);
            }
        } catch (const Cancelled &) {
            failure = loc("Cancelled.Message");
        } catch (const std::exception &e) {
            failure = describeError(e);
        }
        for (const QString &id : std::as_const(m_unused))
            spawn(discardUpload(m_api, id));
        endWork();
        setFinished();
        m_part->clear();
        m_note->setText(loc("lblRunNote.Text"));
        co_await follow();
        showResult(failure);
        showPage(Done);
    }

    Task<> sendBatch(DriverBatch batch, CancelToken token)
    {
        const auto show = [this](const char *key) {
            const auto progress = [self = QPointer<PackWizard>(this), key](int percent) {
                if (!self)
                    return;
                self->m_stage->setText(loc.f(key, percent));
                self->m_progress->setValue(percent);
            };
            progress(0);
            return progress;
        };
        const TemporaryFolder folder;
        const QString zip = folder.path() + "/drivers.zip"_L1;
        co_await runWork(show("Packing.Label"), token, [root = m_content.root, files = batch.infFiles, zip](const WorkControl &control) { DriverPacks::pack(root, files, zip, control); });
        const Json upload = co_await m_api.upload(zip, show("Sending.Label"), token);
        const QString id = str(upload, "uploadId");
        m_unused << id;
        token.throwIfCancelled();
        QStringList names;
        for (const TargetPtr &target : std::as_const(batch.targets)) {
            QString name = findGroup(target->groupName);
            if (name.isEmpty()) {
                Json group = co_await m_api.post(u"api/driver-groups"_s, target->group(loc.f("GroupDescription.Message", m_content.name)));
                groupsCreated = true;
                name = has(group, "name") ? str(group, "name") : target->groupName;
                group.insert(u"name"_s, name);
                m_groups << group;
            }
            names << name;
        }
        const QStringList architectures = m_with32Bit->isChecked() ? QStringList{u"amd64"_s, u"arm64"_s, u"x86"_s} : QStringList{u"amd64"_s, u"arm64"_s};
        const Json request{{u"sourcePath"_s, QJsonValue::Null}, {u"architectures"_s, toArray(architectures)}, {u"driverGroups"_s, toArray(names)}, {u"enabled"_s, m_enabled->isChecked()}};
        jobs << co_await m_api.post(u"api/drivers/import"_s + Api::query({{"uploadId", id}}), request);
        m_unused.removeAll(id);
        for (const QString &name : std::as_const(names)) {
            if (!m_usedGroups.contains(name))
                m_usedGroups << name;
        }
    }

    Task<> follow()
    {
        while (!std::all_of(jobs.begin(), jobs.end(), ::isFinished)) {
            qint64 sum = 0;
            QString now;
            for (const Json &job : std::as_const(jobs)) {
                sum += ::isFinished(job) ? 100 : num(job, "progress");
                if (now.isEmpty() && !::isFinished(job))
                    now = has(job, "stage") ? str(job, "stage") : describe("JobStatus", str(job, "status"));
            }
            const int percent = int(sum / jobs.size());
            m_stage->setText(loc.f("ServerAdding.Label", now, percent));
            m_progress->setValue(percent);
            co_await delay(1000);
            for (qsizetype i = 0; i < jobs.size(); ++i) {
                if (::isFinished(jobs.at(i)))
                    continue;
                try {
                    const Json job = co_await m_api.job(str(jobs.at(i), "id"));
                    if (!job.isEmpty())
                        jobs[i] = job;
                    m_problem->clear();
                } catch (const std::exception &e) {
                    m_problem->setText(describeError(e));
                }
            }
        }
    }

    void showResult(const QString &failure)
    {
        ImportResult result;
        QStringList problems;
        if (!failure.isEmpty())
            problems << failure;
        for (const Json &job : std::as_const(jobs)) {
            if (succeeded(job))
                result.add(job);
            else
                problems << loc.f("ServerStoppedAddingDrivers.Message", has(job, "error") ? str(job, "error") : describe("JobStatus", str(job, "status")));
        }
        QStringList text;
        if (result.isEmpty()) {
            text << loc("NoDriversWereAdded.Message");
        } else {
            text << loc.f("DriversAdded.Message", int(result.imported.size()), int(result.duplicates.size()));
            if (!m_usedGroups.isEmpty())
                text << loc.f("GroupsUsed.Message", m_usedGroups.size() > 4 ? QString::number(m_usedGroups.size()) : m_usedGroups.join(", "_L1));
        }
        if (!m_enabled->isChecked() && !result.imported.isEmpty())
            text << loc("NewPackagesAreDisabled.Message");
        if (!result.skipped.isEmpty())
            text << loc("SomeFilesWereSkipped.Message");
        setLabelColor(m_done, !problems.isEmpty() || result.isEmpty() ? Theme::bad() : QColor());
        problems << text.join(u' ');
        m_done->setText(problems.join(u'\n'));
        const QString details = result.details(true);
        m_result->setPlainText(details);
        m_result->setVisible(!details.isEmpty());
    }

    Api &m_api;
    QRadioButton *m_fromFile;
    QLineEdit *m_file;
    QComboBox *m_maker;
    QLineEdit *m_search;
    QTreeWidget *m_models;
    QLabel *m_modelNote;
    QLabel *m_driversIntro;
    CheckList *m_items;
    QCheckBox *m_with32Bit;
    QCheckBox *m_enabled;
    QPlainTextEdit *m_summary;
    QLabel *m_stage;
    QLabel *m_part;
    QProgressBar *m_progress;
    QLabel *m_problem;
    QLabel *m_note;
    QLabel *m_done;
    QPlainTextEdit *m_result;

    QList<CatalogPack> m_catalog;
    QString m_catalogMaker;
    CatalogPack m_pack;
    std::unique_ptr<TemporaryFolder> m_folder;
    DriverPackContent m_content;
    QString m_contentKey;
    JsonList m_groups;
    QStringList m_unused;
    QStringList m_usedGroups;
};
}

bool addDriverPackWizard(QWidget *parent, Api &api, const QString &localFile, JsonList *jobs, bool *groupsCreated)
{
    PackWizard wizard(api, localFile, parent);
    wizard.exec();
    *jobs = wizard.jobs;
    *groupsCreated = wizard.groupsCreated;
    return !wizard.jobs.isEmpty() || wizard.groupsCreated;
}
