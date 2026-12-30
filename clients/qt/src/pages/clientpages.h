#pragma once

#include "page.h"

class QComboBox;

class ComputersPage : public Page
{
    Q_OBJECT
public:
    explicit ComputersPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("computers")}; }

protected:
    Task<> load() override;
    Task<> loadLive() override;

private:
    Task<> showProperties(bool unattend);
    Task<> synchronize();
    Task<> removeSelected();

    ItemTable *m_computers;
    QLineEdit *m_search;
    QString m_query;
};

class PendingDevicesPage : public Page
{
    Q_OBJECT
public:
    explicit PendingDevicesPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("pendingDevices")}; }
    int pollSeconds() const override { return 5; }
    bool canRefresh() const override;

protected:
    Task<> load() override;
    void selectionChanged() override;

private:
    JsonList selectedPending() const;
    Task<> approve(JsonList devices, bool all);
    Task<> rejectSelected();
    Task<> removeSelected();
    Task<> removeRecords();

    ItemTable *m_devices;
    QComboBox *m_status;
    QAction *m_approve = nullptr;
    QAction *m_reject = nullptr;
};

class ClientLogsPage : public Page
{
    Q_OBJECT
public:
    explicit ClientLogsPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("clientLogs")}; }

protected:
    Task<> load() override;
    Task<> loadLive() override;

private:
    void showDetails();

    FieldsForm *m_times;
    FieldsForm *m_filters;
    ItemTable *m_logs;
    QString m_query;
};
