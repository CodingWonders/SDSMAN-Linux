#include "itemtable.h"

#include "theme.h"

#include <QAbstractTableModel>
#include <QClipboard>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSet>

#include <algorithm>

class ItemModel : public QAbstractTableModel
{
public:
    using QAbstractTableModel::QAbstractTableModel;

    QList<Column> columns;
    JsonList source; ///< in the order of the server
    JsonList rows; ///< in the order shown
    QByteArray key;
    int sortColumn = -1;
    Qt::SortOrder sortOrder = Qt::AscendingOrder;

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(columns.size()); }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        return orientation == Qt::Horizontal && role == Qt::DisplayRole ? QVariant(columns.value(section).title) : QVariant();
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        const Column &column = columns.at(index.column());
        const Json &row = rows.at(index.row());
        switch (role) {
        case Qt::DisplayRole: {
            // One line per row, whatever the server sends.
            QString text = column.text(row);
            return text.replace(u'\n', u' ');
        }
        case Qt::ToolTipRole:
            return column.text(row).size() > 40 ? QVariant(column.text(row)) : QVariant();
        case Qt::ForegroundRole:
            if (column.color) {
                const QColor color = column.color(row);
                return color.isValid() ? QVariant(color) : QVariant();
            }
            return {};
        case Qt::FontRole:
            return column.mono ? QVariant(Theme::mono()) : QVariant();
        default:
            return {};
        }
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        return QAbstractTableModel::flags(index) | Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren;
    }

    void sort(int column, Qt::SortOrder order) override
    {
        sortColumn = column;
        sortOrder = order;
        replace(inOrder());
    }

    void setColumns(const QList<Column> &value)
    {
        beginResetModel();
        columns = value;
        endResetModel();
    }

    QJsonValue keyOf(const Json &row) const { return row.value(QLatin1String(key)); }

    JsonList inOrder() const
    {
        if (sortColumn < 0 || sortColumn >= columns.size())
            return source;
        const Column &column = columns.at(sortColumn);
        QCollator collator;
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        struct Entry {
            QVariant key;
            qsizetype index;
        };
        QList<Entry> entries;
        for (qsizetype i = 0; i < source.size(); ++i)
            entries.append({column.sortKey ? column.sortKey(source.at(i)) : QVariant(column.text(source.at(i))), i});
        const auto less = [&collator](const Entry &a, const Entry &b) {
            if (a.key.metaType() == b.key.metaType() && a.key.metaType().id() != QMetaType::QString) {
                const QPartialOrdering order = QVariant::compare(a.key, b.key);
                if (order != QPartialOrdering::Unordered)
                    return order == QPartialOrdering::Less;
            }
            return collator.compare(a.key.toString(), b.key.toString()) < 0;
        };
        std::stable_sort(entries.begin(), entries.end(), [&](const Entry &a, const Entry &b) {
            return sortOrder == Qt::AscendingOrder ? less(a, b) : less(b, a);
        });
        JsonList ordered;
        for (const Entry &entry : std::as_const(entries))
            ordered << source.at(entry.index);
        return ordered;
    }

    /// Shows other rows. Rows with the same keys in the same order are only repainted.
    void replace(const JsonList &ordered)
    {
        const bool same = !key.isEmpty() && !rows.isEmpty() && std::equal(rows.begin(), rows.end(), ordered.begin(), ordered.end(), [this](const Json &a, const Json &b) {
            return keyOf(a) == keyOf(b);
        });
        if (same) {
            rows = ordered;
            Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
            return;
        }
        beginResetModel();
        rows = ordered;
        endResetModel();
    }
};

ItemTable::ItemTable(QWidget *parent)
    : QTreeView(parent)
    , m_model(new ItemModel(this))
{
    setModel(m_model);
    setRootIsDecorated(false);
    setUniformRowHeights(true);
    setAlternatingRowColors(true);
    setAllColumnsShowFocus(true);
    setSelectionMode(ExtendedSelection);
    setSortingEnabled(true);
    header()->setSortIndicator(-1, Qt::AscendingOrder);
    header()->setSortIndicatorClearable(true);
    header()->setStretchLastSection(true);
    setContextMenuPolicy(Qt::ActionsContextMenu);
    connect(header(), &QHeaderView::sectionResized, this, [this](int column) {
        if (!m_loading && QGuiApplication::mouseButtons() != Qt::NoButton)
            m_userSized.insert(column);
    });
    connect(this, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) { Q_EMIT itemActivated(m_model->rows.at(index.row())); });
}

void ItemTable::setColumns(const QList<Column> &columns)
{
    m_model->setColumns(columns);
    m_sized = false;
    m_userSized.clear();
}

void ItemTable::setKey(const char *field)
{
    m_model->key = field;
}

void ItemTable::setSingleSelection()
{
    setSelectionMode(SingleSelection);
}

void ItemTable::setEmptyText(const QString &text)
{
    m_emptyText = text;
    viewport()->update();
}

void ItemTable::setItems(const JsonList &items)
{
    const JsonList selected = selectedItems();
    const Json current = m_model->rows.value(currentIndex().row());
    const int vertical = verticalScrollBar()->value();
    const int horizontal = horizontalScrollBar()->value();

    m_loading = true;
    m_model->source = items;
    m_model->replace(m_model->inOrder());

    if (!m_model->key.isEmpty() && !selectionModel()->hasSelection() && !selected.isEmpty()) {
        QList<QJsonValue> keys;
        for (const Json &item : selected)
            keys << m_model->keyOf(item);
        QItemSelection selection;
        int currentRow = -1;
        for (int row = 0; row < m_model->rowCount(); ++row) {
            const QJsonValue key = m_model->keyOf(m_model->rows.at(row));
            if (!keys.contains(key))
                continue;
            selection.select(m_model->index(row, 0), m_model->index(row, m_model->columnCount() - 1));
            if (currentRow < 0 || key == m_model->keyOf(current))
                currentRow = row;
        }
        if (currentRow >= 0) {
            selectionModel()->setCurrentIndex(m_model->index(currentRow, 0), QItemSelectionModel::NoUpdate);
            selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
        }
    }
    if (!items.isEmpty()) {
        // Columns grow with their contents, but do not jump around while the page follows the server.
        const int widest = fontMetrics().averageCharWidth() * 45;
        for (int column = 0; column + 1 < m_model->columnCount(); ++column) {
            const int wanted = std::min(std::max(sizeHintForColumn(column), header()->sectionSizeHint(column)) + 12, widest);
            if (!m_userSized.contains(column) && (!m_sized || wanted > columnWidth(column)))
                setColumnWidth(column, wanted);
        }
        m_sized = true;
    }
    verticalScrollBar()->setValue(vertical);
    horizontalScrollBar()->setValue(horizontal);
    m_loading = false;
    Q_EMIT selectionChangedByAny();
}

JsonList ItemTable::items() const
{
    return m_model->source;
}

JsonList ItemTable::selectedItems() const
{
    QList<int> rows;
    const QModelIndexList indexes = selectionModel()->selectedRows();
    for (const QModelIndex &index : indexes)
        rows << index.row();
    std::sort(rows.begin(), rows.end());
    JsonList result;
    for (const int row : std::as_const(rows))
        result << m_model->rows.at(row);
    return result;
}

int ItemTable::selectionCount() const
{
    return int(selectionModel()->selectedRows().size());
}

Json ItemTable::selectedItem() const
{
    const JsonList selected = selectedItems();
    return selected.size() == 1 ? selected.first() : Json();
}

void ItemTable::selectionChanged(const QItemSelection &selected, const QItemSelection &deselected)
{
    QTreeView::selectionChanged(selected, deselected);
    if (!m_loading)
        Q_EMIT selectionChangedByAny();
}

void ItemTable::paintEvent(QPaintEvent *event)
{
    QTreeView::paintEvent(event);
    if (m_model->rowCount() > 0 || m_emptyText.isEmpty())
        return;
    QPainter painter(viewport());
    painter.setPen(Theme::muted());
    painter.drawText(viewport()->rect().adjusted(16, 24, -16, -8), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_emptyText);
}

void ItemTable::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        const Json item = selectedItem();
        if (!item.isEmpty()) {
            Q_EMIT itemActivated(item);
            return;
        }
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        return;
    }
    QTreeView::keyPressEvent(event);
}

void ItemTable::copySelection() const
{
    QStringList lines;
    const JsonList selected = selectedItems();
    for (const Json &item : selected) {
        QStringList cells;
        for (const Column &column : std::as_const(m_model->columns))
            cells << column.text(item);
        lines << cells.join(u'\t');
    }
    if (!lines.isEmpty())
        QGuiApplication::clipboard()->setText(lines.join(u'\n'));
}

void ItemTable::startDrag(Qt::DropActions)
{
    if (selectionCount() > 0)
        Q_EMIT itemsDragged();
}
