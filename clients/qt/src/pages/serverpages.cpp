#include "serverpages.h"

#include "clientpages.h"
#include "core/xmlfile.h"
#include "dialogs/show.h"
#include "driverpages.h"
#include "imagepages.h"
#include "pages.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTabWidget>
#include <QTcpSocket>
#include <QToolButton>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc overviewTexts("OverviewPage");
constexpr Loc multicastTexts("MulticastPage");
constexpr Loc jobTexts("JobsPage");
constexpr Loc settingTexts("SettingsPage");
constexpr Loc shellTexts("LinuxShell");

bool hasError(const Json &transmission)
{
    return !str(transmission, "lastError").isEmpty();
}

QString transmissionPath(const Json &transmission, const QString &rest = {})
{
    return "api/multicast/"_L1 + str(transmission, "id") + rest;
}

QString describeCriteria(const Json &t)
{
    QStringList parts;
    if (has(t, "startClientThreshold"))
        parts << multicastTexts.f("Clients.Label", num(t, "startClientThreshold"));
    if (has(t, "startTimeUtc"))
        parts << formatDate(when(t, "startTimeUtc"));
    return parts.size() == 2 ? multicastTexts.f("Or.Label", parts.at(0), parts.at(1)) : parts.join(QString());
}

QString describeSession(const Json &t)
{
    const JsonList streams = list(obj(t, "session"), "streams");
    if (streams.isEmpty())
        return str(t, "state") == "Active"_L1 && !hasError(t) ? multicastTexts("Preparing.Message") : QString();
    const QString text = str(streams.first(), "address") + u':' + str(streams.first(), "port");
    return streams.size() > 1 ? text + u" +%1"_s.arg(streams.size() - 1) : text;
}

QString describeSessionDetail(const Json &t)
{
    if (t.isEmpty())
        return {};
    if (hasError(t))
        return multicastTexts.f("SenderErrorStartRetries.Message", str(t, "lastError"));
    if (!has(t, "session"))
        return multicastTexts(str(t, "state") == "Active"_L1 ? "ExportingImageMulticastSessionStarts.Message" : "NoSessionTransmissionNotSending.Message");
    const Json session = obj(t, "session");
    QStringList streams;
    const JsonList all = list(session, "streams");
    for (const Json &s : all) {
        const qint64 rate = num(s, "rateKBps");
        streams << multicastTexts.f("At.Label", str(s, "index"), str(s, "address"), str(s, "port"),
                                    rate <= 0 ? multicastTexts("Unlimited.Label") : multicastTexts.f("KBps.Label", rate));
    }
    return multicastTexts.f("SessionBlocksBytesSHA256.Message", str(session, "sessionId"), formatBytes(num(session, "fileLength")), num(session, "totalBlocks"),
                            num(session, "blockSize"), str(session, "sha256"), streams.join("; "_L1),
                            multicastTexts(flag(session, "fallbackToUnicast") ? "On.Label" : "Off.Label"));
}

QWidget *scrollable(QWidget *content)
{
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidget(content);
    return area;
}
}

QColor jobStatusColor(const Json &job)
{
    const QString status = str(job, "status");
    return status == "Succeeded"_L1 ? Theme::good() : status == "Failed"_L1 ? Theme::bad() : Theme::warn();
}

Page *createPage(const QString &key, PageContext &context)
{
    const auto groupOf = [&key](const QString &prefix) { return key.startsWith(prefix) ? key.sliced(prefix.size()) : QString(); };
    if (const QString group = groupOf(PageContext::imageGroupKey({})); !group.isEmpty())
        return new ImagesPage(context, group);
    if (const QString group = groupOf(PageContext::driverGroupKey({})); !group.isEmpty())
        return new DriverGroupPage(context, group);
    if (key == "Overview"_L1)
        return new OverviewPage(context);
    if (key == "Settings"_L1)
        return new SettingsPage(context);
    if (key == "Jobs"_L1)
        return new JobsPage(context);
    if (key == "Multicast"_L1)
        return new MulticastPage(context);
    if (key == "ImageGroups"_L1)
        return new ImageGroupsPage(context);
    if (key == "DriverPackages"_L1)
        return new DriversPage(context);
    if (key == "DriverGroups"_L1)
        return new DriverGroupsPage(context);
    if (key == "Computers"_L1)
        return new ComputersPage(context);
    if (key == "Pending"_L1)
        return new PendingDevicesPage(context);
    if (key == "ClientLogs"_L1)
        return new ClientLogsPage(context);
    return nullptr;
}

OverviewPage::OverviewPage(PageContext &context)
    : Page(context)
    , m_lead(makeLabel(overviewTexts("lblLead.Text")))
    , m_attention(new QLabel)
    , m_server(new FieldsForm)
    , m_jobs(new ItemTable)
{
    const Loc &loc = overviewTexts;
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    m_lead->setFont(Theme::scaled(1.2));
    layout->addWidget(m_lead);

    auto *tiles = new QGridLayout;
    const QList<QWidget *> widgets{
        makeTile("imageGroups", loc("tileImageGroups.Caption"), u"folder"_s, u"ImageGroups"_s),
        makeTile("images", loc("tileImages.Caption"), u"media-optical drive-optical"_s, u"ImageGroups"_s),
        makeTile("driverPackages", loc("tileDriverPackages.Caption"), u"package-x-generic"_s, u"DriverPackages"_s),
        makeTile("driverGroups", loc("tileDriverGroups.Caption"), u"folder-development folder"_s, u"DriverGroups"_s),
        makeTile("computers", loc("tileComputers.Caption"), u"computer"_s, u"Computers"_s),
        makeTile("pendingDevices", loc("tilePending.Caption"), u"dialog-question question"_s, u"Pending"_s),
        makeTile("multicastTransmissions", loc("tileMulticast.Caption"), u"network-wired"_s, u"Multicast"_s),
    };
    for (int i = 0; i < widgets.size(); ++i) {
        tiles->addWidget(widgets.at(i), i / 4, i % 4);
        tiles->setColumnStretch(i % 4, 1);
    }
    layout->addLayout(tiles);

    auto *attention = new QGroupBox(loc("lblAttentionHeading.Text"));
    auto *attentionLayout = new QVBoxLayout(attention);
    m_attention->setTextFormat(Qt::RichText);
    m_attention->setWordWrap(true);
    m_attention->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    connect(m_attention, &QLabel::linkActivated, this, [this](const QString &key) { this->context().navigate(key); });
    attentionLayout->addWidget(m_attention);
    layout->addWidget(attention);

    auto *server = new QGroupBox(loc("lblServerHeading.Text"));
    auto *serverLayout = new QVBoxLayout(server);
    serverLayout->addWidget(m_server);
    layout->addWidget(server);

    auto *jobs = new QGroupBox(loc("lblJobsHeading.Text"));
    auto *jobsLayout = new QVBoxLayout(jobs);
    m_jobs->setKey("id");
    m_jobs->setEmptyText(loc("gridRecentJobs.EmptyText"));
    m_jobs->setMinimumHeight(170);
    m_jobs->setColumns({
        {loc("colCreated.HeaderText"), [](const Json &j) { return formatDate(when(j, "createdUtc")); }, [](const Json &j) { return when(j, "createdUtc"); }},
        {loc("colType.HeaderText"), [](const Json &j) { return describe("JobType", str(j, "type")); }},
        {loc("colDescription.HeaderText"), describeJob},
        {loc("colStatus.HeaderText"),
         [](const Json &j) {
             const QString status = describe("JobStatus", str(j, "status"));
             return isFinished(j) ? status : u"%1 %2%"_s.arg(status, str(j, "progress"));
         },
         {}, jobStatusColor},
    });
    jobsLayout->addWidget(m_jobs);
    layout->addWidget(jobs, 1);
    connect(m_jobs, &ItemTable::itemActivated, this, [this] { this->context().navigate(u"Jobs"_s); });
    body()->addWidget(scrollable(content), 1);

    addAdminAction(loc("btnAddImages.Text"), u"media-optical list-add"_s, Always, [this]() -> Task<> {
        co_await addImages({});
        this->context().imageGroupsChanged(co_await api().getList(u"api/image-groups"_s));
    });
    addAdminAction(loc("btnImportDrivers.Text"), u"package-x-generic list-add"_s, Always, [this] { return addDrivers(); });
    addAdminAction(loc("btnAddComputer.Text"), u"computer list-add"_s, Always, [this] { return addComputer(); });
    addAdminAction(loc("btnNewTransmission.Text"), u"network-wired list-add"_s, Always, [this] { return newTransmission(); });
    addPageSeparator();
    addAdminAction(loc("btnReconcile.Text"), u"checkmark dialog-ok-apply"_s, Always, [this] { return reconcile(); });
    m_openImages = addPageAction(loc("btnOpenImagesShare.Text"), u"folder-remote folder"_s, Always, [this]() -> Task<> {
        openShare(m_imagesShare);
        co_return;
    });
    m_openDrivers = addPageAction(loc("btnOpenDriversShare.Text"), u"folder-remote folder"_s, Always, [this]() -> Task<> {
        openShare(m_driversShare);
        co_return;
    });
    m_openImages->setEnabled(false);
    m_openDrivers->setEnabled(false);
}

QStringList OverviewPage::topics() const
{
    return {u"imageGroups"_s, u"images"_s, u"drivers"_s, u"driverGroups"_s, u"computers"_s, u"pendingDevices"_s, u"multicast"_s, u"jobs"_s};
}

QWidget *OverviewPage::makeTile(const char *field, const QString &caption, const QString &icon, const QString &key)
{
    auto *tile = new QPushButton;
    tile->setAccessibleName(caption);
    tile->setMinimumHeight(64);
    auto *layout = new QHBoxLayout(tile);
    auto *picture = new QLabel;
    picture->setPixmap(Theme::icon(icon).pixmap(32));
    layout->addWidget(picture);
    auto *texts = new QVBoxLayout;
    texts->setSpacing(0);
    auto *count = new QLabel(u"-"_s);
    count->setFont(Theme::scaled(1.5));
    texts->addWidget(count);
    texts->addWidget(new QLabel(caption));
    layout->addLayout(texts, 1);
    const QList<QLabel *> labels = tile->findChildren<QLabel *>();
    for (QLabel *label : labels)
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(tile, &QPushButton::clicked, this, [this, key] { context().navigate(key); });
    m_tiles.append({field, count});
    return tile;
}

Task<> OverviewPage::load()
{
    const Loc &loc = overviewTexts;
    const Json status = co_await api().getObject(u"api/server"_s);
    const JsonList jobs = co_await api().getList(u"api/jobs?take=20"_s);
    const Json counts = obj(status, "counts");
    m_lead->setText(loc.f("ConnectedSDS.Message", str(status, "server"), str(status, "version")));
    for (const Tile &tile : std::as_const(m_tiles)) {
        const qint64 count = num(counts, tile.field);
        tile.count->setText(QLocale().toString(count));
        Theme::setTextColor(tile.count, count > 0 && qstrcmp(tile.field, "pendingDevices") == 0 ? Theme::warn() : QColor());
    }
    showAttention(counts, jobs);

    m_imagesShare = str(obj(status, "shares"), "images");
    m_driversShare = str(obj(status, "shares"), "drivers");
    m_openImages->setEnabled(!m_imagesShare.isEmpty());
    m_openDrivers->setEnabled(!m_driversShare.isEmpty());
    const QList<QPair<const char *, QString>> values{
        {"server", str(status, "server")},
        {"version", str(status, "version")},
        {"root", str(status, "root")},
        {"images", m_imagesShare},
        {"drivers", m_driversShare},
        {"pxeCore", str(obj(status, "folders"), "pxeCore")},
        {"data", str(status, "dataDirectory")},
        {"directory", loc(flag(status, "activeDirectory") ? "Enabled.Label" : "DisabledLocalDatabaseOnly.Label")},
    };
    if (!m_server->input("server")) {
        const QStringList captions{loc("lblServerCaption.Text"),      loc("lblVersionCaption.Text"), loc("lblRootCaption.Text"),          loc("lblImagesShareCaption.Text"),
                                   loc("lblDriversShareCaption.Text"), u"PXECORE"_s,                  loc("lblDataDirectoryCaption.Text"), loc("lblActiveDirectoryCaption.Text")};
        QList<Field> fields;
        for (qsizetype i = 0; i < values.size(); ++i)
            fields << Field::info(values.at(i).first, captions.at(i), values.at(i).second);
        m_server->setFields(fields);
    } else {
        for (const auto &[name, value] : values)
            m_server->setValue(name, value);
    }
    m_jobs->setItems(jobs.mid(0, 6));
}

void OverviewPage::showAttention(const Json &counts, const JsonList &jobs)
{
    const Loc &loc = overviewTexts;
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addDays(-1);
    JsonList failed = jobs;
    failed.removeIf([&cutoff](const Json &j) { return str(j, "status") != "Failed"_L1 || (has(j, "completedUtc") ? when(j, "completedUtc") : when(j, "createdUtc")) < cutoff; });
    const auto running = std::count_if(jobs.begin(), jobs.end(), [](const Json &j) { return !isFinished(j); });

    QStringList lines;
    const auto add = [&lines](const QString &text, const char *key, const QColor &color) {
        lines << u"<a href=\"%1\" style=\"color:%2\">%3</a>"_s.arg(QLatin1String(key), color.name(), text.toHtmlEscaped());
    };
    if (const qint64 pending = num(counts, "pendingDevices"); pending > 0)
        add(loc.f("DeviceSWaitingApproval.Label", pending), "Pending", Theme::warn());
    if (!failed.isEmpty())
        add(loc.f("JobSFailedLast24.Message", int(failed.size()), str(failed.first(), "description")), "Jobs", Theme::bad());
    if (running > 0)
        add(loc.f("JobSRunning.Label", int(running)), "Jobs", palette().color(QPalette::Link));
    if (num(counts, "imageGroups") == 0)
        add(loc("NoImageGroupYetCreate.Message"), "ImageGroups", palette().color(QPalette::WindowText));
    if (lines.isEmpty())
        lines << u"<span style=\"color:%1\">%2</span>"_s.arg(Theme::good().name(), loc("NothingNeedsAttention.Message").toHtmlEscaped());
    const QString text = lines.join("<br>"_L1);
    if (m_attention->text() != text)
        m_attention->setText(text);
}

void OverviewPage::openShare(const QString &path)
{
    // \\server\images is smb://server/images for the file managers of Linux.
    QUrl url;
    url.setScheme(u"smb"_s);
    const QStringList parts = path.split(u'\\', Qt::SkipEmptyParts);
    url.setHost(parts.value(0));
    url.setPath(u'/' + parts.mid(1).join(u'/'));
    if (!QDesktopServices::openUrl(url))
        throw AppError(Loc("AboutDialog").f("CouldNotOpen.Label", url.toString(), path));
}

Task<> OverviewPage::reconcile()
{
    const Loc &loc = overviewTexts;
    if (!confirm(loc("btnReconcile.Text"), loc("CompareDatabaseIMAGESDRIVERSFolders.Message")))
        co_return;
    const Json report = co_await api().post(u"api/server/reconcile"_s);
    co_await load();
    static constexpr std::pair<const char *, const char *> sections[] = {
        {"ImageGroupsImported.Label", "groupsImported"},      {"ImageGroupsRecreated.Label", "groupsRecreated"},   {"ImagesImported.Label", "imagesImported"},
        {"ImagesMissing.Label", "imagesMissing"},             {"ImagesRestored.Label", "imagesRestored"},          {"DriverPackagesImported.Label", "driversImported"},
        {"DriverPackagesMissing.Label", "driversMissing"},    {"DriverFoldersIgnored.Label", "driverFoldersIgnored"}, {"Errors.Label", "errors"},
    };
    QString text;
    for (const auto &[title, name] : sections) {
        const QStringList items = strs(report, name);
        text += u"%1: %2\n"_s.arg(loc(title)).arg(items.size());
        for (const QString &item : items)
            text += "    "_L1 + item + u'\n';
    }
    Dialogs::showText(window(), loc("ConsistencyReport.Label"), text);
    notify(loc("ConsistencyCheckFinished.Message"));
}

MulticastPage::MulticastPage(PageContext &context)
    : Page(context)
    , m_transmissions(new ItemTable)
    , m_clients(new ItemTable)
    , m_clientsTitle(makeLabel())
    , m_session(makeLabel())
{
    const Loc &loc = multicastTexts;
    body()->addWidget(makeLabel(loc("lblLead.Text"), true));
    m_transmissions->setKey("id");
    m_transmissions->setEmptyText(loc("gridTransmissions.EmptyText"));
    m_transmissions->setColumns({
        {loc("colName.HeaderText"), [](const Json &t) { return str(t, "name"); }},
        {loc("colImage.HeaderText"), [](const Json &t) { return has(t, "imageName") ? str(t, "imageName") : multicastTexts("UnknownImage.Label"); }},
        {loc("colType.HeaderText"), [](const Json &t) { return describe("MulticastType", str(t, "type")); }},
        {loc("colState.HeaderText"), [](const Json &t) { return describe("MulticastState", str(t, "state")); }, {},
         [](const Json &t) { return hasError(t) || str(t, "state") == "Stopped"_L1 ? Theme::bad() : str(t, "state") == "Active"_L1 ? Theme::good() : Theme::warn(); }},
        {loc("colCriteria.HeaderText"), describeCriteria},
        {loc("colClients.HeaderText"), [](const Json &t) { return str(t, "connectedClients"); }},
        {loc("colSession.HeaderText"), describeSession, {}, {}, true},
        {loc("colActivated.HeaderText"), [](const Json &t) { return formatDate(when(t, "activatedUtc")); }, [](const Json &t) { return when(t, "activatedUtc"); }},
        {loc("colError.HeaderText"), [](const Json &t) { return str(t, "lastError"); }, {}, [](const Json &) { return Theme::bad(); }},
    });
    m_clients->setKey("id");
    m_clients->setEmptyText(loc("gridClients.EmptyText"));
    m_clients->setColumns({
        {loc("colClientMac.HeaderText"), [](const Json &c) { return str(c, "macAddress"); }, {}, {}, true},
        {u"IP"_s, [](const Json &c) { return str(c, "ipAddress"); }},
        {loc("colComputer.HeaderText"), [](const Json &c) { return str(c, "computerName"); }},
        {loc("colPercent.HeaderText"), [](const Json &c) { return str(c, "percentComplete") + u'%'; }},
        {loc("colStream.HeaderText"), [](const Json &c) { return str(c, "stream"); }},
        {loc("colJoined.HeaderText"), [](const Json &c) { return formatDate(when(c, "joinedUtc")); }, [](const Json &c) { return when(c, "joinedUtc"); }},
        {loc("colLeft.HeaderText"), [](const Json &c) { return formatDate(when(c, "leftUtc")); }, [](const Json &c) { return when(c, "leftUtc"); }},
        {loc("colReason.HeaderText"), [](const Json &c) { return str(c, "disconnectReason"); }, {}, [](const Json &) { return Theme::bad(); }},
    });

    auto *splitter = new QSplitter(Qt::Vertical);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(m_transmissions);
    auto *lower = new QWidget;
    auto *lowerLayout = new QVBoxLayout(lower);
    lowerLayout->setContentsMargins(0, 0, 0, 0);
    m_clientsTitle->setFont(Theme::scaled(1.0));
    lowerLayout->addWidget(m_clientsTitle);
    lowerLayout->addWidget(m_session);
    lowerLayout->addWidget(m_clients, 1);
    splitter->addWidget(lower);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    body()->addWidget(splitter, 1);

    addAdminAction(loc("btnNew.Text"), u"list-add"_s, Always, [this] { return newTransmission(); }, QKeySequence(u"Ctrl+N"_s));
    addPageSeparator();
    m_start = addAdminAction(loc("btnStart.Text"), u"media-playback-start"_s, Selection, [this] { return start(); });
    m_stop = addAdminAction(loc("btnStop.Text"), u"media-playback-stop"_s, Selection, [this] { return stop(); });
    addAdminAction(loc("btnDelete.Text"), u"edit-delete"_s, Selection, [this] { return removeSelected(); }, QKeySequence(Qt::Key_Delete));
    addPageSeparator();
    m_disconnect = addAdminAction(loc("btnDisconnect.Text"), u"network-disconnect"_s, Always, [this] { return disconnectClients(); });
    setTable(m_transmissions);
    if (m_disconnect)
        m_clients->addAction(m_disconnect);
    connect(m_clients, &ItemTable::selectionChangedByAny, this, &MulticastPage::updateClientActions);
    // The list has no clients in it; the single transmission does.
    connect(m_transmissions, &QAbstractItemView::clicked, this, [this] {
        if (m_transmissions->selectionCount() == 1)
            reload();
    });
}

JsonList MulticastPage::startable() const
{
    JsonList transmissions = m_transmissions->selectedItems();
    transmissions.removeIf([](const Json &t) { return str(t, "state") == "Active"_L1 && !hasError(t); });
    return transmissions;
}

JsonList MulticastPage::stoppable() const
{
    JsonList transmissions = m_transmissions->selectedItems();
    transmissions.removeIf([](const Json &t) { return str(t, "state") != "Active"_L1; });
    return transmissions;
}

JsonList MulticastPage::connectedClients() const
{
    JsonList clients = m_clients->selectedItems();
    clients.removeIf([](const Json &c) { return has(c, "leftUtc"); });
    return clients;
}

void MulticastPage::selectionChanged()
{
    const Loc &loc = multicastTexts;
    const Json selected = m_transmissions->selectedItem();
    if (m_start) {
        const JsonList toStart = startable();
        const bool retry = !toStart.isEmpty() && std::all_of(toStart.begin(), toStart.end(), [](const Json &t) { return str(t, "state") == "Active"_L1; });
        m_start->setEnabled(!toStart.isEmpty());
        m_start->setText(loc(retry ? "Retry.Label" : "btnStart.Text"));
        m_stop->setEnabled(!stoppable().isEmpty());
    }
    m_clients->setItems(list(selected, "clients"));
    m_clientsTitle->setText(!selected.isEmpty()                        ? loc.f("Clients2.Label", str(selected, "name"))
                                : m_transmissions->selectionCount() > 1 ? loc("SelectSingleTransmissionSeeClients.Message")
                                                                        : loc("lblClients.Text"));
    m_session->setText(describeSessionDetail(selected));
    m_session->setVisible(!m_session->text().isEmpty());
    Theme::setTextColor(m_session, hasError(selected) ? Theme::bad() : QColor());
}

void MulticastPage::updateClientActions()
{
    if (m_disconnect)
        m_disconnect->setEnabled(!connectedClients().isEmpty());
}

Task<> MulticastPage::load()
{
    JsonList transmissions = co_await api().getList(u"api/multicast"_s);
    const Json selected = m_transmissions->selectedItem();
    if (!selected.isEmpty()) {
        for (Json &transmission : transmissions) {
            if (num(transmission, "id") == num(selected, "id")) {
                transmission = co_await api().getObject(transmissionPath(selected));
                break;
            }
        }
    }
    m_transmissions->setItems(transmissions);
}

Task<> MulticastPage::start()
{
    const JsonList transmissions = startable();
    const auto work = [this](Json transmission) -> Task<> {
        const Json started = co_await api().post(transmissionPath(transmission, u"/start"_s));
        if (hasError(started))
            throw AppError(str(started, "lastError"));
    };
    co_await runBatch(transmissions, [](const Json &t) { return str(t, "name"); }, work, countText(transmissions.size(), u"Transmission.Started"_s));
}

Task<> MulticastPage::stop()
{
    const JsonList transmissions = stoppable();
    const auto work = [this](Json transmission) -> Task<> { co_await api().post(transmissionPath(transmission, u"/stop"_s)); };
    co_await runBatch(transmissions, [](const Json &t) { return str(t, "name"); }, work, countText(transmissions.size(), u"Transmission.Stopped"_s));
}

Task<> MulticastPage::removeSelected()
{
    const JsonList transmissions = m_transmissions->selectedItems();
    if (!confirm(multicastTexts(transmissions.size() == 1 ? "DeleteTransmission.Label" : "DeleteTransmissions.Label"), askAbout(u"Transmission.Delete"_s, namesOf(transmissions))))
        co_return;
    const auto work = [this](Json transmission) -> Task<> { co_await api().remove(transmissionPath(transmission)); };
    co_await runBatch(transmissions, [](const Json &t) { return str(t, "name"); }, work, countText(transmissions.size(), u"Transmission.Deleted"_s));
}

Task<> MulticastPage::disconnectClients()
{
    const Json transmission = m_transmissions->selectedItem();
    const JsonList clients = connectedClients();
    if (transmission.isEmpty() || clients.isEmpty())
        co_return;
    const auto work = [this, transmission](Json client) -> Task<> { co_await api().remove(transmissionPath(transmission, "/clients/"_L1 + str(client, "id"))); };
    co_await runBatch(clients, [](const Json &c) { return has(c, "computerName") ? str(c, "computerName") : str(c, "macAddress"); }, work,
                      countText(clients.size(), u"Client.Disconnected"_s));
}

JobsPage::JobsPage(PageContext &context)
    : Page(context)
    , m_jobs(new ItemTable)
{
    const Loc &loc = jobTexts;
    body()->addWidget(makeLabel(loc("lblLead.Text"), true));
    m_jobs->setKey("id");
    m_jobs->setEmptyText(loc("gridJobs.EmptyText"));
    m_jobs->setColumns({
        {loc("colCreated.HeaderText"), [](const Json &j) { return formatDate(when(j, "createdUtc")); }, [](const Json &j) { return when(j, "createdUtc"); }},
        {loc("colType.HeaderText"), [](const Json &j) { return describe("JobType", str(j, "type")); }},
        {loc("colDescription.HeaderText"), describeJob},
        {loc("colStatus.HeaderText"), [](const Json &j) { return describe("JobStatus", str(j, "status")); }, {}, jobStatusColor},
        {loc("colProgress.HeaderText"), describeJobProgress, [](const Json &j) { return num(j, "progress"); }},
        {loc("colRequestedBy.HeaderText"), [](const Json &j) { return str(j, "requestedBy"); }},
        {loc("colCompleted.HeaderText"), [](const Json &j) { return formatDate(when(j, "completedUtc")); }, [](const Json &j) { return when(j, "completedUtc"); }},
    });
    body()->addWidget(m_jobs, 1);

    const auto show = [this]() -> Task<> {
        showJobs(window(), api(), m_jobs->selectedItems());
        co_return;
    };
    addPageAction(loc("btnDetails.Text"), u"document-properties"_s, Selection, show, QKeySequence(u"Alt+Return"_s));
    m_download = addPageAction(loc("btnDownload.Text"), u"download folder-download document-save"_s, Single, [this] {
        const Json job = m_jobs->selectedItem();
        return downloadJobFile(job, str(jobResult(job).toObject(), "name"));
    }, QKeySequence(u"Ctrl+S"_s));
    addPageSeparator();
    m_automatic = addPageAction(loc("btnAutoRefresh.Text"), u"view-refresh"_s, Always, [this]() -> Task<> {
        if (m_automatic->isChecked())
            co_await load();
    });
    m_automatic->setCheckable(true);
    m_automatic->setChecked(true);
    setTable(m_jobs);
    connect(m_jobs, &ItemTable::itemActivated, this, [this, show] { runAction(show); });
}

QStringList JobsPage::topics() const
{
    return m_automatic->isChecked() ? QStringList{u"jobs"_s} : QStringList();
}

Task<> JobsPage::load()
{
    co_await loadRows(m_jobs, u"api/jobs?take=100"_s);
}

void JobsPage::selectionChanged()
{
    if (!m_download)
        return;
    const Json job = m_jobs->selectedItem();
    m_download->setEnabled(isAdmin() && succeeded(job) && str(job, "type") == "ExportImage"_L1 && flag(jobResult(job).toObject(), "staged"));
}

SettingsPage::SettingsPage(PageContext &context)
    : Page(context)
    , m_tabs(new QTabWidget)
    , m_response(new FieldsForm)
    , m_naming(new FieldsForm)
    , m_logging(new FieldsForm)
    , m_multicast(new FieldsForm)
    , m_console(new FieldsForm)
    , m_consolePage(new QWidget)
    , m_consoleState(makeLabel())
    , m_consoleLink(new QLabel)
    , m_architecture(new QComboBox)
    , m_unattendState(makeLabel())
{
    const Loc &loc = settingTexts;
    const auto addTab = [this](const QString &title, FieldsForm *form) {
        auto *page = new QWidget;
        auto *layout = new QVBoxLayout(page);
        layout->addWidget(form);
        layout->addStretch(1);
        m_tabs->addTab(scrollable(page), title);
    };
    addTab(loc("tpClientResponse.Text"), m_response);
    addTab(loc("tpNaming.Text"), m_naming);
    addTab(loc("tpLogging.Text"), m_logging);
    addTab(loc("tpMulticast.Text"), m_multicast);

    auto *consoleLayout = new QVBoxLayout(m_consolePage);
    auto *heading = makeLabel(loc("lblWebConsoleHeading.Text"));
    heading->setFont(Theme::scaled(1.2));
    consoleLayout->addWidget(heading);
    consoleLayout->addWidget(makeLabel(loc("lblWebConsoleInfo.Text")));
    consoleLayout->addWidget(m_console);
    consoleLayout->addWidget(m_consoleState);
    m_consoleLink->setTextFormat(Qt::RichText);
    m_consoleLink->setOpenExternalLinks(true);
    m_consoleLink->setTextInteractionFlags(Qt::TextBrowserInteraction);
    consoleLayout->addWidget(m_consoleLink);
    consoleLayout->addWidget(makeLabel(loc("lblWebConsoleNote.Text"), true));
    consoleLayout->addStretch(1);
    m_consolePage->hide();

    auto *unattend = new QWidget;
    auto *unattendLayout = new QVBoxLayout(unattend);
    unattendLayout->addWidget(makeLabel(loc("lblUnattendHint.Text")));
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(loc("lblArchitecture.Text") + u':'));
    m_architecture->addItems(Values::Architectures);
    m_architecture->setCurrentText(u"amd64"_s);
    row->addWidget(m_architecture);
    if (isAdmin()) {
        auto *select = new QPushButton(Theme::icon(u"document-open"_s), Dialogs::plain(loc("btnEditUnattend.Text")));
        m_removeUnattend = new QPushButton(Theme::icon(u"edit-delete"_s), loc("btnRemoveUnattend.Text"));
        m_removeUnattend->setEnabled(false);
        row->addWidget(select);
        row->addWidget(m_removeUnattend);
        connect(select, &QPushButton::clicked, this, [this] {
            const QString architecture = m_architecture->currentText();
            const QString file = QFileDialog::getOpenFileName(window(), settingTexts.f("SelectClientUnattendFile.Message", architecture), {},
                                                              Dialogs::fileFilter(settingTexts("UnattendFilesXmlXmlAll.Message")));
            if (!file.isEmpty())
                runAction([this, architecture, file] { return setUnattend(architecture, file); });
        });
        connect(m_removeUnattend, &QPushButton::clicked, this, [this] {
            const QString architecture = m_architecture->currentText();
            if (!confirm(settingTexts("tpUnattend.Text"), settingTexts.f("RemoveClientUnattend.Question", architecture)))
                return;
            runAction([this, architecture]() -> Task<> {
                co_await api().setXml("api/server/client-unattend/"_L1 + architecture, {});
                co_await showUnattendState();
                notify(settingTexts.f("ClientUnattendRemoved.Message", architecture));
            });
        });
        acceptFileDrops(unattend, {u".xml"_s}, [this](const QString &file) {
            const QString architecture = m_architecture->currentText();
            if (confirm(settingTexts("tpUnattend.Text"), settingTexts.f("UseAsClientUnattend.Message", QFileInfo(file).fileName(), architecture)))
                runAction([this, architecture, file] { return setUnattend(architecture, file); });
        });
    }
    row->addStretch(1);
    unattendLayout->addLayout(row);
    unattendLayout->addWidget(m_unattendState);
    unattendLayout->addStretch(1);
    m_tabs->addTab(unattend, loc("tpUnattend.Text"));
    connect(m_architecture, &QComboBox::currentIndexChanged, this, [this] {
        m_unattendState->clear();
        runAction([this] { return showUnattendState(); });
    });
    body()->addWidget(m_tabs, 1);

    addAdminAction(loc("btnSave.Text"), u"document-save"_s, Always, [this] { return save(); }, QKeySequence(u"Ctrl+S"_s));
    addAdminAction(loc("btnReload.Text"), u"edit-undo document-revert"_s, Always, [this]() -> Task<> {
        if (!hasEdits() || confirm(shellTexts("Unsaved.Label"), shellTexts("DiscardEdits.Message")))
            co_await load();
    });
}

Json SettingsPage::formValues() const
{
    Json values;
    for (const FieldsForm *form : {m_response, m_naming, m_logging, m_multicast, m_console}) {
        const Json part = form->toJson();
        for (auto it = part.begin(); it != part.end(); ++it)
            values.insert(it.key(), it.value());
    }
    return values;
}

bool SettingsPage::hasEdits() const
{
    if (!isAdmin() || m_settings.isEmpty())
        return false;
    try {
        return formValues() != m_shownValues;
    } catch (const AppError &) {
        return true;
    }
}

Task<bool> SettingsPage::saveEdits()
{
    co_return co_await attempt([this] { return save(); });
}

Task<> SettingsPage::load()
{
    m_settings = co_await api().getObject(u"api/server/settings"_s);
    showSettings();
    co_await showUnattendState();
    co_await showConsoleState(false);
}

void SettingsPage::showSettings()
{
    const Loc &loc = settingTexts;
    const auto text = [this](const char *name, const QString &label) { return Field::text(name, label, field(m_settings, name)); };
    const auto number = [this](const char *name, const QString &label) { return Field::number(name, label, field(m_settings, name)); };
    const auto check = [this](const char *name, const QString &label) { return Field::check(name, label, flag(m_settings, name)); };
    const auto choice = [this](const char *name, const QString &label, const char *kind, const QStringList &values) {
        return Field::choice(name, label, describeAll(kind, values), field(m_settings, name));
    };
    m_response->setFields({
        choice("responsePolicy", loc("ResponsePolicy.Label"), "ResponsePolicy", Values::ResponsePolicies),
        check("requireApprovalForUnknown", loc("RequireApprovalUnknownClients.Label")),
        number("pendingPollIntervalSeconds", loc("PendingPollIntervalS.Label")),
        number("pendingMaxRetries", loc("PendingMaxRetries.Label")),
        number("pendingRecordRetentionDays", loc("KeepDecidedRecordsDays.Label")),
        text("pendingMessage", loc("PendingMessage.Label")),
    });
    m_naming->setFields({
        text("namingPolicy", loc("NamingPolicyFirstLastUsername.Message")),
        choice("accountLocation", loc("ComputerAccountLocation.Label"), "AccountLocation", Values::AccountLocations),
        text("domain", loc("Domain.Label")),
        text("organizationalUnit", loc("OUSpecific.Label")),
        check("joinDomain", loc("JoinClientsDomain.Label")),
        choice("defaultJoinRights", loc("DefaultJoinRights.Label"), "JoinRights", Values::JoinRights),
        text("defaultJoinUser", loc("DefaultJoinUser.Label")),
        text("defaultBootProgram", loc("DefaultBootProgram.Label")),
    });
    m_logging->setFields({
        check("clientLoggingEnabled", loc("ClientLoggingEnabled.Label")),
        choice("clientLoggingLevel", loc("Level.Label"), "LogLevel", Values::ClientLogLevels),
        number("clientLogRetentionDays", loc("RetentionDays.Label")),
    });
    m_multicast->setFields({
        text("multicastAddressStart", loc("FirstAddress.Label")),
        text("multicastAddressEnd", loc("LastAddress.Label")),
        number("multicastPortStart", loc("FirstUDPPort.Label")),
        number("multicastPortEnd", loc("LastUDPPort.Label")),
        choice("multicastTransferMode", loc("TransferMode.Label"), "TransferMode", Values::TransferModes),
        number("multicastSlowClientThresholdKbps", loc("SlowClientThresholdKBps0.Message")),
        number("multicastMaxRateKbps", loc("FastestStreamRateKBps0.Message")),
        number("multicastTimeToLive", loc("TimeLive1LocalSubnet.Message")),
        check("multicastFallbackToUnicast", loc("FallBackUnicast.Label")),
    });
    // Older servers do not have this setting.
    if (has(m_settings, "webConsoleEnabled")) {
        m_console->setFields({check("webConsoleEnabled", loc("WebConsoleEnabled.Label"))});
        if (m_tabs->indexOf(m_consolePage) < 0)
            m_tabs->insertTab(4, m_consolePage, loc("tpWebConsole.Text"));
    }
    if (!isAdmin()) {
        for (FieldsForm *form : {m_response, m_naming, m_logging, m_multicast, m_console})
            form->setReadOnly();
    }
    m_shownValues = formValues();
}

Task<> SettingsPage::save()
{
    if (m_settings.isEmpty())
        co_return;
    // Settings this program does not know go back as they came.
    Json merged = m_settings;
    const Json values = formValues();
    for (auto it = values.begin(); it != values.end(); ++it)
        merged.insert(it.key(), it.value());
    const bool consoleBefore = flag(m_settings, "webConsoleEnabled");
    m_settings = co_await api().put(u"api/server/settings"_s, merged);
    showSettings();
    notify(settingTexts("SettingsSaved.Message"));
    co_await showConsoleState(flag(m_settings, "webConsoleEnabled") && !consoleBefore);
}

Task<> SettingsPage::showUnattendState()
{
    const QString architecture = m_architecture->currentText();
    const QString xml = co_await api().getXml("api/server/client-unattend/"_L1 + architecture);
    if (architecture != m_architecture->currentText())
        co_return;
    if (m_removeUnattend)
        m_removeUnattend->setEnabled(!xml.isEmpty());
    m_unattendState->setText(settingTexts(xml.isEmpty() ? "NoClientUnattendArchitecture.Message" : "ServerHasClientUnattend.Message"));
}

Task<> SettingsPage::setUnattend(QString architecture, QString file)
{
    co_await api().setXml("api/server/client-unattend/"_L1 + architecture, readXmlFile(file));
    co_await showUnattendState();
    notify(settingTexts.f("ClientUnattendSet.Message", architecture, QFileInfo(file).fileName()));
}

Task<bool> SettingsPage::consoleAnswers(int tries)
{
    for (int i = 0; i < tries; ++i) {
        if (i > 0)
            co_await delay(500);
        QTcpSocket socket;
        QTimer timeout;
        Completion<bool> answered;
        connect(&socket, &QTcpSocket::connected, &socket, [answered] { answered.complete(true); });
        connect(&socket, &QTcpSocket::errorOccurred, &socket, [answered] { answered.complete(false); });
        connect(&timeout, &QTimer::timeout, &timeout, [answered] { answered.complete(false); });
        timeout.start(2000);
        socket.connectToHost(context().serverHost, Endpoint::ConsolePort);
        const bool ok = co_await answered;
        if (ok)
            co_return true;
    }
    co_return false;
}

Task<> SettingsPage::showConsoleState(bool starting)
{
    if (!has(m_settings, "webConsoleEnabled"))
        co_return;
    const auto show = [this](const char *key, const QColor &color) {
        m_consoleState->setText(u"●  "_s + settingTexts(key));
        Theme::setTextColor(m_consoleState, color);
    };
    const bool enabled = flag(m_settings, "webConsoleEnabled");
    Endpoint console;
    console.host = context().serverHost;
    console.https = false;
    console.port = Endpoint::ConsolePort;
    m_consoleLink->setText(u"<a href=\"%1\">%1</a>"_s.arg(console.url().toHtmlEscaped()));
    m_consoleLink->setVisible(enabled);
    if (!enabled) {
        show("WebConsoleOff.Label", Theme::muted());
        co_return;
    }
    show("WebConsoleChecking.Label", Theme::muted());
    const bool answers = co_await consoleAnswers(starting ? 10 : 1);
    show(answers ? "WebConsoleOn.Label" : "WebConsoleNoAnswer.Message", answers ? Theme::good() : Theme::warn());
}
