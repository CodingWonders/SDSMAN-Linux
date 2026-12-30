#pragma once

#include "page.h"

class ImageGroupsPage : public Page
{
    Q_OBJECT
public:
    explicit ImageGroupsPage(PageContext &context);
    QStringList topics() const override { return {QStringLiteral("imageGroups")}; }

protected:
    Task<> load() override;

private:
    Task<> edit(Json group);
    Task<> compact();
    Task<> removeSelected();

    ItemTable *m_groups;
};

class ImagesPage : public Page
{
    Q_OBJECT
public:
    ImagesPage(PageContext &context, const QString &group);
    QStringList topics() const override { return {QStringLiteral("images"), QStringLiteral("imageGroups")}; }

protected:
    Task<> load() override;
    Task<> loadLive() override;
    void selectionChanged() override;

private:
    bool groupExists() const;
    Task<> loadImages();
    Task<> showProperties();
    Task<> toggle();
    Task<> exportSelected();
    Task<> copy(bool move, QString target = {});
    Task<> replace();
    Task<> removeSelected();

    QString m_group;
    JsonList m_groups;
    ItemTable *m_images;
    QAction *m_toggle = nullptr;
};
