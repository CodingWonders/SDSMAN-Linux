// List of the JSON rows of the server, with sorting, multiple selection and colors.
#pragma once

#include "core/json.h"

#include <QCollator>
#include <QSet>
#include <QTreeView>

#include <functional>

struct Column {
    QString title;
    std::function<QString(const Json &)> text;
    std::function<QVariant(const Json &)> sortKey = {}; ///< the text when empty
    std::function<QColor(const Json &)> color = {}; ///< an invalid color for the usual one
    bool mono = false;
};

class ItemModel;

class ItemTable : public QTreeView
{
    Q_OBJECT
public:
    explicit ItemTable(QWidget *parent = nullptr);

    void setColumns(const QList<Column> &columns);
    /// Field that stays the same when the row is loaded again; keeps the selection.
    void setKey(const char *field);
    void setItems(const JsonList &items);
    JsonList items() const;
    JsonList selectedItems() const;
    int selectionCount() const;
    /// The selected row when there is exactly one, else an empty object.
    Json selectedItem() const;
    void setEmptyText(const QString &text);
    void setSingleSelection();

Q_SIGNALS:
    void selectionChangedByAny();
    void itemActivated(const Json &item);
    void itemsDragged();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void startDrag(Qt::DropActions actions) override;
    void selectionChanged(const QItemSelection &selected, const QItemSelection &deselected) override;

private:
    void copySelection() const;

    ItemModel *m_model;
    QString m_emptyText;
    bool m_sized = false;
    QSet<int> m_userSized; ///< columns whose width the user chose
    bool m_loading = false;
};
