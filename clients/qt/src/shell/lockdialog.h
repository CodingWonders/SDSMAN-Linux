#pragma once

#include "net/session.h"
#include "signindialog.h"
#include "ui/dialogs.h"

class QLineEdit;

/// Covers a session until the same account signs in again. Rejected: the user wants to sign out.
class LockDialog : public AsyncDialog
{
    Q_OBJECT
public:
    LockDialog(const SignInResult &signIn, Preferences &preferences, QWidget *parent = nullptr);

protected:
    Task<> submit() override;

private:
    Task<Json> check(QString password);

    SignInResult m_signIn;
    Preferences &m_preferences;
    QLineEdit *m_password;
};
