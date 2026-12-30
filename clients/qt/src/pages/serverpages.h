#pragma once

#include "page.h"

class QComboBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QTabWidget;

class OverviewPage : public Page
{
    Q_OBJECT
public:
    explicit OverviewPage(PageContext &context);
    QStringList topics() const override;
    int pollSeconds() const override { return 5; }

protected:
    Task<> load() override;

private:
    struct Tile {
        const char *field;
        QLabel *count;
    };
    QWidget *makeTile(const char *field, const QString &caption, const QString &icon, const QString &key);
    void showAttention(const Json &counts, const JsonList &jobs);
    void openShare(const QString &path);
    Task<> reconcile();

    QList<Tile> m_tiles;
    QLabel *m_lead;
    QLabel *m_attention;
    FieldsForm *m_server;
    ItemTable *m_jobs;
    QString m_imagesShare;
    QString m_driversShare;
    QAction *m_openImages;
    QAction *m_openDrivers;
};

class MulticastPage : public Page
{
    Q_OBJECT
public:
    explicit MulticastPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("multicast")}; }
    int pollSeconds() const override { return 5; }
    bool alwaysPoll() const override { return true; }

protected:
    Task<> load() override;
    void selectionChanged() override;

private:
    JsonList startable() const;
    JsonList stoppable() const;
    JsonList connectedClients() const;
    void updateClientActions();
    Task<> start();
    Task<> stop();
    Task<> removeSelected();
    Task<> disconnectClients();

    ItemTable *m_transmissions;
    ItemTable *m_clients;
    QLabel *m_clientsTitle;
    QLabel *m_session;
    QAction *m_start = nullptr;
    QAction *m_stop = nullptr;
    QAction *m_disconnect = nullptr;
};

class JobsPage : public Page
{
    Q_OBJECT
public:
    explicit JobsPage(PageContext &context);
    QStringList topics() const override;
    int pollSeconds() const override { return 2; }

protected:
    Task<> load() override;
    void selectionChanged() override;

private:
    ItemTable *m_jobs;
    QAction *m_download = nullptr;
    QAction *m_automatic;
};

class SettingsPage : public Page
{
    Q_OBJECT
public:
    explicit SettingsPage(PageContext &context);
    bool hasEdits() const override;
    Task<bool> saveEdits() override;

protected:
    Task<> load() override;

private:
    void showSettings();
    Task<> save();
    Task<> showUnattendState();
    Task<> setUnattend(QString architecture, QString file);
    Task<> showConsoleState(bool starting);
    Task<bool> consoleAnswers(int tries);

    /// What the forms say. Throws AppError when a number is not one.
    Json formValues() const;

    Json m_settings;
    Json m_shownValues;
    QTabWidget *m_tabs;
    FieldsForm *m_response;
    FieldsForm *m_naming;
    FieldsForm *m_logging;
    FieldsForm *m_multicast;
    FieldsForm *m_console;
    QWidget *m_consolePage;
    QLabel *m_consoleState;
    QLabel *m_consoleLink;
    QComboBox *m_architecture;
    QLabel *m_unattendState;
    QPushButton *m_removeUnattend = nullptr;
};
