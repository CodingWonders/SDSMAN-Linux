#pragma once

#include "page.h"

class QComboBox;
class QLabel;
class QLineEdit;

class DriversPage : public Page
{
    Q_OBJECT
public:
    explicit DriversPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("drivers"), QStringLiteral("driverGroups")}; }
    bool canRefresh() const override;

protected:
    Task<> load() override;
    Task<> loadLive() override;
    void selectionChanged() override;

private:
    void showGroupFilter();
    Task<> loadPackages();
    Task<> showProperties();
    Task<> toggle();
    Task<> addToGroup();
    Task<> removeSelected();

    ItemTable *m_drivers;
    QComboBox *m_architecture;
    QComboBox *m_groupFilter;
    QComboBox *m_enabled;
    QLineEdit *m_class;
    QLineEdit *m_search;
    QAction *m_toggle = nullptr;
    JsonList m_groups;
    QString m_query; ///< the filters in use, which the user may be changing
};

class DriverGroupsPage : public Page
{
    Q_OBJECT
public:
    explicit DriverGroupsPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("driverGroups")}; }

protected:
    Task<> load() override;

private:
    ItemTable *m_groups;
};

class DriverGroupPage : public Page
{
    Q_OBJECT
public:
    DriverGroupPage(PageContext &context, const QString &group);
    QStringList topics() const override { return {QStringLiteral("driverGroups"), QStringLiteral("drivers")}; }

protected:
    Task<> load() override;

private:
    QString path(const QString &rest) const;
    static Json find(const JsonList &groups, const QString &name);
    Task<> showGroup();
    Task<> addPackages();
    Task<> showPackage();
    Task<> removeSelected();

    QString m_group;
    QLabel *m_lead;
    ItemTable *m_packages;
    QAction *m_properties;
};
