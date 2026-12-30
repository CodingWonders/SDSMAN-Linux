#include "lockdialog.h"

#include "accountpicture.h"
#include "core/format.h"
#include "ui/theme.h"

#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

static constexpr Loc loc("MainForm");

LockDialog::LockDialog(const SignInResult &signIn, Preferences &preferences, QWidget *parent)
    : AsyncDialog(loc.f("DISMToolsSystemDeploymentServicesManager.Message", signIn.session->endpoint().host), parent)
    , m_signIn(signIn)
    , m_preferences(preferences)
    , m_password(new QLineEdit)
{
    body()->addStrut(460); // longer translations make the dialog wider
    const Session &session = *signIn.session;
    auto *title = makeLabel(loc("lblLockTitle.Text"));
    title->setFont(Theme::scaled(1.3));
    body()->addWidget(title);
    body()->addWidget(makeLabel(Loc("LinuxShell")("Locked.Message")));
    body()->addSpacing(8);
    auto *who = new QHBoxLayout;
    auto *picture = new QLabel;
    picture->setPixmap(AccountPicture::round(session.accountName(), 72, devicePixelRatioF()));
    who->addWidget(picture);
    who->addWidget(makeLabel(session.accountName() + u'\n' + describe("Role", session.role()) + u'\n' + loc.f("Server.Label", session.endpoint().host)), 1);
    body()->addLayout(who);
    body()->addSpacing(8);
    auto *form = new QFormLayout;
    m_password->setEchoMode(QLineEdit::Password);
    form->addRow(loc("lblLockPassword.Text"), m_password);
    body()->addLayout(form);
    body()->addStretch(1);
    QPushButton *unlock = buttons()->addButton(loc("btnUnlock.Text"), QDialogButtonBox::AcceptRole);
    unlock->setIcon(Theme::icon(u"object-unlocked unlock"_s));
    unlock->setDefault(true);
    QPushButton *signOut = buttons()->addButton(loc("btnLockSignOut.Text"), QDialogButtonBox::DestructiveRole);
    signOut->setIcon(Theme::icon(u"system-log-out"_s));
    connect(signOut, &QPushButton::clicked, this, &LockDialog::reject);
    m_password->setFocus();
}

Task<Json> LockDialog::check(QString password)
{
    static constexpr Loc own("LinuxSignIn");
    Session &session = *m_signIn.session;
    switch (session.mode()) {
    case AuthMode::Password:
        try {
            co_await session.api().post(u"api/auth/login"_s, Json{{u"userName"_s, m_signIn.userName}, {u"password"_s, password}});
        } catch (const ApiError &e) {
            if (e.status() != 401)
                throw;
            throw AppError(loc("WrongPasswordAccountCannotSign.Message"));
        }
        break;
    case AuthMode::Ticket: {
        // The ticket is still there, so only its password shows who is at the keyboard.
        const QString principal = co_await runInThread([] { return Kerberos::currentPrincipal(); });
        if (principal.isEmpty())
            throw AppError(own("TicketGone.Message"));
        co_await runInThread([principal, password] { return Kerberos::signIn(principal, password); });
        break;
    }
    case AuthMode::Account: {
        // Signs in from the start; the connections of the session keep the account they have.
        const auto trust = std::make_shared<CertificateTrust>(m_preferences.trustedCertificates);
        try {
            const auto other = co_await Session::signIn(session.endpoint(), AuthMode::Account, m_signIn.userName, password, trust);
            if (!sameText(other->accountName(), session.accountName()))
                throw AppError(loc.f("CannotUnlockConnectionSignedAs.Message", other->accountName(), session.accountName()));
        } catch (const ApiError &e) {
            if (e.status() != 401)
                throw;
            throw AppError(loc("WrongPasswordAccountCannotSign.Message"));
        }
        break;
    }
    }
    co_return co_await session.api().getObject(u"api/auth/me"_s);
}

Task<> LockDialog::submit()
{
    const QString password = m_password->text();
    if (password.isEmpty())
        throw AppError(loc("EnterPassword.Message"));
    m_password->clear();
    m_password->setFocus();
    const Json account = co_await check(password);
    const QString name = str(account, "name");
    if (!sameText(name, m_signIn.session->accountName()))
        throw AppError(loc.f("CannotUnlockConnectionSignedAs.Message", name, m_signIn.session->accountName()));
    m_signIn.session->setAccount(account);
}
