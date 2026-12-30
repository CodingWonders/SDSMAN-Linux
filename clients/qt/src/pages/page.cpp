#include "page.h"

#include "dialogs/show.h"

#include <QDrag>
#include <QFileDialog>
#include <QLineEdit>
#include <QMimeData>
#include <QProgressBar>
#include <QRegularExpression>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("SdsPage");
constexpr Loc itemTexts("Items");
}

Page::Page(PageContext &context)
    : m_context(context)
    , m_body(new QVBoxLayout)
    , m_messages(new MessageBar)
    , m_progress(new QProgressBar)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(3);
    QSizePolicy policy = m_progress->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    m_progress->setSizePolicy(policy);
    m_progress->hide();
    layout->addWidget(m_progress);
    m_body->setContentsMargins(6, 3, 6, 6);
    m_body->addWidget(m_messages);
    layout->addLayout(m_body, 1);
    m_waitDelay.setSingleShot(true);
    m_waitDelay.setInterval(400);
    connect(&m_waitDelay, &QTimer::timeout, m_progress, &QWidget::show);
}

QHBoxLayout *Page::filterRow()
{
    if (!m_filters) {
        m_filters = new QHBoxLayout;
        m_body->addLayout(m_filters);
    }
    return m_filters;
}

QLineEdit *Page::addSearch(const QString &placeholder)
{
    m_search = new QLineEdit;
    m_search->setPlaceholderText(placeholder);
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::icon(u"search edit-find"_s), QLineEdit::LeadingPosition);
    m_search->setMinimumWidth(220);
    filterRow()->addWidget(m_search, 1);
    return m_search;
}

void Page::setTable(ItemTable *table)
{
    m_table = table;
    table->addActions(m_actions);
    connect(table, &ItemTable::selectionChangedByAny, this, &Page::updateActions);
    updateActions();
}

QAction *Page::addPageAction(const QString &text, const QString &icon, Need need, std::function<Task<>()> work, const QKeySequence &shortcut)
{
    auto *action = new QAction(Theme::icon(icon), Dialogs::plain(text), this);
    if (!shortcut.isEmpty()) {
        action->setShortcut(shortcut);
        // Keys without Ctrl belong to the list; they must not work while the user is somewhere else.
        if (!(shortcut[0].keyboardModifiers() & Qt::ControlModifier))
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    }
    connect(action, &QAction::triggered, this, [this, work = std::move(work)] {
        if (m_waiting == 0)
            runAction(work);
    });
    addAction(action);
    m_actions << action;
    if (need != Always)
        m_requirements.append({action, need});
    return action;
}

QAction *Page::addAdminAction(const QString &text, const QString &icon, Need need, std::function<Task<>()> work, const QKeySequence &shortcut)
{
    return isAdmin() ? addPageAction(text, icon, need, std::move(work), shortcut) : nullptr;
}

void Page::addPageSeparator()
{
    if (m_actions.isEmpty() || m_actions.last()->isSeparator())
        return;
    auto *separator = new QAction(this);
    separator->setSeparator(true);
    m_actions << separator;
}

void Page::updateActions()
{
    const int count = m_table ? m_table->selectionCount() : 0;
    for (const Requirement &r : std::as_const(m_requirements))
        r.action->setEnabled(r.need == Single ? count == 1 : count > 0);
    selectionChanged();
}

void Page::focusSearch()
{
    if (m_search) {
        m_search->setFocus(Qt::ShortcutFocusReason);
        m_search->selectAll();
    }
}

void Page::focusList()
{
    if (m_table)
        m_table->setFocus();
}

Task<> Page::load()
{
    co_return;
}

Task<> Page::loadRows(ItemTable *table, QString path)
{
    const int load = ++m_loads[table];
    const JsonList rows = co_await api().getList(path);
    if (load == m_loads.value(table))
        table->setItems(rows);
}

void Page::reload()
{
    runAction([this] { return load(); });
}

Task<> Page::refresh()
{
    QString problem;
    try {
        co_await loadLive();
        if (m_passingError) {
            m_passingError = false;
            m_messages->clear();
        }
        co_return;
    } catch (const ApiError &e) {
        if (e.isConnectionFailure()) {
            m_context.connectionFailed();
            co_return;
        }
        problem = describeError(e);
    } catch (const std::exception &e) {
        problem = describeError(e);
    }
    showMessage(problem, MessageBar::Error);
    m_passingError = true;
}

void Page::runAction(std::function<Task<>()> action)
{
    spawn([](Page &self, std::function<Task<>()> work) -> Task<> { co_await self.attempt(std::move(work)); }(*this, std::move(action)));
}

Task<bool> Page::attempt(std::function<Task<>()> action)
{
    struct Waiting {
        QPointer<Page> page;
        explicit Waiting(Page *p)
            : page(p)
        {
            page->beginWait();
        }
        ~Waiting()
        {
            if (page)
                page->endWait();
        }
    };
    const QString before = m_messages->text();
    bool lost = false;
    QString problem;
    MessageBar::Kind kind = MessageBar::Error;
    try {
        const Waiting waiting(this);
        co_await action();
        // An error of an earlier attempt is over; a message of this one stays.
        if (m_messages->kind() == MessageBar::Error && m_messages->text() == before)
            m_messages->clear();
        co_return true;
    } catch (const Cancelled &) {
        problem = loc("Cancelled.Message");
        kind = MessageBar::Info;
    } catch (const ApiError &e) {
        problem = describeError(e);
        lost = e.isConnectionFailure();
    } catch (const std::exception &e) {
        problem = describeError(e);
    }
    showMessage(problem, kind);
    if (lost) {
        m_passingError = true;
        m_context.connectionFailed();
    }
    co_return false;
}

void Page::beginWait()
{
    if (++m_waiting == 1)
        m_waitDelay.start();
}

void Page::endWait()
{
    if (--m_waiting > 0)
        return;
    m_waitDelay.stop();
    m_progress->hide();
    if (m_retired)
        deleteLater();
}

void Page::retire()
{
    hide();
    setParent(nullptr);
    m_retired = true;
    if (m_waiting == 0)
        deleteLater();
}

void Page::showMessage(const QString &message, MessageBar::Kind kind)
{
    m_passingError = false;
    m_messages->showMessage(message, kind);
}

Task<> Page::runBatch(JsonList items, std::function<QString(const Json &)> describe, std::function<Task<>(Json)> work, QString done)
{
    QStringList failures;
    for (const Json &item : std::as_const(items)) {
        try {
            co_await work(item);
        } catch (const std::exception &e) {
            failures << (items.size() == 1 ? QString() : describe(item) + ": "_L1) + describeError(e);
        }
    }
    co_await load();
    if (!failures.isEmpty()) {
        if (items.size() > 1)
            failures.prepend(loc.f("Failed.Message", int(failures.size()), int(items.size())));
        throw AppError(failures.join(u'\n'));
    }
    notify(done);
}

Task<Json> Page::trackJob(Json job, QString title)
{
    const Json finished = co_await Dialogs::trackJob(window(), api(), job, title);
    if (finished.isEmpty() && !str(job, "id").isEmpty())
        notify(loc.f("RunningBackgroundSeeJobs.Message", title));
    else if (str(finished, "status") == "Failed"_L1)
        showMessage(loc.f("Failed.Label", title, str(finished, "error")), MessageBar::Error);
    co_return finished;
}

Task<JsonList> Page::trackJobs(JsonList jobs, QString title)
{
    JsonList finished;
    for (qsizetype i = 0; i < jobs.size(); ++i) {
        const Json result = co_await trackJob(jobs.at(i), jobs.size() == 1 ? title : loc.f("Of.Label", title, int(i + 1), int(jobs.size())));
        if (result.isEmpty())
            break;
        finished << result;
    }
    co_return finished;
}

Task<> Page::downloadJobFile(Json job, QString suggestedName)
{
    static const QRegularExpression separators(u"[/\\\\:*?\"<>|]"_s);
    QString name = suggestedName.isEmpty() ? u"export"_s : suggestedName.remove(separators);
    if (!name.endsWith(".wim"_L1, Qt::CaseInsensitive))
        name += ".wim"_L1;
    QString target = QFileDialog::getSaveFileName(window(), loc("SaveExportedImage.Label"), name, Dialogs::fileFilter(loc("WindowsImagesWimWimAll.Message")));
    if (target.isEmpty())
        co_return;
    co_await Dialogs::transfer(window(), loc("Downloading.Label"), loc.f("Saving.Message", QFileInfo(target).fileName()),
                               [this, id = str(job, "id"), target](std::function<void(int)> progress, CancelToken token) -> Task<Json> {
                                   co_await api().downloadJobFile(id, target, progress, token);
                                   co_return Json();
                               });
    notify(loc.f("Saved.Message", target));
}

Task<> Page::editAcl(QString title, QString path)
{
    const Json acl = co_await api().getObject(path);
    if (::editAcl(window(), api(), title, path, acl))
        notify(loc("PermissionsSaved.Message"));
}

QString Page::askAbout(const QString &question, const QStringList &names, const QString &note)
{
    constexpr qsizetype shown = 10;
    QString text;
    if (names.size() == 1) {
        text = itemTexts.f(question + ".One"_L1, names.first());
    } else {
        QStringList lines = names.size() > shown + 1 ? names.first(shown) : names;
        if (lines.size() < names.size())
            lines << itemTexts.f("More", int(names.size() - lines.size()));
        text = itemTexts.f(question + ".Many"_L1, int(names.size())) + "\n\n"_L1 + lines.join(u'\n');
    }
    return note.isEmpty() ? text : text + "\n\n"_L1 + note;
}

QString Page::countText(qsizetype count, const QString &what, const QString &detail)
{
    return itemTexts.f(what + (count == 1 ? ".One"_L1 : ".Many"_L1), int(count), detail);
}

QStringList Page::namesOf(const JsonList &items, const char *key)
{
    QStringList names;
    for (const Json &item : items)
        names << str(item, key);
    return names;
}

Task<> Page::addImages(QString group, QString localFile)
{
    Json job;
    if (!addImagesWizard(window(), api(), group, localFile, &job))
        co_return;
    if (!job.isEmpty() && !isFinished(job))
        notify(loc("ImagesAreBeingAddedBackground.Message"));
    else if (succeeded(job))
        notify(loc("ImagesAdded.Message"));
    co_await load();
}

Task<> Page::addDrivers(QString localFile)
{
    Json job;
    bool groupCreated = false;
    if (!addDriversWizard(window(), api(), localFile, &job, &groupCreated))
        co_return;
    if (!job.isEmpty() && !isFinished(job))
        notify(loc("DriversAreBeingAddedBackground.Message"));
    else if (succeeded(job))
        notify(loc("FinishedAddingDrivers.Message"));
    if (groupCreated)
        m_context.driverGroupsChanged(co_await api().getList(u"api/driver-groups"_s));
    co_await load();
}

Task<> Page::addDriverPack(QString localFile)
{
    JsonList jobs;
    bool groupsCreated = false;
    if (!addDriverPackWizard(window(), api(), localFile, &jobs, &groupsCreated))
        co_return;
    if (!std::all_of(jobs.begin(), jobs.end(), isFinished))
        notify(loc("DriversAreBeingAddedBackground.Message"));
    else if (!jobs.isEmpty() && std::all_of(jobs.begin(), jobs.end(), succeeded))
        notify(loc("FinishedAddingDrivers.Message"));
    if (groupsCreated)
        m_context.driverGroupsChanged(co_await api().getList(u"api/driver-groups"_s));
    co_await load();
}

Task<> Page::addComputer()
{
    if (!addComputerWizard(window(), api()))
        co_return;
    notify(loc("ComputerAdded.Message"));
    co_await load();
}

Task<> Page::newTransmission()
{
    const JsonList images = co_await api().getList(u"api/images"_s);
    if (images.isEmpty())
        throw AppError(loc("TransmissionNeedsInstallImageAdd.Message"));
    if (!createTransmission(window(), api(), images))
        co_return;
    notify(loc("TransmissionCreated.Message"));
    co_await load();
}

void Page::dragItems(ItemDrag drag)
{
    m_context.dragged = std::move(drag);
    auto *data = new QMimeData;
    data->setData(u"application/x-sdsman-items"_s, "items");
    auto *operation = new QDrag(this);
    operation->setMimeData(data);
    operation->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
    m_context.dragged.reset();
}

void Page::dragPackages(const QString &exceptGroup)
{
    const JsonList packages = m_table->selectedItems();
    const auto groupOf = [exceptGroup](const QString &key) {
        const QString prefix = PageContext::driverGroupKey({});
        const QString group = key.startsWith(prefix) ? key.sliced(prefix.size()) : QString();
        return sameText(group, exceptGroup) ? QString() : group;
    };
    dragItems({[packages, groupOf](const QString &key, bool) {
                   const QString group = groupOf(key);
                   const bool useful = !group.isEmpty() && std::any_of(packages.begin(), packages.end(), [&group](const Json &p) { return !strs(p, "groups").contains(group); });
                   return useful ? Qt::CopyAction : Qt::IgnoreAction;
               },
               [this, packages, groupOf](const QString &key, Qt::DropAction) {
                   runAction([this, packages, group = groupOf(key)]() -> Task<> {
                       co_await api().post("api/driver-groups/"_L1 + Api::seg(group) + "/packages"_L1, Json{{u"packageIds"_s, QJsonArray::fromStringList(namesOf(packages, "id"))}});
                       notify(countText(packages.size(), u"Package.AddedTo"_s, group));
                       co_await load();
                   });
               }});
}
