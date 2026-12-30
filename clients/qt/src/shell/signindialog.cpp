#include "signindialog.h"

#include "core/secretstore.h"
#include "settingsmenu.h"
#include "ui/theme.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QToolButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("MainForm");
constexpr Loc own("LinuxSignIn");

QString colons(const QByteArray &digest)
{
    return QString::fromLatin1(digest.toHex(':').toUpper());
}

Task<> forget(QString server, QString userName)
{
    try {
        co_await SecretStore::remove(server, userName);
    } catch (const std::exception &e) {
        qWarning("The saved password was not removed: %s", e.what());
    }
}
}

bool askToTrust(QWidget *parent, Preferences &preferences, CertificateTrust &trust, const QString &host, const UntrustedCertificateError &error)
{
    const QSslCertificate certificate = error.certificate();
    QStringList problems;
    const QList<QSslError> errors = error.errors();
    for (const QSslError &one : errors) {
        if (!problems.contains(one.errorString()))
            problems << one.errorString();
    }
    // Windows shows the SHA-1 digest of a certificate, so both are here to compare.
    const QString thumbprint = u"SHA-256 %1\n        SHA-1 %2"_s.arg(colons(certificate.digest(QCryptographicHash::Sha256)), colons(certificate.digest(QCryptographicHash::Sha1)));
    const auto name = [](const QStringList &common, const QString &full) { return common.isEmpty() ? full : common.join(", "_L1); };
    QMessageBox box(QMessageBox::Warning, loc("UntrustedCertificate.Label"),
                    loc.f("CertificateNotTrustedComputerIssued.Message", host, u"\n"_s, name(certificate.subjectInfo(QSslCertificate::CommonName), certificate.subjectDisplayName()),
                          name(certificate.issuerInfo(QSslCertificate::CommonName), certificate.issuerDisplayName()), certificate.effectiveDate(), certificate.expiryDate(), thumbprint, problems.join(", "_L1)),
                    QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    const QPushButton *yes = box.addButton(own("Trust.Label"), QMessageBox::AcceptRole);
    // Trusting a server is not for a quick Enter.
    QPushButton *no = box.addButton(Loc("MessageBox")("Cancel.Button"), QMessageBox::RejectRole);
    box.setDefaultButton(no);
    box.setEscapeButton(no);
    box.exec();
    if (box.clickedButton() != yes)
        return false;
    trust.trust(certificate);
    preferences.trustedCertificates = trust.toList();
    preferences.save();
    return true;
}

SignInDialog::SignInDialog(Preferences &preferences, const QString &message, QWidget *parent)
    : AsyncDialog(loc("Form.Text"), parent)
    , m_preferences(preferences)
    , m_hasWallet(SecretStore::isAvailable())
    , m_server(new QLineEdit(preferences.serverAddress))
    , m_https(new QCheckBox(loc("cbHttps.Text")))
    , m_ticket(new QRadioButton(loc("rbWindowsSignIn.Text")))
    , m_account(new QRadioButton(loc("rbOtherUserSignIn.Text")))
    , m_password(new QRadioButton(loc("rbPasswordSignIn.Text")))
    , m_userName(new QLineEdit)
    , m_secret(new QLineEdit)
    , m_remember(new QCheckBox(loc("cbRememberWithHello.Text")))
{
    body()->addStrut(480); // longer translations make the dialog wider
    auto *header = new QHBoxLayout;
    auto *picture = new QLabel;
    picture->setPixmap(QIcon(u":/data/sdsman-qt-256.png"_s).pixmap(64));
    header->addWidget(picture);
    auto *titles = new QVBoxLayout;
    titles->addStretch(1);
    titles->addWidget(makeLabel(loc("Label1.Text"), true));
    auto *title = makeLabel(loc("Label2.Text"));
    title->setFont(Theme::scaled(1.3));
    titles->addWidget(title);
    titles->addStretch(1);
    header->addLayout(titles, 1);
    body()->addLayout(header);
    body()->addSpacing(8);

    auto *form = new QFormLayout;
    m_server->setPlaceholderText(u"sds.example.com"_s);
    m_server->setToolTip(own("ServerHint.Message"));
    form->addRow(loc("Label3.Text"), m_server);
    m_https->setChecked(preferences.useHttps);
    form->addRow(QString(), m_https);
    form->addItem(new QSpacerItem(0, 8));
    form->addRow(m_ticket);
    form->addRow(m_account);
    form->addRow(m_password);
    form->addRow(loc("lblUserName.Text"), m_userName);
    m_secret->setEchoMode(QLineEdit::Password);
    form->addRow(loc("lblPassword.Text"), m_secret);
    m_remember->setChecked(m_hasWallet && preferences.rememberPassword);
    m_remember->setToolTip(m_hasWallet ? QString() : own("NoWallet.Message"));
    form->addRow(QString(), m_remember);
    body()->addLayout(form);
    body()->addStretch(1);
    if (!Kerberos::isAvailable()) {
        m_ticket->setEnabled(false);
        m_ticket->setToolTip(own("NotBuilt.Message"));
    }

    auto *settings = new QPushButton(Theme::icon(u"configure settings-configure"_s), loc("Settings.Label"));
    settings->setAutoDefault(false);
    auto *menu = new QMenu(settings);
    SettingsMenu::addTo(menu, preferences, [self = QPointer<SignInDialog>(this)] {
        if (self) {
            self->remember();
            Q_EMIT self->languageChanged();
        }
    });
    SettingsMenu::addMnemonics(menu->actions());
    settings->setMenu(menu);
    buttons()->addButton(settings, QDialogButtonBox::ResetRole);
    m_signIn = buttons()->addButton(loc("btnSignIn.Text"), QDialogButtonBox::ActionRole);
    m_signIn->setIcon(Theme::icon(u"system-log-in go-next dialog-ok"_s));
    m_signIn->setDefault(true);
    QPushButton *quit = buttons()->addButton(loc("ExitToolStripMenuItem.Text"), QDialogButtonBox::RejectRole);
    quit->setIcon(Theme::icon(u"application-exit"_s));
    connect(m_signIn, &QPushButton::clicked, this, [this] { runAction([this] { return signIn(); }); });

    const bool canUseTicket = m_ticket->isEnabled();
    (preferences.signInMode == "Ticket"_L1 && canUseTicket ? m_ticket : preferences.signInMode == "Account"_L1 ? m_account : m_password)->setChecked(true);
    for (const QRadioButton *button : {m_ticket, m_account, m_password})
        connect(button, &QRadioButton::toggled, this, [this](bool on) {
            if (on)
                updateFields();
        });
    connect(m_remember, &QCheckBox::toggled, this, &SignInDialog::updateFields);
    connect(m_userName, &QLineEdit::textEdited, this, [this] { m_secret->setPlaceholderText({}); });
    updateFields();
    if (m_server->text().isEmpty())
        m_server->setFocus();
    else if (mode() == AuthMode::Ticket)
        m_signIn->setFocus();
    else
        (m_userName->text().isEmpty() ? m_userName : m_secret)->setFocus();
    if (!message.isEmpty())
        messages()->showMessage(message, MessageBar::Error);
}

AuthMode SignInDialog::mode() const
{
    return m_ticket->isChecked() ? AuthMode::Ticket : m_account->isChecked() ? AuthMode::Account : AuthMode::Password;
}

void SignInDialog::updateFields()
{
    const AuthMode now = mode();
    m_userName->setEnabled(now != AuthMode::Ticket);
    m_secret->setEnabled(now != AuthMode::Ticket);
    m_remember->setEnabled(m_hasWallet && now == AuthMode::Password);
    if (!m_userName->isModified())
        m_userName->setText(now == AuthMode::Password ? m_preferences.userName : now == AuthMode::Account ? m_preferences.otherUserName : QString());
    const bool isSaved = now == AuthMode::Password && m_hasWallet && m_remember->isChecked() && m_preferences.rememberPassword && !m_userName->text().isEmpty() && m_userName->text() == m_preferences.userName;
    m_secret->setPlaceholderText(isSaved ? loc("SavedLeaveEmptyUseWindows.Message") : QString());
}

void SignInDialog::remember()
{
    const AuthMode now = mode();
    m_preferences.serverAddress = m_server->text().trimmed();
    m_preferences.useHttps = m_https->isChecked();
    m_preferences.signInMode = now == AuthMode::Ticket ? u"Ticket"_s : now == AuthMode::Account ? u"Account"_s : u"Password"_s;
    if (now == AuthMode::Password)
        m_preferences.userName = m_userName->text().trimmed();
    else if (now == AuthMode::Account)
        m_preferences.otherUserName = m_userName->text().trimmed();
}

Task<QString> SignInDialog::password(QString server, QString userName, bool *wasSaved)
{
    if (!m_secret->text().isEmpty() || mode() != AuthMode::Password || !m_hasWallet || !m_remember->isChecked())
        co_return m_secret->text();
    QString saved;
    try {
        saved = co_await SecretStore::load(server, userName);
    } catch (const std::exception &e) {
        qWarning("The wallet did not give the password: %s", e.what());
    }
    *wasSaved = !saved.isEmpty();
    co_return saved;
}

Task<std::shared_ptr<Session>> SignInDialog::connectTo(Endpoint endpoint, AuthMode mode, QString userName, QString password)
{
    const auto trust = std::make_shared<CertificateTrust>(m_preferences.trustedCertificates);
    for (bool asked = false;; asked = true) {
        std::optional<UntrustedCertificateError> untrusted;
        try {
            co_return co_await Session::signIn(endpoint, mode, userName, password, trust);
        } catch (const UntrustedCertificateError &e) {
            untrusted = e;
        } catch (const ApiError &e) {
            if (e.status() == 401)
                throw ApiError(401, mode == AuthMode::Password ? loc("WrongUserNamePasswordAccount.Message") : own(mode == AuthMode::Ticket ? "TicketRejected.Message" : "AccountRejected.Message"));
            // The answer of an SDS server says what is wrong; another program just does not know the address.
            if (e.status() == 404 && e.problem().isEmpty())
                throw ApiError(404, loc("ServerDoesNotOfferSDS.Message"));
            throw;
        }
        if (asked || !askToTrust(this, m_preferences, *trust, endpoint.host, *untrusted))
            throw AppError(loc("SignCancelledServersCertificateNot.Message"));
    }
}

Task<> SignInDialog::signIn()
{
    const auto refuse = [](QLineEdit *field, const QString &problem) {
        QTimer::singleShot(0, field, [field] { field->setFocus(); });
        throw AppError(problem);
    };
    messages()->clear();
    const AuthMode wanted = mode();
    const QString userName = m_userName->text().trimmed();
    Endpoint endpoint;
    try {
        endpoint = Endpoint::parse(m_server->text(), m_https->isChecked());
    } catch (const AppError &e) {
        refuse(m_server, e.message());
    }
    const QString server = endpoint.url();
    QString secret;
    bool wasSaved = false;
    if (wanted != AuthMode::Ticket) {
        if (userName.isEmpty())
            refuse(m_userName, loc("EnterUserNameDOMAINUser.Message"));
        secret = co_await password(server, userName, &wasSaved);
        if (secret.isEmpty())
            refuse(m_secret, loc("EnterPassword.Message"));
    }

    std::shared_ptr<Session> session;
    QString problem;
    bool isWrong = false;
    try {
        session = co_await connectTo(endpoint, wanted, userName, secret);
    } catch (const ApiError &e) {
        problem = describeError(e);
        isWrong = e.status() == 401;
    } catch (const std::exception &e) {
        problem = describeError(e);
    }
    if (!session) {
        if (wasSaved && isWrong) {
            problem = loc("PasswordSavedWindowsHelloNo.Message");
            m_preferences.rememberPassword = false;
            m_preferences.save();
            m_secret->setPlaceholderText({});
            co_await forget(server, userName);
        }
        m_secret->clear();
        refuse(wanted == AuthMode::Ticket ? m_server : m_secret, problem);
    }

    remember();
    if (wanted == AuthMode::Password && m_hasWallet) {
        const bool keep = m_remember->isChecked();
        try {
            if (keep && !wasSaved)
                co_await SecretStore::save(server, userName, secret);
            else if (!keep && m_preferences.rememberPassword)
                co_await SecretStore::remove(server, userName);
            m_preferences.rememberPassword = keep;
        } catch (const std::exception &e) {
            warning = loc.f("PasswordCouldNotSavedWindows.Message", describeError(e));
            m_preferences.rememberPassword = false;
        }
    }
    m_preferences.save();
    m_secret->clear();
    result = {session, userName};
    accept();
}
