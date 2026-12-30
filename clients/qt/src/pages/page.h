// Base of the pages of the main window.
#pragma once

#include "core/format.h"
#include "core/localizer.h"
#include "net/api.h"
#include "ui/dialogs.h"
#include "ui/fieldsform.h"
#include "ui/filedrop.h"
#include "ui/itemtable.h"
#include "ui/messagebar.h"
#include "ui/theme.h"

#include <QAction>
#include <QHBoxLayout>
#include <QVBoxLayout>

class QLineEdit;
class QProgressBar;

/// Rows on their way to a page of the navigation tree.
struct ItemDrag {
    std::function<Qt::DropAction(const QString &key, bool copy)> effect;
    std::function<void(const QString &key, Qt::DropAction action)> drop;
};

/// What the pages share with the main window.
struct PageContext {
    Api *api = nullptr;
    bool isAdmin = false;
    QString serverHost;
    std::function<void(const QString &key)> navigate;
    std::function<void(const JsonList &groups)> imageGroupsChanged;
    std::function<void(const JsonList &groups)> driverGroupsChanged;
    std::function<void()> connectionFailed;
    std::optional<ItemDrag> dragged;

    static QString imageGroupKey(const QString &name) { return QStringLiteral("ImageGroup:") + name; }
    static QString driverGroupKey(const QString &name) { return QStringLiteral("DriverGroup:") + name; }
};

class Page : public QWidget
{
    Q_OBJECT
public:
    explicit Page(PageContext &context);

    /// What the page adds to the toolbar, the Actions menu and the context menu of its list.
    const QList<QAction *> &pageActions() const { return m_actions; }
    /// Changes of the server that the page shows.
    virtual QStringList topics() const { return {}; }
    virtual int pollSeconds() const { return 15; }
    virtual bool alwaysPoll() const { return false; }
    virtual bool canRefresh() const { return m_waiting == 0; }
    /// The user has typed something that is not saved.
    virtual bool hasEdits() const { return false; }
    /// Saves it; false, with a message on the page, when that failed.
    virtual Task<bool> saveEdits() { co_return true; }
    virtual void activated() { }
    virtual void deactivated() { }

    /// Loads everything, showing that it takes time.
    void reload();
    /// Loads again after a change on the server, without disturbing the user.
    Task<> refresh();
    /// Deletes the page as soon as nothing of it is running any more.
    void retire();
    void focusSearch();
    void focusList();

protected:
    enum Need { Always, Selection, Single };

    Api &api() const { return *m_context.api; }
    bool isAdmin() const { return m_context.isAdmin; }
    PageContext &context() const { return m_context; }

    QVBoxLayout *body() const { return m_body; }
    /// Row above the list for the search and the filters.
    QHBoxLayout *filterRow();
    QLineEdit *addSearch(const QString &placeholder);
    void setTable(ItemTable *table);

    QAction *addPageAction(const QString &text, const QString &icon, Need need, std::function<Task<>()> work, const QKeySequence &shortcut = {});
    /// Like addPageAction(), only for administrators; null for the others.
    QAction *addAdminAction(const QString &text, const QString &icon, Need need, std::function<Task<>()> work, const QKeySequence &shortcut = {});
    void addPageSeparator();
    void updateActions();
    virtual void selectionChanged() { }

    virtual Task<> load();
    virtual Task<> loadLive() { return load(); }

    /// Loads the rows of a list. An answer that arrives after a newer one is not shown.
    Task<> loadRows(ItemTable *table, QString path);
    void runAction(std::function<Task<>()> action);
    Task<bool> attempt(std::function<Task<>()> action);
    void notify(const QString &message) { showMessage(message, MessageBar::Good); }
    void showMessage(const QString &message, MessageBar::Kind kind);

    /// Does the same with several items; the list is loaded again before the failures are thrown.
    Task<> runBatch(JsonList items, std::function<QString(const Json &)> describe, std::function<Task<>(Json)> work, QString done);
    Task<Json> trackJob(Json job, QString title);
    /// Follows jobs one after the other; ends when the user sends one to the background.
    Task<JsonList> trackJobs(JsonList jobs, QString title);
    Task<> downloadJobFile(Json job, QString suggestedName);
    Task<> editAcl(QString title, QString path);

    bool confirm(const QString &title, const QString &question) { return Dialogs::confirm(window(), title, question); }
    static QString askAbout(const QString &question, const QStringList &names, const QString &note = {});
    static QString countText(qsizetype count, const QString &what, const QString &detail = {});
    static QStringList namesOf(const JsonList &items, const char *key = "name");

    Task<> addImages(QString group, QString localFile = {});
    Task<> addDrivers(QString localFile = {});
    Task<> addDriverPack(QString localFile = {});
    Task<> addComputer();
    Task<> newTransmission();

    /// Starts to drag the selected rows to the navigation tree.
    void dragItems(ItemDrag drag);
    void dragPackages(const QString &exceptGroup);

private:
    struct Requirement {
        QAction *action;
        Need need;
    };
    void beginWait();
    void endWait();

    PageContext &m_context;
    QVBoxLayout *m_body;
    QHBoxLayout *m_filters = nullptr;
    MessageBar *m_messages;
    QProgressBar *m_progress;
    QTimer m_waitDelay;
    ItemTable *m_table = nullptr;
    QLineEdit *m_search = nullptr;
    QList<QAction *> m_actions;
    QList<Requirement> m_requirements;
    QHash<ItemTable *, int> m_loads;
    int m_waiting = 0;
    bool m_passingError = false;
    bool m_retired = false;
};
