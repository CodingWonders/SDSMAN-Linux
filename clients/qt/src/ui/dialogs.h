// Common dialogs, and the bases of the program's own dialogs and wizards.
#pragma once

#include "core/localizer.h"
#include "core/task.h"
#include "messagebar.h"
#include "net/api.h"

#include <QDialog>
#include <QDialogButtonBox>

class QLabel;
class QProgressBar;
class QStackedWidget;
class QVBoxLayout;

namespace Dialogs
{
bool confirm(QWidget *parent, const QString &title, const QString &question);
void error(QWidget *parent, const QString &title, const QString &message);
void information(QWidget *parent, const QString &title, const QString &message);
void showText(QWidget *parent, const QString &title, const QString &text);

/// Follows a job until it ends. Gives an empty object when the user lets it run in the background.
Task<Json> trackJob(QWidget *parent, Api &api, Json job, QString title);

using TransferWork = std::function<Task<Json>(std::function<void(int)> progress, CancelToken token)>;
/// Shows a dialog with progress and Cancel while a transfer runs.
Task<Json> transfer(QWidget *parent, QString title, QString message, TransferWork work);

/// Turns a filter of the language files, "Images (*.wim)|*.wim|All files|*.*", into one of Qt.
QString fileFilter(const QString &filter);
/// A text of the language files without the mark of the access key.
QString plain(QString text);
}

/// Dialog with a message bar, whose work runs without blocking it.
class AsyncDialog : public QDialog
{
    Q_OBJECT
public:
    AsyncDialog(const QString &title, QWidget *parent);

protected:
    QVBoxLayout *body() const { return m_body; }
    MessageBar *messages() const { return m_messages; }
    QDialogButtonBox *buttons() const { return m_buttons; }
    /// The usual pair of buttons; OK runs submit().
    void setSubmitButton(const QString &text, const QString &icon = {});
    /// What OK does. The dialog closes when it ends without an error.
    virtual Task<> submit();

    /// Runs work of this dialog; errors go to the message bar.
    void runAction(std::function<Task<>()> action);
    Task<bool> attempt(std::function<Task<>()> action);
    bool isBusy() const { return m_busy > 0; }
    /// Enables or disables what must not be used while something runs.
    virtual void setBusy(bool busy);
    /// Ignored while the server saves: the result would be lost.
    void reject() override;
    /// Runs work that must end before the dialog can be closed.
    Task<> locked(std::function<Task<>()> action);

private:
    QVBoxLayout *m_body;
    MessageBar *m_messages;
    QDialogButtonBox *m_buttons;
    QProgressBar *m_progress;
    int m_busy = 0;
    int m_locked = 0;
};

/// Wizard whose steps can wait for the server.
class WizardDialog : public AsyncDialog
{
    Q_OBJECT
public:
    WizardDialog(const QString &title, const QString &icon, QWidget *parent);

protected:
    /// Adds a page and gives its layout.
    QVBoxLayout *addPage(const QString &title, const QString &subtitle);
    int currentPage() const;
    void showPage(int index);
    /// Called when Next is pressed on a page; gives the page to go to. Errors keep the page.
    virtual Task<int> leave(int page) = 0;
    /// Page that Back leads to, or -1.
    virtual int previousPage(int page) const { return page - 1; }
    /// Whether Next does the work of the wizard, so it is called "Finish" and so on.
    virtual QString nextText(int page) const = 0;
    virtual void entered(int page) { Q_UNUSED(page) }
    void updateButtons();
    void setNextEnabled(bool enabled);
    void setBusy(bool busy) override;
    /// Nothing can be undone any more: only Close is left.
    void setFinished();
    bool isFinished() const { return m_finished; }
    /// Until endWork(), the only button is one that stops the work of the page; the wizard stays open.
    void beginWork(const QString &stopText, std::function<void()> stop);
    void endWork();
    /// The work has been told to stop.
    void setStopping();
    void reject() override;

private:
    struct Header {
        QString title;
        QString subtitle;
    };
    QStackedWidget *m_pages;
    QLabel *m_title;
    QLabel *m_subtitle;
    QPushButton *m_back;
    QPushButton *m_next;
    QPushButton *m_cancel;
    QString m_stopText;
    std::function<void()> m_stop;
    bool m_stopping = false;
    QList<Header> m_headers;
    bool m_nextEnabled = true;
    bool m_finished = false;
};

/// A label that wraps and can be copied.
QLabel *makeLabel(const QString &text = {}, bool muted = false);
