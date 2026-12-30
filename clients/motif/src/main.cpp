// The main window: sign-in, navigation, live updates and the lock.
#include "iris.h"
#include "pages.h"
#include "picture.h"
#include "sysfont.h"
#include <X11/XKBlib.h>
#include <Xm/Protocols.h>
#include <Xm/XmAll.h>
#include <algorithm>
#include <cstring>
#include <csignal>
#include <curl/curl.h>
#include <set>
#include <unistd.h>

using ui::Tone;

namespace {
const char *const section = "MainForm";
std::string T(const char *key) { return tr(section, key); }
enum Method { Ticket = 0, OtherAccount = 1, Password = 2 };

struct Session {
    ClientPtr api;
    Method method = Ticket;
    std::string account, role, typedUser; // typedUser: what the password belongs to
    bool admin = false;
};

class Shell {
public:
    void start(const std::string &server);
    void close(bool sure = false);
    double lastActivity = upSeconds();
    int pointerX_ = -1, pointerY_ = -1;
    bool settingsChanged = false; // of the desktop

private:
    enum class Link { Fine, Lost, Restored, Ended };
    struct Node { std::string key, text; int level; };

    void build();
    void rebuild();
    // Sign-in
    void showSignIn(const std::string &message = {});
    Task<> askSignIn(std::string message);
    Task<bool> signIn();
    Task<std::shared_ptr<Session>> connect(Endpoint endpoint, Method method, std::string user, std::string password);
    Task<bool> trust(Endpoint endpoint, Certificate certificate);
    void signedIn(std::shared_ptr<Session> session);
    Task<> signOut();
    // Main screen
    void buildMain();
    void buildMenus(Widget bar);
    void showMain(bool on);
    void showLinkBar(bool on);
    void fillNodes();
    Task<bool> mayLeave();
    void leave(std::function<void()> then);
    void navigate(const std::string &key, bool sure = false);
    void showPage();
    void closePage();
    void setGroups(const char *prefix, Json groups);
    Task<> readGroups();
    Task<> checkWds();
    void showAccount();
    Task<> changePicture();
    Task<> tool(std::function<Task<>()> work);
    // Live updates
    Task<> watch(int generation);
    Task<> tick();
    Task<> checkConnection();
    void setLink(Link state);
    // Lock
    void lock();
    Task<> askPassword();
    Task<bool> unlock();

    Preferences prefs_ = Preferences::load();
    std::shared_ptr<Session> session_;
    ContextPtr context_;
    PagePtr page_;
    std::string key_ = "OverviewNode";
    std::vector<Node> nodes_;
    Json imageGroups_, driverGroups_;

    Widget root_ = nullptr, mainForm_ = nullptr;
    ui::Dialog *gate_ = nullptr; // the sign-in or the lock
    int gates_ = 0;
    struct { std::string server, user; bool https = false; int method = Password; } typed_; // in the sign-in dialog
    std::shared_ptr<Session> arriving_;
    std::string arrivingWarning_;
    std::unique_ptr<ui::Fields> fields_;
    Widget methods_[3] = {}, remember_ = nullptr;
    Widget pageArea_ = nullptr, header_ = nullptr, path_ = nullptr, linkBar_ = nullptr, linkText_ = nullptr, linkButton_ = nullptr, wdsItem_ = nullptr, account_ = nullptr, accountMenu_ = nullptr, removePicture_ = nullptr;
    Widget accountLabels_[3] = {};
    std::unique_ptr<ui::Table> nav_;
    Dimension navWide_ = 0;
    ui::Fields *lockFields_ = nullptr;
    Pixmap picture_ = None, smallPicture_ = None;

    bool busy_ = false, locked_ = false, wds_ = false, closing_ = false, checking_ = false;
    int generation_ = 0;
    Link link_ = Link::Fine;
    std::string lostAt_;
    bool hurry_ = false, pageStale_ = false, treeStale_ = false, refreshing_ = false;
    double refreshed_ = 0, pause_ = 1;
};

void attachAll(Widget w) { XtVaSetValues(w, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr); }

// ---------------------------------------------------------------- Window
void Shell::start(const std::string &server) {
    if (!server.empty()) prefs_.server = server;
    ui::setColorMode(ui::onMaxx() ? "system" : prefs_.colorMode); // the scheme of MaXX has the colors
    Screen *screen = XtScreen(ui::top);
    XtVaSetValues(ui::top, XmNwidth, std::min(ui::scaled(1240), WidthOfScreen(screen) * 95 / 100), XmNheight, std::min(ui::scaled(800), HeightOfScreen(screen) * 9 / 10), XmNminWidth, 900, XmNminHeight, 600, XmNdeleteResponse, XmDO_NOTHING, XmNtitleEncoding, None, XmNiconName, "SDSMAN", nullptr);
    Atom gone = XInternAtom(XtDisplay(ui::top), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(ui::top, gone, [](Widget, XtPointer p, XtPointer) { static_cast<Shell *>(p)->close(); }, this);
    typed_ = {prefs_.server, prefs_.method == OtherAccount ? prefs_.otherUser : prefs_.userName, prefs_.https, int(prefs_.method)};
    build();
    XtRealizeWidget(ui::top);
    showSignIn();
    spawn([this]() -> Task<> { co_await tick(); });
}
void Shell::build() {
    root_ = ui::make(xmFormWidgetClass, ui::top, ui::Args()(XmNresizePolicy, XmRESIZE_NONE));
    XtUnmanageChild(root_); // laid out once, when everything is in it
    Dimension w = 0, h = 0;
    if (XtIsRealized(ui::top)) XtVaGetValues(ui::top, XmNwidth, &w, XmNheight, &h, nullptr);
    if (w) XtVaSetValues(root_, XmNwidth, w, XmNheight, h, nullptr);
    buildMain();
    ui::paint(ui::top);
}
// After another language or color mode: the session goes on.
void Shell::rebuild() {
    if (auto open = std::exchange(gate_, nullptr)) {
        if (!session_) typed_ = {fields_->str("server"), fields_->str("user"), fields_->checked("https"), ui::isSet(methods_[Password]) ? Password : ui::isSet(methods_[OtherAccount]) ? OtherAccount : Ticket};
        ++gates_; // it ends without a result
        open->close(false);
    }
    closePage();
    nav_.reset();
    XtDestroyWidget(root_);
    ui::setFonts(prefs_.font);
    ui::setColorMode(ui::onMaxx() ? "system" : prefs_.colorMode); // the scheme of MaXX has the colors
    build();
    if (!session_) { showSignIn(); return; }
    showAccount();
    fillNodes();
    setLink(link_);
    showPage();
    showMain(!locked_);
    if (locked_) ui::start([this] { return askPassword(); });
}
// Nothing of the session shows behind the dialogs for sign-in and lock.
void Shell::showMain(bool on) {
    ui::show(mainForm_, on);
    XtManageChild(root_);
    if (on) XtVaSetValues(nav_->widget, XmNwidth, navWide_, nullptr);
}
void Shell::close(bool sure) {
    if (ui::Dialog::anyOpen()) { XBell(XtDisplay(ui::top), 0); return; }
    if (closing_) return;
    if (!sure && page_ && page_->hasEdits()) { leave([this] { close(true); }); return; }
    closing_ = true;
    spawn([this]() -> Task<> {
        co_await signOut();
        XtUnmapWidget(ui::top);
        XSync(XtDisplay(ui::top), False);
        fflush(nullptr);
        _exit(0); // threads may still wait for the network
    });
}

// ---------------------------------------------------------------- Sign-in
void Shell::showSignIn(const std::string &message) {
    locked_ = false;
    XtVaSetValues(ui::top, XmNtitle, T("Form.Text").c_str(), nullptr);
    showMain(false);
    ui::start([this, message] { return askSignIn(message); });
}
Task<> Shell::askSignIn(std::string message) {
    int gate = ++gates_;
    bool good = false;
    {
        ui::Dialog d(T("btnSignIn.Text"));
        d.guard(true);
        ui::Box &box = d.body;
        box.add(ui::label(box.form, T("Label1.Text"), ui::Font::Heading));
        box.add(ui::label(box.form, T("Label2.Text"), ui::Font::Title));
        box.add(ui::separator(box.form));
        fields_ = std::make_unique<ui::Fields>(box.form, 32);
        fields_->text("server", T("Label3.Text"), typed_.server, tr("Motif", "ServerHint")).check("https", T("cbHttps.Text"), typed_.https);
        const std::string names[] = {tr("Motif", "UseTicket"), tr("Motif", "UseOtherAccount"), T("rbPasswordSignIn.Text")};
        auto update = [this] {
            bool typed = !ui::isSet(methods_[Ticket]);
            fields_->setEnabled("user", typed);
            fields_->setEnabled("password", typed);
            ui::enable(remember_, ui::isSet(methods_[Password]) && keyringAvailable());
        };
        for (int i = 0; i < 3; ++i) {
            methods_[i] = ui::toggle(fields_->form(), names[i], i == typed_.method, [this, i, update] {
                for (int k = 0; k < 3; ++k) ui::setToggle(methods_[k], k == i);
                if (i == OtherAccount && !prefs_.otherUser.empty()) fields_->set("user", prefs_.otherUser);
                if (i == Password && !prefs_.userName.empty()) fields_->set("user", prefs_.userName);
                update();
            }, true);
            fields_->wide(methods_[i]);
        }
        fields_->text("user", T("lblUserName.Text"), typed_.user).secret("password", T("lblPassword.Text"));
        remember_ = ui::toggle(fields_->form(), tr("Motif", "RememberPassword"), prefs_.remember && keyringAvailable());
        fields_->wide(remember_);
        if (!keyringAvailable()) fields_->note(tr("Motif", "NoKeyring"));
        fields_->done();
        box.add(fields_->form());
        update();
        d.buttons(T("btnSignIn.Text"), T("ExitToolStripMenuItem.Text"));
        d.accept = [this] { return signIn(); };
        d.width = 640;
        gate_ = &d;
        const char *first = typed_.server.empty() ? "server" : typed_.method == Ticket ? "" : typed_.user.empty() ? "user" : "password";
        runLater(100, [first, &d, gone = d.gone(), w = *first ? fields_->input(first) : nullptr] { if (!*gone) ui::focus(w ? w : d.ok); });
        if (!message.empty()) d.setStatus(message, Tone::Bad);
        good = co_await d.run();
    }
    if (gate != gates_) co_return; // another one took its place
    gate_ = nullptr;
    fields_.reset();
    if (!good) { close(); co_return; }
    signedIn(std::exchange(arriving_, nullptr));
    if (auto warning = std::exchange(arrivingWarning_, ""); !warning.empty()) co_await ui::inform(warning, ui::Kind::Warning);
}
Task<bool> Shell::trust(Endpoint endpoint, Certificate c) {
    Strings buttons{tr("Motif", "Trust"), tr("ImageAddWizard", "btnCancel.Text")};
    int answer = co_await ui::ask(ui::Kind::Warning, trf(section, "CertificateNotTrustedComputerIssued.Message", endpoint.host, "\n", c.subject, c.issuer, c.from, c.to, c.sha256, c.problem), buttons, 1); // trusting a server is not for a quick Enter
    if (answer != 0) co_return false;
    prefs_.trusted.push_back(c.sha256);
    prefs_.save();
    co_return true;
}
// Signs in. Throws std::runtime_error with a text for the user.
Task<std::shared_ptr<Session>> Shell::connect(Endpoint endpoint, Method method, std::string user, std::string password) {
    if (method == OtherAccount) co_await background([=] { kerberosSignIn(user, password); return true; });
    useKerberosCache(method == OtherAccount);
    auto s = std::make_shared<Session>();
    s->method = method;
    s->typedUser = user;
    s->api = std::make_shared<Client>(endpoint, method != Password, prefs_.trusted);
    bool asked = false;
    while (true) {
        std::optional<Certificate> unknown;
        std::string problem;
        Json me;
        try {
            if (method == Password) {
                Json body;
                co_await s->api->post("api/auth/login", body.set("userName", user).set("password", password));
            }
            me = co_await s->api->get("api/auth/me");
        } catch (const UntrustedCertificate &e) { unknown = e.certificate; }
        catch (const ApiError &e) {
            problem = e.status == 401 ? (method == Password ? T("WrongUserNamePasswordAccount.Message") : tr("Motif", "TicketRejected"))
                : e.status == 404 && !(method == Password && !e.problem.isNull()) ? T("ServerDoesNotOfferSDS.Message") : describeError(e);
        }
        if (!problem.empty()) throw std::runtime_error(problem);
        if (unknown) {
            if (asked || !co_await trust(endpoint, *unknown)) throw std::runtime_error(tr("Motif", "NotTrusted"));
            asked = true;
            s->api->trust(unknown->sha256);
            continue;
        }
        s->account = me.str("name");
        s->admin = me.flag("isAdmin");
        s->role = s->admin ? "Admin" : "Reader";
        if (!me.flag("isReader") && !s->admin) {
            if (method == Password) try { co_await s->api->post("api/auth/logout"); } catch (const std::exception &) {}
            throw std::runtime_error(trf("Motif", "NotReader", s->account));
        }
        co_return s;
    }
}
Task<bool> Shell::signIn() {
    if (busy_ || session_) co_return false;
    // The dialog shows the problem, and is usable again by then.
    auto refuse = [this](const char *field, const std::string &problem) {
        runLater(100, [this, n = gates_, w = fields_->input(field)] { if (n == gates_ && gate_) ui::focus(w); });
        throw std::runtime_error(problem);
    };
    Method method = ui::isSet(methods_[Password]) ? Password : ui::isSet(methods_[OtherAccount]) ? OtherAccount : Ticket;
    std::string user = fields_->str("user"), password = fields_->str("password"), problem;
    std::optional<Endpoint> endpoint;
    try { endpoint = Endpoint::parse(fields_->str("server"), fields_->checked("https")); } catch (const std::exception &e) { problem = e.what(); }
    if (!problem.empty()) refuse("server", problem);
    bool remember = method == Password && ui::isSet(remember_), saved = false;
    if (method != Ticket) {
        if (user.empty()) refuse("user", T("EnterUserNameDOMAINUser.Message"));
        if (password.empty() && remember) {
            password = co_await background([h = endpoint->hostPort(), user] { return keyringLookup(h, user); });
            saved = !password.empty();
        }
        if (password.empty()) refuse("password", T("EnterPassword.Message"));
    }
    busy_ = true;
    gate_->setStatus(T("Signing.Message"));
    std::shared_ptr<Session> session;
    try { session = co_await connect(*endpoint, method, user, password); }
    catch (const std::exception &e) { problem = describeError(e); }
    busy_ = false;
    if (!session) {
        if (saved && problem == T("WrongUserNamePasswordAccount.Message")) {
            problem = tr("Motif", "SavedPasswordWrong");
            co_await background([h = endpoint->hostPort(), user] { keyringForget(h, user); return true; });
        }
        fields_->set("password", "");
        refuse(method == Ticket ? "server" : "password", problem);
    }
    prefs_.server = endpoint->port == (endpoint->https ? 8352 : 8350) ? endpoint->host : endpoint->hostPort();
    prefs_.https = endpoint->https;
    prefs_.method = method;
    if (method == Password) { prefs_.userName = user; prefs_.remember = remember; }
    if (method == OtherAccount) prefs_.otherUser = user;
    std::string warning;
    try { prefs_.save(); } catch (const std::exception &e) { warning = describeError(e); }
    if (method == Password && keyringAvailable()) {
        bool kept = co_await background([h = endpoint->hostPort(), user, password, remember, saved] {
            if (!remember) { keyringForget(h, user); return true; }
            return saved || keyringStore(h, user, password);
        });
        if (!kept) warning = tr("Motif", "PasswordNotSaved");
    }
    fields_->set("password", "");
    typed_ = {prefs_.server, method == Ticket ? "" : user, prefs_.https, int(method)};
    arriving_ = session;
    arrivingWarning_ = warning;
    co_return true;
}
void Shell::signedIn(std::shared_ptr<Session> session) {
    session_ = session;
    context_ = std::make_shared<Context>();
    context_->api = session->api;
    context_->admin = session->admin;
    context_->navigate = [this](std::string key) { navigate(key); };
    context_->imageGroupsChanged = [this](Json g) { setGroups("ImageGroup:", g); };
    context_->driverGroupsChanged = [this](Json g) { setGroups("DriverGroup:", g); };
    context_->connectionFailed = [this] { ui::start([this] { return checkConnection(); }); };
    imageGroups_ = driverGroups_ = Json();
    key_ = "OverviewNode";
    lastActivity = upSeconds();
    setLink(Link::Fine);
    showAccount();
    fillNodes();
    showMain(true);
    showPage();
    int g = ++generation_;
    spawn([this, g]() -> Task<> { co_await watch(g); });
    ui::start([this] { return readGroups(); });
    ui::start([this] { return checkWds(); });
}
Task<> Shell::signOut() {
    auto s = std::exchange(session_, nullptr);
    ++generation_;
    closePage();
    context_ = nullptr;
    wds_ = false;
    if (wdsItem_) XtUnmanageChild(wdsItem_);
    if (!s) co_return;
    if (s->method == Password) {
        Client::Request r;
        r.method = "POST";
        r.path = "api/auth/logout";
        r.timeoutMs = 5000;
        try { co_await s->api->send(r); } catch (const std::exception &) {}
    }
    if (s->method == OtherAccount) forgetKerberosTicket();
}

// ---------------------------------------------------------------- Main screen
void Shell::buildMenus(Widget bar) {
    Widget session = ui::pulldown(bar, T("SessionToolStripMenuItem.Text"));
    ui::menuItem(session, T("OverviewToolStripMenuItem.Text"), [this] { navigate("OverviewNode"); });
    ui::menuItem(session, T("RefreshToolStripMenuItem.Text"), [this] { if (page_ && !ui::Dialog::anyOpen()) leave([this] { if (page_) page_->reload(); ui::start([this] { return readGroups(); }); }); }, "F5");
    ui::menuSeparator(session);
    ui::menuItem(session, tr("Motif", "LockNow"), [this] { lock(); }, "Ctrl+L");
    ui::menuItem(session, T("SignOutToolStripMenuItem.Text"), [this] { leave([this] { ui::start([this]() -> Task<> { co_await signOut(); showSignIn(); }); }); });
    ui::menuItem(session, T("ExitToolStripMenuItem.Text"), [this] { close(); }, "Ctrl+Q");
    auto go = [&](Widget menu, const char *text, const char *key) { ui::menuItem(menu, T(text), [this, key] { navigate(key); }); };
    go(ui::pulldown(bar, T("ImagesToolStripMenuItem.Text")), "ImageGroupsToolStripMenuItem.Text", "ImageGroupsNode");
    Widget drivers = ui::pulldown(bar, T("Drivers.Label"));
    go(drivers, "DriverPackagesToolStripMenuItem.Text", "DriverPackagesNode");
    go(drivers, "DriverGroupsToolStripMenuItem.Text", "DriverGroupsNode");
    go(ui::pulldown(bar, T("Multicast.Label")), "MulticastTransmissionsToolStripMenuItem.Text", "MulticastNode");
    go(ui::pulldown(bar, T("JobsToolStripMenuItem.Text")), "JobsToolStripMenuItem.Text", "JobsNode");
    Widget computers = ui::pulldown(bar, T("ComputersToolStripMenuItem.Text"));
    go(computers, "KnownComputersToolStripMenuItem.Text", "ComputersNode");
    go(computers, "PendingDevicesToolStripMenuItem.Text", "PendingNode");
    go(computers, "ClientLogsToolStripMenuItem.Text", "ClientLogsNode");
    Widget tools = ui::pulldown(bar, T("ToolsToolStripMenuItem.Text"));
    go(tools, "ServerSettingsToolStripMenuItem.Text", "SettingsNode");
    wdsItem_ = ui::menuItem(tools, T("MigrateDataFromWDSServerToolStripMenuItem.Text"), [this] {
        ui::start([this] { return tool([this]() -> Task<> { co_await migrateFromWds(session_->api); treeStale_ = pageStale_ = true; }); });
    });
    if (!wds_) XtUnmanageChild(wdsItem_);
    ui::menuSeparator(tools);
    // The window is made again, so that waits until the menu is gone.
    // On MaXX the scheme of the desktop has the colors, so there is nothing to choose.
    Widget colors = ui::onMaxx() ? nullptr : ui::pulldown(tools, T("ColorModeToolStripMenuItem.Text"));
    Widget languages = ui::pulldown(tools, T("LanguageToolStripMenuItem.Text"));
    if (colors) for (auto &[value, text] : {std::pair{"system", "UseSystemSettingToolStripMenuItem.Text"}, {"light", "LightToolStripMenuItem.Text"}, {"dark", "DarkToolStripMenuItem.Text"}})
        ui::menuToggle(colors, T(text), prefs_.colorMode == value, [this, v = std::string(value)] { runLater(100, [this, v] { leave([this, v] { prefs_.colorMode = v; prefs_.save(); rebuild(); }); }); });
    auto language = [&, languages](const std::string &code, const std::string &name) {
        ui::menuToggle(languages, name, prefs_.language == code, [this, code] { runLater(100, [this, code] { leave([this, code] { prefs_.language = code; prefs_.save(); loadLanguages(code); rebuild(); }); }); });
    };
    language("", T("UseSystemSettingToolStripMenuItem.Text"));
    for (auto &[code, name] : availableLanguages()) language(code, name);
    Widget help = ui::pulldown(bar, T("HelpToolStripMenuItem.Text"));
    ui::menuItem(help, T("OpenApiDocumentToolStripMenuItem.Text"), [this] { if (session_) openExternally(session_->api->endpoint.base() + "openapi/v1.json"); });
    ui::menuItem(help, T("AboutToolStripMenuItem.Text"), [] { ui::start([] { return aboutDialog(); }); });
}
void Shell::buildMain() {
    Dimension w = 0, h = 0; // from nothing, a form would squeeze its children to nothing, and they would stay so
    XtVaGetValues(root_, XmNwidth, &w, XmNheight, &h, nullptr);
    ui::Args size;
    size(XmNresizePolicy, XmRESIZE_NONE);
    if (w > 100) size(XmNwidth, w)(XmNheight, h);
    mainForm_ = ui::make(xmFormWidgetClass, root_, size);
    attachAll(mainForm_);
    Widget bar = ui::menuBar(mainForm_);
    XtVaSetValues(bar, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, nullptr);
    buildMenus(bar);
    XtManageChild(bar); // not before it has its menus: Help would stay at the left when the window is made again
    Widget header = header_ = ui::make(xmFormWidgetClass, mainForm_, ui::Args()(XmNtopAttachment, XmATTACH_WIDGET)(XmNtopWidget, bar)(XmNleftAttachment, XmATTACH_FORM)(XmNrightAttachment, XmATTACH_FORM));
    account_ = ui::button(header, " ", {});
    XtVaSetValues(account_, XmNleftAttachment, XmATTACH_NONE, XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNrightOffset, 8, XmNtopOffset, 4, XmNbottomOffset, 4, nullptr);
    path_ = ui::label(header, " ", ui::Font::Heading);
    XtVaSetValues(path_, XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftOffset, 10, XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, account_, XmNalignment, XmALIGNMENT_BEGINNING, nullptr);
    accountMenu_ = ui::popupMenu(header);
    accountLabels_[0] = ui::label(accountMenu_, " ", ui::Font::Bold);
    accountLabels_[1] = ui::label(accountMenu_, " ");
    accountLabels_[2] = ui::label(accountMenu_, " ");
    ui::menuSeparator(accountMenu_);
    ui::menuItem(accountMenu_, T("ChangePictureToolStripMenuItem.Text"), [this] { ui::start([this] { return changePicture(); }); });
    removePicture_ = ui::menuItem(accountMenu_, T("RemovePictureToolStripMenuItem.Text"), [this] { if (session_) { removeAccountPicture(session_->account); showAccount(); } });
    ui::menuItem(accountMenu_, T("AccountSignOutToolStripMenuItem.Text"), [this] { leave([this] { ui::start([this]() -> Task<> { co_await signOut(); showSignIn(); }); }); });
    ui::on(account_, XmNactivateCallback, [this](XtPointer d) { if (auto e = static_cast<XmPushButtonCallbackStruct *>(d)->event) ui::popup(accountMenu_, e); });

    linkBar_ = ui::make(xmFormWidgetClass, mainForm_, ui::Args()(XmNshadowThickness, 1)(XmNshadowType, XmSHADOW_ETCHED_IN)(XmNtopAttachment, XmATTACH_WIDGET)(XmNtopWidget, header)(XmNleftAttachment, XmATTACH_FORM)(XmNrightAttachment, XmATTACH_FORM)(XmNleftOffset, 8)(XmNrightOffset, 8));
    linkButton_ = ui::button(linkBar_, T("TryNow.Label"), [this] {
        if (link_ == Link::Ended) ui::start([this]() -> Task<> { co_await signOut(); showSignIn(); });
        else hurry_ = true;
    });
    XtVaSetValues(linkButton_, XmNleftAttachment, XmATTACH_NONE, XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNtopOffset, 3, XmNbottomOffset, 3, XmNrightOffset, 4, nullptr);
    linkText_ = ui::label(linkBar_, " ", ui::Font::Bold);
    XtVaSetValues(linkText_, XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, linkButton_, XmNleftOffset, 6, XmNalignment, XmALIGNMENT_BEGINNING, nullptr);

    nav_ = std::make_unique<ui::Table>(mainForm_, std::vector<ui::Column>{{"", 26}});
    Dimension wide = 0;
    XtVaGetValues(nav_->widget, XmNwidth, &wide, nullptr);
    XtVaSetValues(nav_->widget, XmNresizePolicy, XmRESIZE_NONE, XmNwidth, navWide_ = std::max(wide, Dimension(ui::scaled(190))), XmNrightAttachment, XmATTACH_NONE, XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, linkBar_, XmNleftAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNleftOffset, 8, XmNtopOffset, 6, XmNbottomOffset, 8, nullptr);
    nav_->onSelect = [this] {
        std::string key = nav_->current();
        if (key.empty() || key == key_) { if (key.empty()) nav_->select({key_}); return; }
        navigate(key);
    };
    pageArea_ = ui::make(xmFormWidgetClass, mainForm_, ui::Args()(XmNresizePolicy, XmRESIZE_NONE)(XmNtopAttachment, XmATTACH_WIDGET)(XmNtopWidget, linkBar_)(XmNleftAttachment, XmATTACH_WIDGET)(XmNleftWidget, nav_->widget)(XmNrightAttachment, XmATTACH_FORM)(XmNbottomAttachment, XmATTACH_FORM));
    showLinkBar(false);
}
// A form keeps the room of a hidden widget wrong, so what is below hangs on the header then.
void Shell::showLinkBar(bool on) {
    for (Widget w : {nav_->widget, pageArea_}) XtVaSetValues(w, XmNtopWidget, on ? linkBar_ : header_, nullptr);
    ui::show(linkBar_, on);
}
void Shell::fillNodes() {
    nodes_ = {{"section:server", T("ServerNode.Text"), 0}, {"OverviewNode", T("OverviewToolStripMenuItem.Text"), 1}, {"SettingsNode", T("Settings.Label"), 1}, {"JobsNode", T("JobsToolStripMenuItem.Text"), 1}, {"MulticastNode", T("Multicast.Label"), 1},
              {"ImageGroupsNode", T("InstallImages.Label"), 0}};
    for (auto &g : imageGroups_.items()) nodes_.push_back({"ImageGroup:" + g.str("name"), g.str("name"), 1});
    nodes_.push_back({"section:drivers", T("Drivers.Label"), 0});
    nodes_.push_back({"DriverPackagesNode", T("DriverPackagesToolStripMenuItem.Text"), 1});
    nodes_.push_back({"DriverGroupsNode", T("DriverGroupsToolStripMenuItem.Text"), 1});
    for (auto &g : driverGroups_.items()) nodes_.push_back({"DriverGroup:" + g.str("name"), g.str("name"), 2});
    nodes_.push_back({"section:clients", T("Clients.Label"), 0});
    nodes_.push_back({"ComputersNode", T("KnownComputersToolStripMenuItem.Text"), 1});
    nodes_.push_back({"PendingNode", T("PendingDevicesToolStripMenuItem.Text"), 1});
    nodes_.push_back({"ClientLogsNode", T("ClientLogsToolStripMenuItem.Text"), 1});
    std::vector<ui::Row> rows;
    for (auto &n : nodes_) rows.push_back({n.key, {std::string(size_t(n.level) * 5, ' ') + n.text}});
    std::string wanted = key_;
    int widest = 0;
    for (auto &row : rows) widest = std::max(widest, ui::textWidth(row.cells[0]));
    navWide_ = Dimension(std::clamp(widest + 44, ui::scaled(190), ui::scaled(260)));
    XtVaSetValues(nav_->widget, XmNwidth, navWide_, nullptr);
    nav_->setRows(std::move(rows));
    nav_->select({wanted});
}
// The page has changes that would be lost: saves them, lets them go, or stays.
Task<bool> Shell::mayLeave() {
    if (!page_ || !page_->hasEdits()) co_return true;
    Strings buttons{ui::plain(tr("SettingsPage", "btnSave.Text")), tr("Motif", "Discard"), ui::plain(tr("MessageBox", "Cancel.Button"))};
    int answer = co_await ui::ask(ui::Kind::Warning, tr("Motif", "Unsaved"), buttons);
    if (answer == 0 && page_) co_await page_->saveEdits();
    co_return answer != 2;
}
void Shell::leave(std::function<void()> then) {
    if (!page_ || !page_->hasEdits()) { then(); return; }
    if (ui::Dialog::anyOpen()) return;
    ui::start([this, then]() -> Task<> { if (co_await mayLeave()) then(); });
}
void Shell::navigate(const std::string &wanted, bool sure) {
    if (!sure && wanted != key_ && page_ && page_->hasEdits()) {
        nav_->select({key_});
        leave([this, wanted] { navigate(wanted, true); });
        return;
    }
    if (!session_ || ui::Dialog::anyOpen()) return;
    std::string key = wanted;
    if (key.starts_with("section:"))
        for (size_t i = 0; i + 1 < nodes_.size(); ++i) if (nodes_[i].key == key) { key = nodes_[i + 1].key; break; }
    if (key != key_ || !page_) {
        key_ = key;
        showPage();
    }
    if (nav_->current() != key_) nav_->select({key_});
}
void Shell::closePage() {
    if (auto p = std::exchange(page_, nullptr)) p->destroy();
}
void Shell::showPage() {
    closePage();
    std::string name = key_, parent;
    for (auto &n : nodes_) { if (n.level == 0) parent = n.text; if (n.key == key_) { name = n.level ? parent + "  >  " + n.text : n.text; break; } }
    ui::setLabel(path_, session_->api->endpoint.host + "  >  " + name);
    page_ = createPage(key_, context_);
    pageStale_ = false;
    refreshed_ = nowSeconds();
    page_->create(pageArea_);
}
void Shell::setGroups(const char *prefix, Json groups) {
    if (!session_) return;
    (strcmp(prefix, "ImageGroup:") ? driverGroups_ : imageGroups_) = groups;
    auto &list = groups.items();
    if (key_.starts_with(prefix) && std::none_of(list.begin(), list.end(), [&](auto &g) { return prefix + g.str("name") == key_; })) {
        key_ = strcmp(prefix, "ImageGroup:") ? "DriverGroupsNode" : "ImageGroupsNode"; // its page is about nothing now
        fillNodes();
        // The page that calls this may still be at work.
        runLater(0, [this, key = key_] { if (session_ && key_ == key) showPage(); });
        return;
    }
    fillNodes();
}
Task<> Shell::readGroups() {
    int g = generation_;
    if (!session_) co_return;
    auto api = session_->api;
    try {
        Json images = co_await api->get("api/image-groups");
        Json drivers = co_await api->get("api/driver-groups");
        if (g != generation_) co_return;
        if (!(images == imageGroups_)) setGroups("ImageGroup:", images);
        if (!(drivers == driverGroups_)) setGroups("DriverGroup:", drivers);
    } catch (const std::exception &) {} // the page tells what is wrong
}
Task<> Shell::checkWds() {
    int g = generation_;
    if (!session_->admin) co_return;
    bool installed = false;
    try { installed = (co_await session_->api->get("api/server/wds")).flag("installed"); } catch (const std::exception &) {}
    if (g != generation_ || !installed) co_return;
    wds_ = true;
    XtManageChild(wdsItem_);
}
Task<> Shell::tool(std::function<Task<>()> work) {
    if (session_ && !ui::Dialog::anyOpen()) co_await work();
}
void Shell::showAccount() {
    if (!session_) return;
    Display *d = XtDisplay(ui::top);
    Bitmap p = accountPicture(session_->account);
    Pixmap small = p.width ? makePixmap(p.crop(0, 0, p.width, 28)) : None, large = p.width ? makePixmap(p.crop(0, 0, p.width, 96)) : None;
    if (!small) small = initialsPixmap(session_->account, 28);
    if (!large) large = initialsPixmap(session_->account, 96);
    ui::setLabel(account_, session_->account);
    XtVaSetValues(account_, XmNlabelType, XmPIXMAP_AND_STRING, XmNlabelPixmap, small, XmNpixmapTextPadding, 8, nullptr);
    if (smallPicture_) XFreePixmap(d, smallPicture_);
    if (picture_) XFreePixmap(d, picture_);
    smallPicture_ = small;
    picture_ = large;
    const char *how[] = {"Ticket", "OtherAccount", "Password"};
    ui::setLabel(accountLabels_[0], session_->account);
    std::string role = describeValue("Role", session_->role);
    ui::setLabel(accountLabels_[1], role + "  -  " + (session_->method == Password ? T("PasswordSign.Label") : tr("Motif", how[session_->method])));
    ui::setLabel(accountLabels_[2], trf(section, "Server.Label", session_->api->endpoint.host));
    ui::enable(removePicture_, p.width > 0);
    XtVaSetValues(ui::top, XmNtitle, trf(section, "DISMToolsSystemDeploymentServicesManager.Label", session_->api->endpoint.host).c_str(), nullptr);
}
Task<> Shell::changePicture() {
    if (!session_ || ui::Dialog::anyOpen()) co_return;
    std::string account = session_->account, file = co_await ui::openFile(trf(section, "ChoosePicture.Label", account)), problem;
    if (file.empty()) co_return;
    try {
        Bitmap chosen = co_await background([file] { return Bitmap::read(file); });
        Bitmap part = co_await cropDialog(chosen);
        if (!part.width) co_return;
        saveAccountPicture(account, part);
        showAccount();
    } catch (const std::exception &e) { problem = e.what(); }
    if (!problem.empty()) throw std::runtime_error(trf(section, "PictureCouldNotUsed.Message", problem));
}

// ---------------------------------------------------------------- Live updates
void Shell::setLink(Link state) {
    link_ = state;
    std::string host = session_ ? session_->api->endpoint.host : "";
    if (state == Link::Fine) { showLinkBar(false); return; }
    ui::setTone(linkText_, state == Link::Restored ? Tone::Good : Tone::Bad);
    ui::setLabel(linkText_, state == Link::Lost ? trf(section, "ConnectionLost.Message", host, lostAt_) : state == Link::Ended ? trf(section, "SessionEnded.Message", host) : trf(section, "ConnectionRestored.Message", host), 110);
    ui::setLabel(linkButton_, state == Link::Ended ? T("SignInAgain.Label") : T("TryNow.Label"));
    ui::show(linkButton_, state != Link::Restored);
    showLinkBar(true);
    if (state == Link::Restored)
        runLater(5000, [this, g = generation_] { if (g == generation_ && link_ == Link::Restored) setLink(Link::Fine); });
}
// A page could not reach the server: finds out whether the connection is lost.
Task<> Shell::checkConnection() {
    if (checking_ || !session_ || link_ == Link::Lost || link_ == Link::Ended) co_return;
    checking_ = true;
    int g = generation_;
    auto api = session_->api;
    bool lost = false;
    co_await delay(1000);
    try { co_await api->get("api/auth/me"); } catch (const ApiError &e) { lost = e.status == 0; }
    checking_ = false;
    if (g != generation_ || !lost || link_ == Link::Lost || link_ == Link::Ended) co_return;
    lostAt_ = formatDate(isoUtc(nowSeconds()));
    setLink(Link::Lost);
}
Task<> Shell::watch(int generation) {
    auto api = session_->api;
    std::string token;
    int failures = 0;
    bool supported = true;
    while (generation == generation_) {
        bool quick = failures > 0 || token.empty() || link_ == Link::Lost;
        int status = 200;
        Json answer;
        try {
            if (supported) {
                Client::Request r;
                r.method = "GET";
                r.path = "api/changes" + query({{"since", token}, {"wait", quick ? "0" : "15"}});
                r.timeoutMs = quick ? 8000 : 23000;
                answer = co_await api->send(r);
            } else {
                if (!quick) co_await delay(1000ul * unsigned(page_ ? page_->pollSeconds() : 15));
                if (generation != generation_) co_return;
                co_await api->get("api/auth/me");
                if (page_ && !page_->topics().empty()) pageStale_ = true;
                treeStale_ = true;
                if (quick) token = "-";
            }
        } catch (const ApiError &e) { status = e.status; }
        catch (const std::exception &) { status = 0; }
        if (generation != generation_) co_return;
        if (status == 404 && supported) { supported = false; token.clear(); continue; } // an older server
        if (status != 200) {
            ++failures;
            if (failures >= 2 && (status == 401 || status == 403)) { setLink(Link::Ended); co_return; } // once can be chance
            if (failures >= 2 && link_ != Link::Lost) { lostAt_ = formatDate(isoUtc(nowSeconds())); setLink(Link::Lost); }
            static const int pauses[] = {1, 2, 3, 5, 10, 15};
            hurry_ = false;
            for (int i = pauses[std::min(failures - 1, 5)] * 4; i > 0 && !hurry_ && generation == generation_; --i) co_await delay(250);
            continue;
        }
        failures = 0;
        if (link_ == Link::Lost) {
            if (page_ && !page_->topics().empty()) pageStale_ = true; // not the settings: they may have edits
            treeStale_ = true;
            setLink(Link::Restored);
            if (!supported) { supported = true; token.clear(); continue; } // it may have been updated meanwhile
        }
        if (!supported) continue;
        std::string now = answer.str("token");
        if (!token.empty() && now != token) {
            auto changed = answer.strings("changed");
            std::set<std::string> topics(changed.begin(), changed.end());
            bool all = answer.flag("all");
            auto wanted = page_ ? page_->topics() : Strings();
            if ((all && !wanted.empty()) || std::any_of(wanted.begin(), wanted.end(), [&](auto &t) { return topics.count(t) > 0; })) pageStale_ = true;
            if (all || topics.count("imageGroups") || topics.count("driverGroups")) treeStale_ = true;
        }
        if (now.empty()) co_await delay(5000); // never in a tight loop
        token = now.empty() ? "-" : now;
        if (quick) co_await delay(200);
    }
}
// Refreshes what is out of date while nothing else goes on, and locks an idle session.
Task<> Shell::tick() {
    while (true) {
        co_await delay(500);
        if (settingsChanged && !closing_ && !busy_ && !ui::Dialog::anyOpen() && (!page_ || (page_->canRefresh() && !page_->hasEdits()))) {
            settingsChanged = false;
            if (ui::fontsChanged()) rebuild();
        }
        if (!session_ || locked_ || closing_) continue;
        // Most widgets do not ask for the movements of the pointer, so look where it is.
        if (int x, y; ui::pointerInside(x, y) && (x != pointerX_ || y != pointerY_)) { pointerX_ = x; pointerY_ = y; lastActivity = upSeconds(); }
        if (ui::Dialog::anyOpen() || busy_) { lastActivity = upSeconds(); continue; } // a job that runs is not sitting idle
        if (prefs_.idleLockMinutes > 0 && upSeconds() - lastActivity > prefs_.idleLockMinutes * 60) { lock(); continue; }
        if (link_ == Link::Lost || link_ == Link::Ended || !page_ || !page_->canRefresh()) continue;
        double since = nowSeconds() - refreshed_;
        if (page_->alwaysPoll() && since >= page_->pollSeconds()) pageStale_ = true;
        if (since < pause_) continue;
        if (std::exchange(treeStale_, false)) co_await readGroups();
        if (!page_ || !std::exchange(pageStale_, false)) continue;
        double from = nowSeconds();
        auto page = page_;
        co_await page->refresh();
        refreshed_ = nowSeconds();
        pause_ = std::clamp((refreshed_ - from) * 10, 1.0, 30.0);
    }
}

// ---------------------------------------------------------------- Lock
void Shell::lock() {
    if (!session_ || locked_ || ui::Dialog::anyOpen()) return;
    locked_ = true;
    showMain(false);
    ui::start([this] { return askPassword(); });
}
Task<> Shell::askPassword() {
    int gate = ++gates_;
    bool good = false;
    XtVaSetValues(ui::top, XmNtitle, trf(section, "DISMToolsSystemDeploymentServicesManager.Message", session_->api->endpoint.host).c_str(), nullptr);
    {
        ui::Dialog d(T("lblLockTitle.Text"));
        d.guard(false);
        ui::Box &l = d.body;
        l.add(ui::label(l.form, T("lblLockTitle.Text"), ui::Font::Title));
        l.add(ui::label(l.form, T("YourCurrentSessionHasBeen.Message"), ui::Font::Body, Tone::Normal, 75));
        l.add(ui::separator(l.form));
        ui::Box who = ui::Box::row(l.form, 12);
        Widget picture = who.add(ui::label(who.form, " "));
        XtVaSetValues(picture, XmNlabelType, XmPIXMAP, XmNlabelPixmap, picture_, nullptr);
        who.add(ui::label(who.form, session_->account + "\n" + describeValue("Role", session_->role) + "\n" + trf(section, "Server.Label", session_->api->endpoint.host), ui::Font::Bold), true);
        who.done();
        l.add(who.form);
        ui::Fields f(l.form, 32);
        f.secret("password", T("lblLockPassword.Text")).done();
        l.add(f.form());
        d.buttons(T("btnUnlock.Text"), T("btnLockSignOut.Text"));
        d.accept = [this] { return unlock(); };
        d.width = 560;
        fields_.reset();
        lockFields_ = &f;
        gate_ = &d;
        runLater(100, [gone = d.gone(), w = f.input("password")] { if (!*gone) ui::focus(w); });
        good = co_await d.run();
    }
    if (gate != gates_) co_return; // another one took its place
    gate_ = nullptr;
    if (!good) { co_await signOut(); showSignIn(); co_return; }
    locked_ = false;
    lastActivity = upSeconds();
    pageStale_ = treeStale_ = true;
    showAccount();
    showMain(true);
    if (link_ == Link::Ended) { // a new sign-in goes on where the old one stopped
        setLink(Link::Fine);
        int n = ++generation_;
        spawn([this, n]() -> Task<> { co_await watch(n); });
    }
}
Task<bool> Shell::unlock() {
    if (!locked_ || busy_ || !session_) co_return false;
    std::string password = lockFields_->str("password"), problem;
    if (password.empty()) throw std::runtime_error(T("EnterPassword.Message"));
    auto s = session_;
    busy_ = true;
    gate_->setStatus(T("Unlocking.Message"));
    try {
        std::string name;
        if (s->method == Password) {
            Json body;
            bool wrong = false;
            try { co_await s->api->post("api/auth/login", body.set("userName", s->typedUser).set("password", password)); }
            catch (const ApiError &e) { if (e.status != 401) throw; wrong = true; }
            if (wrong) throw std::runtime_error(T("WrongPasswordAccountCannotSign.Message"));
        } else {
            // The ticket is still there, so only the password shows who is at the keyboard.
            std::string user = s->typedUser;
            if (s->method == Ticket) {
                user = co_await background([] {
                    std::string out = runProgram({"klist"}, {}, {"LC_ALL=C"}).output;
                    size_t at = out.find("Default principal: ");
                    return at == std::string::npos ? std::string() : trim(out.substr(at + 19, out.find('\n', at) - at - 19));
                });
                if (user.empty()) throw std::runtime_error(tr("Motif", "NoTicket"));
            }
            co_await background([user, password] { kerberosSignIn(user, password); return true; });
            if (s->method == Ticket) forgetKerberosTicket();
        }
        name = (co_await s->api->get("api/auth/me")).str("name");
        if (!sameText(name, s->account)) throw std::runtime_error(trf(section, "CannotUnlockConnectionSignedAs.Message", name, s->account));
    } catch (const std::exception &e) { problem = describeError(e); }
    busy_ = false;
    lockFields_->set("password", "");
    if (problem.empty()) co_return true;
    runLater(100, [this, n = gates_, w = lockFields_->input("password")] { if (n == gates_ && gate_) ui::focus(w); });
    throw std::runtime_error(problem);
}
} // namespace

int main(int argc, char **argv) {
    std::string server;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--version") { puts("sdsman-motif " SDSMAN_VERSION); return 0; }
        if (a == "--help" || a == "-h") { puts("Usage: sdsman-motif [--server HOST[:PORT]] [X toolkit options]\nManages a DISMTools System Deployment Services server."); return 0; }
        if (a == "--server" && i + 1 < argc) server = argv[++i];
    }
    signal(SIGPIPE, SIG_IGN);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    ui::init(argc, argv);
    loadLanguages(Preferences::load().language);
    ui::setFonts(Preferences::load().font);
    static Shell shell;
    shell.start(server);
    while (!XtAppGetExitFlag(ui::app)) {
        XEvent e;
        XtAppNextEvent(ui::app, &e);
        if (e.type == KeyPress || e.type == ButtonPress || e.type == MotionNotify) shell.lastActivity = upSeconds();
        if (isSettingsEvent(e)) shell.settingsChanged = true;
        if (!ui::handleDrop(e) && !ui::cancelsDialog(e)) XtDispatchEvent(&e);
    }
    return 0;
}
