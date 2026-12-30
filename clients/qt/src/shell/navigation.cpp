#include "navigation.h"

#include <QDragEnterEvent>
#include <QHeaderView>
#include <QStyle>
#include <QTreeWidgetItemIterator>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("MainForm");
constexpr int KeyRole = Qt::UserRole;
}

NavigationTree::NavigationTree(PageContext &context, QWidget *parent)
    : QTreeWidget(parent)
    , m_context(context)
{
    setHeaderHidden(true);
    setUniformRowHeights(true);
    setAcceptDrops(true);
    setDragDropMode(QAbstractItemView::DropOnly);
    setExpandsOnDoubleClick(false);
    setMinimumWidth(140);
    setAccessibleName(loc("bcPath.RootText"));

    QTreeWidgetItem *server = add(nullptr, {}, loc("ServerNode.Text"), u"network-server"_s);
    add(server, u"Overview"_s, loc("OverviewToolStripMenuItem.Text"), u"go-home user-home"_s);
    add(server, u"Settings"_s, loc("Settings.Label"), u"configure settings-configure"_s);
    add(server, u"Jobs"_s, loc("JobsToolStripMenuItem.Text"), u"view-list-details view-task"_s);
    add(server, u"Multicast"_s, loc("Multicast.Label"), u"network-wireless-hotspot network-transmit network-wired"_s);
    add(nullptr, u"ImageGroups"_s, loc("InstallImages.Label"), u"media-optical"_s);
    QTreeWidgetItem *drivers = add(nullptr, {}, loc("Drivers.Label"), u"preferences-devices-tree cpu preferences-system"_s);
    add(drivers, u"DriverPackages"_s, loc("DriverPackagesToolStripMenuItem.Text"), u"package-x-generic"_s);
    add(drivers, u"DriverGroups"_s, loc("DriverGroupsToolStripMenuItem.Text"), u"folder"_s);
    QTreeWidgetItem *clients = add(nullptr, {}, loc("Clients.Label"), u"network-workgroup"_s);
    add(clients, u"Computers"_s, loc("KnownComputersToolStripMenuItem.Text"), u"computer"_s);
    add(clients, u"Pending"_s, loc("PendingDevicesToolStripMenuItem.Text"), u"view-history chronometer"_s);
    add(clients, u"ClientLogs"_s, loc("ClientLogsToolStripMenuItem.Text"), u"text-x-log text-x-generic"_s);
    expandAll();
    // Wide enough for the names of all pages in every language. Those of groups can be any length, and have a tip.
    int width = 0;
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        int depth = 1;
        for (const QTreeWidgetItem *parent = (*it)->parent(); parent; parent = parent->parent())
            ++depth;
        width = std::max(width, depth * indentation() + style()->pixelMetric(QStyle::PM_SmallIconSize) + fontMetrics().horizontalAdvance((*it)->text(0)));
    }
    setMinimumWidth(width + 24 + 2 * frameWidth() + style()->pixelMetric(QStyle::PM_ScrollBarExtent));
    connect(this, &QTreeWidget::currentItemChanged, this, [this](const QTreeWidgetItem *item) {
        if (const QString key = item ? item->data(0, KeyRole).toString() : QString(); !key.isEmpty())
            Q_EMIT chosen(key);
    });
}

QTreeWidgetItem *NavigationTree::add(QTreeWidgetItem *parent, const QString &key, const QString &text, const QString &icon)
{
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(this);
    item->setText(0, text);
    item->setIcon(0, Theme::icon(icon));
    item->setData(0, KeyRole, key);
    if (key.isEmpty())
        item->setFlags(Qt::ItemIsEnabled);
    else
        m_nodes.insert(key, item);
    return item;
}

void NavigationTree::setGroups(const QString &parentKey, const JsonList &groups)
{
    const bool isImages = parentKey == "ImageGroups"_L1;
    QTreeWidgetItem *parent = m_nodes.value(parentKey);
    const QSignalBlocker blocker(this);
    const QString current = currentItem() ? currentItem()->data(0, KeyRole).toString() : QString();
    QStringList wanted;
    for (const Json &group : groups)
        wanted << (isImages ? PageContext::imageGroupKey(str(group, "name")) : PageContext::driverGroupKey(str(group, "name")));
    // A group that is still there keeps its node, so that the tree does not jump.
    for (int i = parent->childCount() - 1; i >= 0; --i) {
        const QString key = parent->child(i)->data(0, KeyRole).toString();
        if (!wanted.contains(key)) {
            m_nodes.remove(key);
            if (m_target == parent->child(i))
                m_target = nullptr;
            delete parent->child(i);
        }
    }
    const bool wasEmpty = parent->childCount() == 0;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        const Json &group = groups.at(i);
        const QString name = str(group, "name");
        const QString details = str(group, "description").isEmpty() ? QString() : u'\n' + str(group, "description");
        QTreeWidgetItem *item = m_nodes.value(wanted.at(i));
        if (!item)
            item = add(parent, wanted.at(i), name, u"folder"_s);
        if (parent->indexOfChild(item) != i) {
            parent->takeChild(parent->indexOfChild(item));
            parent->insertChild(int(i), item);
        }
        item->setText(0, name);
        item->setToolTip(0, isImages ? loc.f("ImageS.Label", str(group, "imageCount"), details)
                                     : loc.f("PackageS.Label", str(group, "packageCount"), loc(flag(group, "enabled") ? "Enabled.Label" : "Disabled.Label"), details));
    }
    if (wasEmpty)
        parent->setExpanded(true);
    setCurrentKey(m_nodes.contains(current) ? current : parentKey);
}

void NavigationTree::setCurrentKey(const QString &key)
{
    const QSignalBlocker blocker(this);
    if (QTreeWidgetItem *item = m_nodes.value(key)) {
        setCurrentItem(item);
        viewport()->update();
    }
}

QList<QPair<QString, QString>> NavigationTree::path(const QString &key) const
{
    QList<QPair<QString, QString>> nodes;
    for (const QTreeWidgetItem *item = m_nodes.value(key); item; item = item->parent())
        nodes.prepend({item->data(0, KeyRole).toString(), item->text(0)});
    return nodes;
}

QString NavigationTree::keyAt(const QPoint &position) const
{
    const QTreeWidgetItem *item = itemAt(position);
    return item ? item->data(0, KeyRole).toString() : QString();
}

void NavigationTree::dragEnterEvent(QDragEnterEvent *event)
{
    if (m_context.dragged)
        event->acceptProposedAction();
    else
        event->ignore();
}

void NavigationTree::dragMoveEvent(QDragMoveEvent *event)
{
    QTreeWidget::dragMoveEvent(event); // scrolls near the borders
    if (!m_context.dragged)
        return;
    const QString key = keyAt(event->position().toPoint());
    const Qt::DropAction action = key.isEmpty() ? Qt::IgnoreAction : m_context.dragged->effect(key, event->modifiers() & Qt::ControlModifier);
    QTreeWidgetItem *target = action == Qt::IgnoreAction ? nullptr : m_nodes.value(key);
    if (target != m_target) {
        if (m_target)
            m_target->setBackground(0, {});
        if (target)
            target->setBackground(0, Theme::tint(palette().color(QPalette::Highlight), 0.35));
        m_target = target;
    }
    event->setDropAction(action);
    event->setAccepted(target != nullptr);
}

void NavigationTree::dragLeaveEvent(QDragLeaveEvent *)
{
    if (m_target)
        m_target->setBackground(0, {});
    m_target = nullptr;
}

void NavigationTree::dropEvent(QDropEvent *event)
{
    const QString key = keyAt(event->position().toPoint());
    if (m_target)
        m_target->setBackground(0, {});
    m_target = nullptr;
    if (!m_context.dragged || key.isEmpty())
        return;
    const Qt::DropAction action = m_context.dragged->effect(key, event->modifiers() & Qt::ControlModifier);
    if (action == Qt::IgnoreAction)
        return;
    event->setDropAction(action);
    event->accept();
    // The work may open dialogs, which must wait until the drag is over.
    QTimer::singleShot(0, this, [drop = m_context.dragged->drop, key, action] { drop(key, action); });
}
