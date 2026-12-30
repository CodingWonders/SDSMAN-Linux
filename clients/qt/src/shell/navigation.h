// The tree of the pages, which also takes rows that are dragged from a list.
#pragma once

#include "pages/page.h"

#include <QTreeWidget>

class NavigationTree : public QTreeWidget
{
    Q_OBJECT
public:
    explicit NavigationTree(PageContext &context, QWidget *parent = nullptr);

    void setImageGroups(const JsonList &groups) { setGroups(QStringLiteral("ImageGroups"), groups); }
    void setDriverGroups(const JsonList &groups) { setGroups(QStringLiteral("DriverGroups"), groups); }
    bool contains(const QString &key) const { return m_nodes.contains(key); }
    /// Marks the node of a page without going there.
    void setCurrentKey(const QString &key);
    /// The nodes from the top to one of them; those without a page have an empty key.
    QList<QPair<QString, QString>> path(const QString &key) const;

Q_SIGNALS:
    void chosen(const QString &key);

protected:
    void startDrag(Qt::DropActions) override { }
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    QTreeWidgetItem *add(QTreeWidgetItem *parent, const QString &key, const QString &text, const QString &icon);
    void setGroups(const QString &parentKey, const JsonList &groups);
    QString keyAt(const QPoint &position) const;

    PageContext &m_context;
    QHash<QString, QTreeWidgetItem *> m_nodes;
    QTreeWidgetItem *m_target = nullptr;
};
