#include "mainwindow.h"

#include "accountpicture.h"
#include "core/format.h"
#include "dialogs/show.h"
#include "lockdialog.h"
#include "navigation.h"
#include "pages/pages.h"
#include "settingsmenu.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QWidgetAction>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("MainForm");
constexpr Loc own("LinuxShell");
}

MainWindow::MainWindow(Preferences &preferences)
    : m_preferences(preferences)
{
    resize(1240, 800);
    setMinimumSize(720, 480);
    if (!preferences.windowGeometry.isEmpty())
        restoreGeometry(preferences.windowGeometry);
    m_context.navigate = [this](const QString &key) { navigate(key); };
    m_context.imageGroupsChanged = [this](const JsonList &groups) { setGroups(true, groups); };
    m_context.driverGroupsChanged = [this](const JsonList &groups) { setGroups(false, groups); };
    m_context.connectionFailed = [this] {
        if (m_watcher)
            m_watcher->checkNow();
    };
    m_tick.setInterval(500);
    connect(&m_tick, &QTimer::timeout, this, &MainWindow::tick);
    m_sinceActivity.start();
    m_sinceRefresh.start();
    qApp->installEventFilter(this);
}

MainWindow::~MainWindow()
{
    closePage();
}

// ---------------------------------------------------------------- Window

void MainWindow::buildWindow()
{
    menuBar()->clear();
    delete m_toolBar;
    m_toolBar = addToolBar(loc("ToolsToolStripMenuItem.Text"));
    m_toolBar->setObjectName(u"pageToolBar"_s);
    m_toolBar->setMovable(false);
    m_toolBar->setContextMenuPolicy(Qt::PreventContextMenu);
    m_toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    m_splitter = new QSplitter;
    m_splitter->setChildrenCollapsible(false);
    m_tree = new NavigationTree(m_context);
    connect(m_tree, &NavigationTree::chosen, this, &MainWindow::navigate);
    m_splitter->addWidget(m_tree);

    auto *right = new QWidget;
    auto *layout = new QVBoxLayout(right);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *header = new QHBoxLayout;
    header->setContentsMargins(8, 4, 6, 4);
    m_path = new QLabel;
    m_path->setTextFormat(Qt::RichText);
    m_path->setFont(Theme::scaled(1.15));
    m_path->setMinimumWidth(100);
    m_path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    connect(m_path, &QLabel::linkActivated, this, &MainWindow::navigate);
    header->addWidget(m_path, 1);
    m_account = new QToolButton;
    m_account->setAutoRaise(true);
    m_account->setPopupMode(QToolButton::InstantPopup);
    m_account->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_account->setIconSize({28, 28});
    header->addWidget(m_account);
    layout->addLayout(header);

    m_linkBar = new QFrame;
    m_linkBar->setAutoFillBackground(true);
    auto *linkLayout = new QHBoxLayout(m_linkBar);
    linkLayout->setContentsMargins(8, 4, 8, 4);
    m_linkText = makeLabel();
    m_linkButton = new QPushButton;
    linkLayout->addWidget(m_linkText, 1);
    linkLayout->addWidget(m_linkButton);
    connect(m_linkButton, &QPushButton::clicked, this, [this] {
        if (m_link == Link::Ended)
            leave([this] { spawn(signOut(true)); });
        else if (m_watcher)
            m_watcher->checkNow();
    });
    layout->addWidget(m_linkBar);
    m_pageArea = new QVBoxLayout;
    layout->addLayout(m_pageArea, 1);
    m_splitter->addWidget(right);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({230, 1000});
    if (!m_preferences.splitterState.isEmpty())
        m_splitter->restoreState(m_preferences.splitterState);
    setCentralWidget(m_splitter);
    buildMenus();
    setLink(m_link);
}

QAction *MainWindow::addPageLink(QMenu *menu, const char *text, const QString &key, const QString &icon)
{
    return menu->addAction(Theme::icon(icon), loc(text), this, [this, key] { navigate(key); });
}

void MainWindow::buildMenus()
{
    const auto add = [this](QMenu *menu, const QString &text, const QString &icon, const QKeySequence &keys, std::function<void()> work) {
        QAction *action = menu->addAction(Theme::icon(icon), text);
        action->setShortcut(keys);
        connect(action, &QAction::triggered, this, std::move(work));
        return action;
    };
    QMenu *session = menuBar()->addMenu(loc("SessionToolStripMenuItem.Text"));
    addPageLink(session, "OverviewToolStripMenuItem.Text", u"Overview"_s, u"go-home user-home"_s);
    m_refreshAction = add(session, loc("RefreshToolStripMenuItem.Text"), u"view-refresh"_s, QKeySequence(Qt::Key_F5), [this] {
        leave([this] {
            m_isTreeStale = true;
            if (m_page)
                m_page->reload();
        });
    });
    add(session, own("Search.Label"), u"edit-find"_s, QKeySequence::Find, [this] {
        if (m_page)
            m_page->focusSearch();
    });
    session->addSeparator();
    add(session, own("LockNow.Label"), u"system-lock-screen"_s, QKeySequence(u"Ctrl+L"_s), [this] { lock(); });
    add(session, loc("SignOutToolStripMenuItem.Text"), u"system-log-out"_s, {}, [this] { leave([this] { spawn(signOut(true)); }); });
    session->addSeparator();
    add(session, loc("ExitToolStripMenuItem.Text"), u"application-exit"_s, QKeySequence(u"Ctrl+Q"_s), [this] { close(); });

    QMenu *images = menuBar()->addMenu(loc("ImagesToolStripMenuItem.Text"));
    addPageLink(images, "ImageGroupsToolStripMenuItem.Text", u"ImageGroups"_s, u"media-optical"_s);
    images->addSeparator();
    addPageLink(images, "DriverPackagesToolStripMenuItem.Text", u"DriverPackages"_s, u"package-x-generic"_s);
    addPageLink(images, "DriverGroupsToolStripMenuItem.Text", u"DriverGroups"_s, u"folder"_s);
    images->addSeparator();
    addPageLink(images, "MulticastTransmissionsToolStripMenuItem.Text", u"Multicast"_s, u"network-wireless-hotspot network-transmit network-wired"_s);
    addPageLink(images, "JobsToolStripMenuItem.Text", u"Jobs"_s, u"view-list-details view-task"_s);

    QMenu *computers = menuBar()->addMenu(loc("ComputersToolStripMenuItem.Text"));
    addPageLink(computers, "KnownComputersToolStripMenuItem.Text", u"Computers"_s, u"computer"_s);
    addPageLink(computers, "PendingDevicesToolStripMenuItem.Text", u"Pending"_s, u"view-history chronometer"_s);
    addPageLink(computers, "ClientLogsToolStripMenuItem.Text", u"ClientLogs"_s, u"text-x-log text-x-generic"_s);

    m_pageMenu = menuBar()->addMenu(Loc("ActionSidebar")("Actions.Label"));

    QMenu *tools = menuBar()->addMenu(loc("ToolsToolStripMenuItem.Text"));
    addPageLink(tools, "ServerSettingsToolStripMenuItem.Text", u"Settings"_s, u"configure settings-configure"_s);
    m_wdsAction = add(tools, loc("MigrateDataFromWDSServerToolStripMenuItem.Text"), u"document-import"_s, {}, [this] { leave([this] { migrate(); }); });
    m_wdsAction->setVisible(m_hasWds);

    QMenu *settings = menuBar()->addMenu(loc("Settings.Label"));
    SettingsMenu::addTo(settings, m_preferences, [self = QPointer<MainWindow>(this)] {
        // What is typed on the page would be lost with it, so it is asked for first.
        if (self)
            self->leave([self] { self->rebuild(); });
    });

    QMenu *help = menuBar()->addMenu(loc("HelpToolStripMenuItem.Text"));
    add(help, loc("OpenApiDocumentToolStripMenuItem.Text"), u"text-html"_s, {}, [this] {
        if (m_signIn.session)
            QDesktopServices::openUrl(QUrl(m_signIn.session->endpoint().url(u"openapi/v1.json"_s)));
    });
    help->addSeparator();
    add(help, loc("AboutToolStripMenuItem.Text"), u"help-about"_s, {}, [this] { showAbout(this); });
    SettingsMenu::addMnemonics(menuBar()->actions());
}

void MainWindow::rebuild()
{
    if (!m_signIn.session)
        return;
    m_preferences.splitterState = m_splitter->saveState();
    const QString key = m_key;
    closePage();
    buildWindow();
    m_tree->setImageGroups(m_imageGroups);
    m_tree->setDriverGroups(m_driverGroups);
    showAccount();
    showPage(key);
}

void MainWindow::showAccount()
{
    const Session &session = *m_signIn.session;
    const QString name = session.accountName();
    const QString host = session.endpoint().host;
    setWindowTitle(loc.f("DISMToolsSystemDeploymentServicesManager.Label", host));
    const qreal ratio = devicePixelRatioF();
    m_account->setIcon(AccountPicture::round(name, 28, ratio));
    m_account->setText(name);
    m_account->setToolTip(Loc("AccountMenuButton")("OpensAccountMenu.Label"));
    m_account->setAccessibleName(Loc("AccountMenuButton").f("Account.Label", name));

    delete m_account->menu();
    auto *menu = new QMenu(m_account);
    auto *card = new QWidget;
    auto *layout = new QHBoxLayout(card);
    auto *picture = new QLabel;
    picture->setPixmap(AccountPicture::round(name, 64, ratio));
    picture->setAccessibleName(loc("AccountPictureToolStripLabel.AccessibleName"));
    layout->addWidget(picture);
    auto *texts = new QVBoxLayout;
    auto *title = new QLabel(name);
    title->setTextFormat(Qt::PlainText);
    title->setFont(Theme::scaled(1.1));
    texts->addWidget(title);
    const QString how = session.mode() == AuthMode::Password ? loc("PasswordSign.Label") : session.mode() == AuthMode::Ticket ? loc("WindowsSign.Label") : loc("WindowsSignOtherAccount.Label");
    for (const QString &line : {describe("Role", session.role()), how, loc.f("Server.Label", host)}) {
        auto *label = new QLabel(line);
        label->setTextFormat(Qt::PlainText);
        texts->addWidget(label);
    }
    layout->addLayout(texts, 1);
    auto *cardAction = new QWidgetAction(menu);
    cardAction->setDefaultWidget(card);
    menu->addAction(cardAction);
    menu->addSeparator();
    menu->addAction(Theme::icon(u"user-identity avatar-default"_s), loc("ChangePictureToolStripMenuItem.Text"), this, &MainWindow::changePicture);
    if (AccountPicture::exists(name)) {
        menu->addAction(Theme::icon(u"edit-delete"_s), loc("RemovePictureToolStripMenuItem.Text"), this, [this, name] {
            AccountPicture::remove(name);
            QTimer::singleShot(0, this, &MainWindow::showAccount);
        });
    }
    menu->addAction(Theme::icon(u"system-log-out"_s), loc("AccountSignOutToolStripMenuItem.Text"), this, [this] { leave([this] { spawn(signOut(true)); }); });
    m_account->setMenu(menu);
}

void MainWindow::changePicture()
{
    try {
        if (AccountPicture::choose(this, m_signIn.session->accountName()))
            showAccount();
    } catch (const std::exception &e) {
        Dialogs::error(this, loc("ChangePicture.Label"), loc.f("PictureCouldNotUsed.Message", describeError(e)));
    }
}

void MainWindow::showActions()
{
    m_pageMenu->clear();
    m_toolBar->clear();
    m_toolBar->addAction(m_refreshAction);
    if (!m_page)
        return;
    const QList<QAction *> actions = m_page->pageActions();
    m_pageMenu->menuAction()->setVisible(!actions.isEmpty());
    if (actions.isEmpty())
        return;
    m_toolBar->addSeparator();
    m_toolBar->addActions(actions);
    m_pageMenu->addActions(actions);
}

void MainWindow::showPath()
{
    QStringList parts{u"<a style=\"text-decoration:none\" href=\"Overview\">%1</a>"_s.arg(m_signIn.session->endpoint().host.toHtmlEscaped())};
    const auto nodes = m_tree->path(m_key);
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        const auto &[key, text] = nodes.at(i);
        parts << (key.isEmpty() || i == nodes.size() - 1 ? text.toHtmlEscaped() : u"<a style=\"text-decoration:none\" href=\"%1\">%2</a>"_s.arg(key.toHtmlEscaped(), text.toHtmlEscaped()));
    }
    m_path->setText(parts.join(u" &nbsp;\u203a&nbsp; "_s));
    m_path->setAccessibleName(nodes.isEmpty() ? QString() : Loc("BreadcrumbBar").f("Current.Label", nodes.last().second));
}

// ---------------------------------------------------------------- Session

void MainWindow::showSignIn(const QString &message)
{
    if (m_signInDialog)
        m_signInDialog->deleteLater();
    auto *dialog = new SignInDialog(m_preferences, message);
    m_signInDialog = dialog;
    connect(dialog, &SignInDialog::languageChanged, this, [this] { showSignIn(); });
    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        dialog->deleteLater();
        m_signInDialog = nullptr;
        if (result == QDialog::Accepted)
            signedIn(dialog->result, dialog->warning);
        else
            qApp->quit();
    });
    dialog->show();
}

void MainWindow::signedIn(const SignInResult &result, const QString &warning)
{
    m_signIn = result;
    m_context.api = &result.session->api();
    m_context.isAdmin = result.session->isAdmin();
    m_context.serverHost = result.session->endpoint().host;
    m_link = Link::Fine;
    m_hasWds = false;
    buildWindow();
    showAccount();
    showPage(u"Overview"_s);
    show();
    m_tree->setFocus();
    m_sinceActivity.start();
    m_tick.start();
    startWatching();
    m_isTreeStale = true;
    spawn(checkWds());
    if (!warning.isEmpty())
        Dialogs::error(this, loc("WindowsHello.Label"), warning);
}

void MainWindow::startWatching()
{
    m_watcher = std::make_unique<ServerWatcher>(m_signIn.session->client());
    connect(m_watcher.get(), &ServerWatcher::changed, this, [this](const QStringList &topics) {
        const QStringList wanted = m_page ? m_page->topics() : QStringList();
        const bool all = topics.isEmpty();
        if (!wanted.isEmpty() && (all || std::any_of(wanted.begin(), wanted.end(), [&topics](const QString &topic) { return topics.contains(topic); })))
            m_isPageStale = true;
        if (all || topics.contains("imageGroups"_L1) || topics.contains("driverGroups"_L1))
            m_isTreeStale = true;
    });
    connect(m_watcher.get(), &ServerWatcher::polled, this, [this] {
        // Not the settings, which nothing but the user changes on this page.
        m_isPageStale = m_isPageStale || (m_page && !m_page->topics().isEmpty());
        m_isTreeStale = true;
    });
    connect(m_watcher.get(), &ServerWatcher::connectionLost, this, [this] {
        if (m_link != Link::Lost)
            m_lostAt = formatDate(QDateTime::currentDateTime());
        setLink(Link::Lost);
    });
    connect(m_watcher.get(), &ServerWatcher::connectionRestored, this, [this] {
        m_isPageStale = m_page && !m_page->topics().isEmpty();
        m_isTreeStale = true;
        setLink(Link::Restored);
        QTimer::singleShot(5000, m_watcher.get(), [this] {
            if (m_link == Link::Restored)
                setLink(Link::Fine);
        });
    });
    connect(m_watcher.get(), &ServerWatcher::sessionEnded, this, [this] { setLink(Link::Ended); });
    if (m_page)
        m_watcher->setPolling(m_page->pollSeconds(), m_page->alwaysPoll());
    m_watcher->start();
}

Task<> MainWindow::checkWds()
{
    const std::shared_ptr<Session> session = m_signIn.session;
    if (!session->isAdmin())
        co_return;
    bool isRunning = false;
    try {
        isRunning = flag(co_await session->api().wdsStatus(), "running");
    } catch (const std::exception &e) {
        qInfo("The server did not say whether it has WDS: %s", e.what());
    }
    if (m_signIn.session != session)
        co_return;
    m_hasWds = isRunning;
    m_wdsAction->setVisible(isRunning);
}

void MainWindow::migrate()
{
    if (!migrateFromWds(this, *m_context.api, m_context.serverHost, m_context.isAdmin))
        return;
    m_isTreeStale = true;
    if (m_page)
        m_page->reload();
}

Task<> MainWindow::signOut(bool showDialog)
{
    const std::shared_ptr<Session> session = std::exchange(m_signIn, {}).session;
    m_tick.stop();
    m_watcher.reset();
    closePage();
    m_context.dragged.reset();
    m_imageGroups.clear();
    m_driverGroups.clear();
    if (session) {
        m_preferences.windowGeometry = saveGeometry();
        m_preferences.splitterState = m_splitter->saveState();
        m_preferences.save();
    }
    hide();
    if (showDialog)
        showSignIn();
    if (session)
        co_await session->signOut();
    // Work that is still running for a page that is gone may need the connection a little longer.
    if (session && showDialog)
        QTimer::singleShot(60000, qApp, [session] { });
}

Task<> MainWindow::quit()
{
    m_isClosing = true;
    co_await signOut(false);
    qApp->quit();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    event->ignore();
    if (m_isClosing || isModal())
        return;
    leave([this] { spawn(quit()); });
}

void MainWindow::lock()
{
    if (!m_signIn.session || m_lockDialog || isModal())
        return;
    // Nothing of the session shows behind the lock.
    hide();
    auto *dialog = new LockDialog(m_signIn, m_preferences);
    m_lockDialog = dialog;
    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        dialog->deleteLater();
        m_lockDialog = nullptr;
        if (result == QDialog::Accepted)
            unlocked();
        else
            spawn(signOut(true));
    });
    dialog->show();
}

void MainWindow::unlocked()
{
    m_sinceActivity.start();
    show();
    showAccount();
    const bool isAdmin = m_signIn.session->isAdmin();
    if (isAdmin != m_context.isAdmin) {
        // The page has other actions for the new role.
        m_context.isAdmin = isAdmin;
        m_hasWds = false;
        m_wdsAction->setVisible(false);
        spawn(checkWds());
        showPage(m_key);
    }
    m_isTreeStale = true;
    m_isPageStale = m_page && !m_page->topics().isEmpty();
    if (m_link == Link::Ended) {
        setLink(Link::Fine);
        startWatching();
    }
}

// ---------------------------------------------------------------- Pages

bool MainWindow::isModal()
{
    return QApplication::activeModalWidget() || QApplication::activePopupWidget();
}

void MainWindow::leave(std::function<void()> then)
{
    if (!m_page || !m_page->hasEdits()) {
        then();
        return;
    }
    QMessageBox box(QMessageBox::Warning, own("Unsaved.Label"), own("Unsaved.Message"), QMessageBox::NoButton, this);
    box.setTextFormat(Qt::PlainText);
    QPushButton *save = box.addButton(Dialogs::plain(Loc("SettingsPage")("btnSave.Text")), QMessageBox::AcceptRole);
    save->setIcon(Theme::icon(u"document-save"_s));
    QPushButton *discard = box.addButton(own("Discard.Label"), QMessageBox::DestructiveRole);
    discard->setIcon(Theme::icon(u"edit-delete"_s));
    QPushButton *cancel = box.addButton(Loc("MessageBox")("Cancel.Button"), QMessageBox::RejectRole);
    box.setDefaultButton(save);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() == save)
        spawn(saveAndLeave(std::move(then)));
    else if (box.clickedButton() == discard)
        then();
}

Task<> MainWindow::saveAndLeave(std::function<void()> then)
{
    if (m_page && co_await m_page->saveEdits())
        then();
}

void MainWindow::navigate(const QString &key)
{
    if (!m_signIn.session || !m_tree->contains(key))
        return;
    if (key == m_key && m_page) {
        m_tree->setCurrentKey(key);
        return;
    }
    m_tree->setCurrentKey(m_key); // until it is clear that the user leaves the page
    // The tree is in the middle of its own change here.
    QTimer::singleShot(0, this, [this, key] {
        leave([this, key] {
            if (m_signIn.session && m_tree->contains(key))
                showPage(key);
        });
    });
}

void MainWindow::showPage(const QString &key)
{
    const bool hadFocus = m_page && m_page->isAncestorOf(QApplication::focusWidget());
    closePage();
    m_key = key;
    Page *page = createPage(key, m_context);
    m_page = page;
    m_pageArea->addWidget(page);
    showActions();
    m_tree->setCurrentKey(key);
    showPath();
    if (m_watcher)
        m_watcher->setPolling(page->pollSeconds(), page->alwaysPoll());
    m_isPageStale = false;
    m_sinceRefresh.start();
    page->activated();
    page->reload();
    if (hadFocus)
        page->focusList();
}

void MainWindow::closePage()
{
    if (!m_page)
        return;
    Page *page = m_page;
    m_page = nullptr;
    showActions();
    page->deactivated();
    page->retire();
}

void MainWindow::setGroups(bool images, const JsonList &groups)
{
    if (!m_signIn.session)
        return;
    (images ? m_imageGroups : m_driverGroups) = groups;
    if (images)
        m_tree->setImageGroups(groups);
    else
        m_tree->setDriverGroups(groups);
    if (m_key.isEmpty() || m_tree->contains(m_key)) {
        m_tree->setCurrentKey(m_key);
        return;
    }
    // The page is about nothing now. It may be the one that calls this, so it stays until it has returned.
    const bool wasImages = m_key.startsWith(PageContext::imageGroupKey({}));
    m_key.clear();
    QTimer::singleShot(0, this, [this, wasImages] {
        if (m_signIn.session && m_key.isEmpty())
            showPage(wasImages ? u"ImageGroups"_s : u"DriverGroups"_s);
    });
}

// ---------------------------------------------------------------- Live updates

void MainWindow::setLink(Link link)
{
    m_link = link;
    const QString host = m_context.serverHost;
    QColor color = Theme::bad();
    switch (link) {
    case Link::Fine:
        break;
    case Link::Lost:
        m_linkText->setText(loc.f("ConnectionLost.Message", host, m_lostAt));
        break;
    case Link::Restored:
        m_linkText->setText(loc.f("ConnectionRestored.Message", host));
        color = Theme::good();
        break;
    case Link::Ended:
        m_linkText->setText(loc.f("SessionEnded.Message", host));
        break;
    }
    m_linkButton->setText(loc(link == Link::Ended ? "SignInAgain.Label" : "TryNow.Label"));
    m_linkButton->setVisible(link != Link::Restored);
    QPalette palette;
    palette.setColor(QPalette::Window, Theme::tint(color, 0.25));
    m_linkBar->setPalette(palette);
    m_linkBar->setVisible(link != Link::Fine);
}

void MainWindow::tick()
{
    if (!m_signIn.session || m_lockDialog || m_isClosing)
        return;
    if (isModal()) {
        // A dialog may be waiting for a job, and its input would be lost.
        m_sinceActivity.start();
        return;
    }
    if (m_preferences.idleLockMinutes > 0 && m_sinceActivity.elapsed() > qint64(m_preferences.idleLockMinutes) * 60000) {
        lock();
        return;
    }
    if (m_isLookStale && m_page && m_page->canRefresh() && !m_page->hasEdits()) {
        m_isLookStale = false;
        rebuild();
        return;
    }
    if (m_isRefreshing || isMinimized() || m_link == Link::Lost || m_link == Link::Ended || QApplication::mouseButtons() != Qt::NoButton || !m_page || !m_page->canRefresh())
        return;
    if (m_sinceRefresh.elapsed() < m_pause || (!m_isPageStale && !m_isTreeStale))
        return;
    spawn(refresh());
}

Task<> MainWindow::refresh()
{
    const QScopedValueRollback<bool> refreshing(m_isRefreshing, true);
    QElapsedTimer duration;
    duration.start();
    if (std::exchange(m_isTreeStale, false))
        co_await readGroups();
    const QPointer<Page> page = m_page;
    if (page && page->canRefresh() && !page->hasEdits() && std::exchange(m_isPageStale, false))
        co_await page->refresh();
    // A slow server is not asked all the time.
    m_pause = std::clamp<qint64>(duration.elapsed() * 10, 1000, 30000);
    m_sinceRefresh.start();
}

Task<> MainWindow::readGroups()
{
    const std::shared_ptr<Session> session = m_signIn.session;
    try {
        const JsonList images = co_await session->api().getList(u"api/image-groups"_s);
        const JsonList drivers = co_await session->api().getList(u"api/driver-groups"_s);
        if (m_signIn.session != session)
            co_return;
        if (images != m_imageGroups)
            setGroups(true, images);
        if (drivers != m_driverGroups)
            setGroups(false, drivers);
    } catch (const std::exception &e) {
        qInfo("The groups could not be read: %s", e.what()); // the page tells what is wrong
    }
}

void MainWindow::changeEvent(QEvent *event)
{
    // What was made with the old font and colors is made again when nothing is in the way.
    if (event->type() == QEvent::ApplicationFontChange || event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
        m_isLookStale = m_page != nullptr;
    if (event->type() == QEvent::PaletteChange) {
        Theme::matchIcons();
        if (m_linkBar)
            setLink(m_link);
    }
    QMainWindow::changeEvent(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
        m_sinceActivity.start();
        break;
    default:
        break;
    }
    return QMainWindow::eventFilter(watched, event);
}
