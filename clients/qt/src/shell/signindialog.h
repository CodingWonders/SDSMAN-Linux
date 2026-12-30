#pragma once

#include "core/preferences.h"
#include "net/session.h"
#include "ui/dialogs.h"

class QCheckBox;
class QLineEdit;
class QRadioButton;

/// What the user signed in with; the lock needs it again. Never the password.
struct SignInResult {
    std::shared_ptr<Session> session;
    QString userName;
};

/// Asks whether to trust exactly this certificate, and remembers it.
bool askToTrust(QWidget *parent, Preferences &preferences, CertificateTrust &trust, const QString &host, const UntrustedCertificateError &error);

class SignInDialog : public AsyncDialog
{
    Q_OBJECT
public:
    SignInDialog(Preferences &preferences, const QString &message, QWidget *parent = nullptr);

    SignInResult result;
    /// Something to say when the session is open, such as that the password was not saved.
    QString warning;

Q_SIGNALS:
    void languageChanged();

private:
    AuthMode mode() const;
    void updateFields();
    void remember();
    Task<> signIn();
    Task<std::shared_ptr<Session>> connectTo(Endpoint endpoint, AuthMode mode, QString userName, QString password);
    /// Password to sign in with; asks the wallet when the field is empty.
    Task<QString> password(QString server, QString userName, bool *wasSaved);

    Preferences &m_preferences;
    bool m_hasWallet;
    QLineEdit *m_server;
    QCheckBox *m_https;
    QRadioButton *m_ticket;
    QRadioButton *m_account;
    QRadioButton *m_password;
    QLineEdit *m_userName;
    QLineEdit *m_secret;
    QCheckBox *m_remember;
    QPushButton *m_signIn;
};
