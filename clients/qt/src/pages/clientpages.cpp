#include "clientpages.h"

#include "dialogs/show.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc computerTexts("ComputersPage");
constexpr Loc pendingTexts("PendingDevicesPage");
constexpr Loc logTexts("ClientLogsPage");

QString computerPath(const Json &computer, const QString &rest = {})
{
    return "api/computers/"_L1 + str(computer, "id") + rest;
}

QString pendingPath(const Json &device)
{
    return "api/pending-devices/"_L1 + str(device, "requestId");
}

/// MAC address of a device, or its GUID when it did not send one.
QString identify(const Json &device)
{
    return has(device, "macAddress") ? str(device, "macAddress") : str(device, "smbiosGuid");
}
}

ComputersPage::ComputersPage(PageContext &context)
    : Page(context)
    , m_computers(new ItemTable)
{
    const Loc &loc = computerTexts;
    body()->addWidget(makeLabel(loc("lblLead.Text"), true));
    m_search = addSearch(loc("NameMAC.Label"));
    auto *search = new QPushButton(loc("btnSearch.Text"));
    filterRow()->addWidget(search);
    connect(m_search, &QLineEdit::returnPressed, this, &Page::reload);
    connect(search, &QPushButton::clicked, this, &Page::reload);

    m_computers->setKey("id");
    m_computers->setEmptyText(loc("gridComputers.EmptyText"));
    m_computers->setColumns({
        {loc("colName.HeaderText"), [](const Json &c) { return str(c, "name"); }},
        {loc("colDescription.HeaderText"), [](const Json &c) { return str(c, "description"); }},
        {loc("colMac.HeaderText"), [](const Json &c) { return str(c, "macAddress"); }, {}, {}, true},
        {u"GUID"_s, [](const Json &c) { return str(c, "smbiosGuid"); }, {}, {}, true},
        {loc("colArch.HeaderText"), [](const Json &c) { return str(c, "architecture"); }},
        {loc("colDomain.HeaderText"),
         [](const Json &c) {
             const QString domain = !flag(c, "joinDomain") ? computerTexts("NoJoin.Label") : has(c, "domain") ? str(c, "domain") : computerTexts("Default.Label");
             return has(c, "organizationalUnit") ? domain + " / "_L1 + str(c, "organizationalUnit") : domain;
         }},
        {loc("colOrigin.HeaderText"), [](const Json &c) { return describe("ComputerOrigin", str(c, "origin")); }},
        {loc("colDirectory.HeaderText"),
         [](const Json &c) {
             const QString state = str(c, "directorySync");
             return computerTexts(state == "InSync"_L1 ? "Sync.Label" : state == "Failed"_L1 ? "Failed.Label" : "N.Label");
         },
         {},
         [](const Json &c) {
             const QString state = str(c, "directorySync");
             return state == "InSync"_L1 ? Theme::good() : state == "Failed"_L1 ? Theme::bad() : QColor();
         }},
        {loc("colLastSeen.HeaderText"), [](const Json &c) { return formatDate(when(c, "lastSeenUtc")); }, [](const Json &c) { return when(c, "lastSeenUtc"); }},
    });
    body()->addWidget(m_computers, 1);

    addAdminAction(loc("btnAdd.Text"), u"list-add"_s, Always, [this] { return addComputer(); }, QKeySequence(u"Ctrl+N"_s));
    addPageSeparator();
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Single, [this] { return showProperties(false); }, QKeySequence(u"Alt+Return"_s));
    addPageAction(loc("btnUnattend.Text"), u"text-xml application-xml text-x-generic"_s, Single, [this] { return showProperties(true); }, QKeySequence(u"Ctrl+U"_s));
    addAdminAction(loc("btnSync.Text"), u"folder-sync view-refresh"_s, Selection, [this] { return synchronize(); });
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    setTable(m_computers);
    connect(m_computers, &ItemTable::itemActivated, this, [this] { runAction([this] { return showProperties(false); }); });
}

Task<> ComputersPage::load()
{
    m_query = m_search->text().trimmed();
    return loadLive();
}

Task<> ComputersPage::loadLive()
{
    // GCC 14 crashes when a list with a member in it is part of a co_await.
    const QString path = u"api/computers"_s + Api::query({{"search", m_query}});
    co_await loadRows(m_computers, path);
}

Task<> ComputersPage::showProperties(bool unattend)
{
    if (!showComputerProperties(window(), api(), m_computers->selectedItem(), isAdmin(), unattend))
        co_return;
    notify(computerTexts("ComputerSaved.Message"));
    co_await load();
}

Task<> ComputersPage::synchronize()
{
    const JsonList computers = m_computers->selectedItems();
    const auto work = [this](Json computer) -> Task<> {
        const Json result = co_await api().post(computerPath(computer, u"/sync"_s));
        if (str(result, "directorySync") == "Failed"_L1)
            throw AppError(computerTexts.f("ActiveDirectorySynchronizationFailed.Label", str(result, "directoryError")));
    };
    co_await runBatch(computers, [](const Json &c) { return str(c, "name"); }, work, countText(computers.size(), u"Computer.Synchronized"_s));
}

Task<> ComputersPage::removeSelected()
{
    const JsonList computers = m_computers->selectedItems();
    const BatchResult result = deleteComputers(window(), api(), computers);
    if (result == BatchResult::Cancelled)
        co_return;
    if (result == BatchResult::Done)
        notify(countText(computers.size(), u"Computer.Deleted"_s));
    else
        showMessage(computerTexts("OnlySomeComputersWereDeleted.Message"), MessageBar::Warning);
    co_await load();
}

PendingDevicesPage::PendingDevicesPage(PageContext &context)
    : Page(context)
    , m_devices(new ItemTable)
    , m_status(new QComboBox)
{
    const Loc &loc = pendingTexts;
    body()->addWidget(makeLabel(loc("lblLead.Text"), true));
    m_status->addItem(loc("All.Label"), QString());
    for (const QString &status : Values::PendingStatuses)
        m_status->addItem(describe("PendingStatus", status), status);
    m_status->setCurrentIndex(1);
    filterRow()->addWidget(new QLabel(loc("lblStatus.Text") + u':'));
    filterRow()->addWidget(m_status);
    filterRow()->addStretch(1);
    connect(m_status, &QComboBox::currentIndexChanged, this, &Page::reload);

    m_devices->setKey("requestId");
    m_devices->setEmptyText(loc("gridDevices.EmptyText"));
    m_devices->setColumns({
        {loc("colRequest.HeaderText"), [](const Json &d) { return str(d, "requestId"); }},
        {loc("colMac.HeaderText"), [](const Json &d) { return str(d, "macAddress"); }, {}, {}, true},
        {u"GUID"_s, [](const Json &d) { return str(d, "smbiosGuid"); }, {}, {}, true},
        {loc("colArch.HeaderText"), [](const Json &d) { return str(d, "architecture"); }},
        {u"IP"_s, [](const Json &d) { return str(d, "ipAddress"); }},
        {loc("colReportedName.HeaderText"), [](const Json &d) { return str(d, "reportedName"); }},
        {loc("colStatus.HeaderText"), [](const Json &d) { return describe("PendingStatus", str(d, "status")); }, {},
         [](const Json &d) {
             const QString status = str(d, "status");
             return status == "Approved"_L1 ? Theme::good() : status == "Rejected"_L1 ? Theme::bad() : Theme::warn();
         }},
        {loc("colFirstSeen.HeaderText"), [](const Json &d) { return formatDate(when(d, "firstSeenUtc")); }, [](const Json &d) { return when(d, "firstSeenUtc"); }},
        {loc("colLastSeen.HeaderText"), [](const Json &d) { return formatDate(when(d, "lastSeenUtc")); }, [](const Json &d) { return when(d, "lastSeenUtc"); }},
        {loc("colDecided.HeaderText"),
         [](const Json &d) {
             if (!has(d, "decidedUtc"))
                 return QString();
             return pendingTexts.f("By.Label", formatDate(when(d, "decidedUtc")), str(d, "decidedBy"), has(d, "message") ? " - "_L1 + str(d, "message") : QString());
         },
         [](const Json &d) { return when(d, "decidedUtc"); }},
    });
    body()->addWidget(m_devices, 1);

    m_approve = addAdminAction(loc("btnApprove.Text"), u"dialog-ok-apply"_s, Selection, [this] { return approve(selectedPending(), false); }, QKeySequence(u"Ctrl+Return"_s));
    m_reject = addAdminAction(loc("btnReject.Text"), u"dialog-cancel"_s, Selection, [this] { return rejectSelected(); });
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    addPageSeparator();
    addAdminAction(loc("btnApproveAll.Text"), u"checkmark dialog-ok"_s, Always, [this] { return approve({}, true); });
    addAdminAction(loc("btnDeleteRecords.Text"), u"edit-clear-history edit-clear-all"_s, Always, [this] { return removeRecords(); });
    setTable(m_devices);
    connect(m_devices, &ItemTable::itemActivated, this, [this](const Json &device) { showPendingDevice(window(), device); });
}

bool PendingDevicesPage::canRefresh() const
{
    return Page::canRefresh() && !m_status->view()->isVisible();
}

JsonList PendingDevicesPage::selectedPending() const
{
    JsonList devices = m_devices->selectedItems();
    devices.removeIf([](const Json &d) { return str(d, "status") != "Pending"_L1; });
    return devices;
}

void PendingDevicesPage::selectionChanged()
{
    if (!m_approve)
        return;
    const bool pending = !selectedPending().isEmpty();
    m_approve->setEnabled(pending);
    m_reject->setEnabled(pending);
}

Task<> PendingDevicesPage::load()
{
    const QString status = m_status->currentData().toString();
    co_await loadRows(m_devices, u"api/pending-devices"_s + Api::query({{"status", status}}));
}

Task<> PendingDevicesPage::approve(JsonList devices, bool all)
{
    QString message;
    const BatchResult result = approveDevices(window(), api(), devices, all, &message);
    if (result == BatchResult::Cancelled)
        co_return;
    if (result == BatchResult::Done)
        notify(message);
    else
        showMessage(pendingTexts("OnlySomeRequestsWereApproved.Message"), MessageBar::Warning);
    co_await load();
}

Task<> PendingDevicesPage::rejectSelected()
{
    const JsonList devices = selectedPending();
    const BatchResult result = rejectDevices(window(), api(), devices);
    if (result == BatchResult::Cancelled)
        co_return;
    if (result == BatchResult::Done)
        notify(countText(devices.size(), u"Request.Rejected"_s));
    else
        showMessage(pendingTexts("OnlySomeRequestsWereRejected.Message"), MessageBar::Warning);
    co_await load();
}

Task<> PendingDevicesPage::removeSelected()
{
    const JsonList devices = m_devices->selectedItems();
    const bool one = devices.size() == 1;
    QStringList names;
    for (const Json &device : devices)
        names << (one ? u"%1 (%2)"_s.arg(str(device, "requestId"), identify(device)) : pendingTexts.f("Request.Label", str(device, "requestId"), identify(device)));
    if (!confirm(pendingTexts(one ? "DeleteRecord.Label" : "btnDeleteRecords.Text"), askAbout(u"Record.Delete"_s, names)))
        co_return;
    const auto work = [this](Json device) -> Task<> { co_await api().remove(pendingPath(device)); };
    co_await runBatch(devices, [](const Json &d) { return pendingTexts.f("Request2.Label", str(d, "requestId")); }, work, countText(devices.size(), u"Record.Deleted"_s));
}

Task<> PendingDevicesPage::removeRecords()
{
    const QString status = m_status->currentData().toString();
    const QString question = status.isEmpty() ? pendingTexts("DeleteEveryRecord.Message") : pendingTexts("DeleteEvery"_L1 + status + "Record.Message"_L1);
    if (!confirm(pendingTexts("DeleteDeviceRecords.Label"), question))
        co_return;
    const Json answer = co_await api().remove(u"api/pending-devices"_s + Api::query({{"status", status}}));
    notify(has(answer, "deleted") ? pendingTexts.f("DeletedRecordS.Message", num(answer, "deleted")) : pendingTexts("RecordsDeleted.Message"));
    co_await load();
}

ClientLogsPage::ClientLogsPage(PageContext &context)
    : Page(context)
    , m_logs(new ItemTable)
{
    const Loc &loc = logTexts;
    body()->addWidget(makeLabel(loc("lblLead.Text"), true));
    m_times = new FieldsForm({Field::dateTime("from", loc("From.Label")), Field::dateTime("to", loc("To.Label")), Field::text("mac", loc("MACAddress.Label"))});
    m_filters = new FieldsForm({Field::text("computer", loc("colComputer.HeaderText")),
                                Field::choice("level", loc("colLevel.HeaderText"), describeAll("LogLevel", Values::ClientLogLevels.mid(1)), {}, loc("Any.Label")),
                                Field::number("take", loc("MaxEntries.Label"), 200)});
    filterRow()->addWidget(m_times, 1);
    filterRow()->addSpacing(12);
    filterRow()->addWidget(m_filters, 1);
    auto *query = new QPushButton(Theme::icon(u"search edit-find"_s), loc("btnQuery.Text"));
    filterRow()->addWidget(query, 0, Qt::AlignBottom);
    connect(query, &QPushButton::clicked, this, &Page::reload);
    for (const auto &[form, name] : {std::pair{m_times, "mac"}, std::pair{m_filters, "computer"}, std::pair{m_filters, "take"}})
        connect(static_cast<QLineEdit *>(form->input(name)), &QLineEdit::returnPressed, this, &Page::reload);

    m_logs->setKey("id");
    m_logs->setEmptyText(loc("gridLogs.EmptyText"));
    m_logs->setColumns({
        {loc("colTime.HeaderText"), [](const Json &e) { return formatDate(when(e, "timestampUtc")); }, [](const Json &e) { return when(e, "timestampUtc"); }},
        {loc("colLevel.HeaderText"), [](const Json &e) { return describe("LogLevel", str(e, "level")); }, {},
         [](const Json &e) {
             const QString level = str(e, "level");
             return level == "Errors"_L1 ? Theme::bad() : level == "Warnings"_L1 ? Theme::warn() : QColor();
         }},
        {loc("colMac.HeaderText"), [](const Json &e) { return str(e, "macAddress"); }, {}, {}, true},
        {u"IP"_s, [](const Json &e) { return str(e, "ipAddress"); }},
        {loc("colComputer.HeaderText"), [](const Json &e) { return str(e, "computerName"); }},
        {loc("colPhase.HeaderText"), [](const Json &e) { return str(e, "phase"); }},
        {loc("colImage.HeaderText"), [](const Json &e) { return str(e, "imageName"); }},
        {loc("colMessage.HeaderText"), [](const Json &e) { return str(e, "message"); }},
    });
    body()->addWidget(m_logs, 1);
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Selection, [this]() -> Task<> {
        showDetails();
        co_return;
    }, QKeySequence(u"Alt+Return"_s));
    setTable(m_logs);
    connect(m_logs, &ItemTable::itemActivated, this, &ClientLogsPage::showDetails);
}

Task<> ClientLogsPage::load()
{
    const QJsonValue take = m_filters->value("take");
    m_query = Api::query({{"from", m_times->text("from")},
                          {"to", m_times->text("to")},
                          {"mac", m_times->text("mac")},
                          {"computer", m_filters->text("computer")},
                          {"level", m_filters->text("level")},
                          {"take", QString::number(take.toInt(200))}});
    co_await loadLive();
}

Task<> ClientLogsPage::loadLive()
{
    co_await loadRows(m_logs, u"api/client-logs"_s + m_query);
}

void ClientLogsPage::showDetails()
{
    const JsonList entries = m_logs->selectedItems();
    if (entries.size() == 1) {
        Dialogs::showText(window(), logTexts.f("LogEntry.Label", str(entries.first(), "id")), QString::fromUtf8(QJsonDocument(entries.first()).toJson()));
    } else if (!entries.isEmpty()) {
        QJsonArray array;
        for (const Json &entry : entries)
            array.append(entry);
        Dialogs::showText(window(), logTexts.f("LogEntries.Label", int(entries.size())), QString::fromUtf8(QJsonDocument(array).toJson()));
    }
}
