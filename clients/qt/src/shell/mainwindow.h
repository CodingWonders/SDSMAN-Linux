#pragma once

#include "core/preferences.h"
#include "net/watcher.h"
#include "pages/page.h"
#include "signindialog.h"

#include <QElapsedTimer>
#include <QMainWindow>

class LockDialog;
class NavigationTree;
class QLabel;
class QPushButton;
class QSplitter;
class QToolBar;
class QToolButton;

/// The window of a session. It also leads through signing in, locking and signing out.
class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(Preferences &preferences);
    ~MainWindow() override;

    void showSignIn(const QString &message = {});

protected:
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class Link { Fine, Lost, Restored, Ended };

    // The window
    void buildWindow();
    void buildMenus();
    QAction *addPageLink(QMenu *menu, const char *text, const QString &key, const QString &icon);
    /// Makes the window again, after another language or other colors.
    void rebuild();
    void showAccount();
    void showActions();
    void showPath();
    void changePicture();

    // The session
    void signedIn(const SignInResult &result, const QString &warning);
    Task<> signOut(bool showDialog);
    Task<> quit();
    void lock();
    void unlocked();
    void startWatching();
    Task<> checkWds();
    void migrate();

    // The page
    void navigate(const QString &key);
    void showPage(const QString &key);
    void closePage();
    /// Runs `then` unless the user wants to stay because of changes that are not saved.
    void leave(std::function<void()> then);
    Task<> saveAndLeave(std::function<void()> then);

    // Live updates
    void setLink(Link link);
    void tick();
    Task<> refresh();
    Task<> readGroups();
    void setGroups(bool images, const JsonList &groups);
    static bool isModal();

    Preferences &m_preferences;
    SignInResult m_signIn;
    PageContext m_context;
    std::unique_ptr<ServerWatcher> m_watcher;
    QPointer<SignInDialog> m_signInDialog;
    QPointer<LockDialog> m_lockDialog;
    QPointer<Page> m_page;
    QString m_key;
    JsonList m_imageGroups;
    JsonList m_driverGroups;
    bool m_hasWds = false;
    bool m_isClosing = false;

    QMenu *m_pageMenu = nullptr;
    QAction *m_wdsAction = nullptr;
    QAction *m_refreshAction = nullptr;
    QToolBar *m_toolBar = nullptr;
    QSplitter *m_splitter = nullptr;
    NavigationTree *m_tree = nullptr;
    QLabel *m_path = nullptr;
    QToolButton *m_account = nullptr;
    QFrame *m_linkBar = nullptr;
    QLabel *m_linkText = nullptr;
    QPushButton *m_linkButton = nullptr;
    QVBoxLayout *m_pageArea = nullptr;

    Link m_link = Link::Fine;
    QString m_lostAt;
    QTimer m_tick;
    QElapsedTimer m_sinceRefresh;
    QElapsedTimer m_sinceActivity;
    qint64 m_pause = 1000;
    bool m_isRefreshing = false;
    bool m_isPageStale = false;
    bool m_isTreeStale = false;
    bool m_isLookStale = false;
};
