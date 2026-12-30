#include "common.h"

#include "core/xmlfile.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>

using namespace Qt::StringLiterals;

QString caption(QString text)
{
    text = text.trimmed();
    while (text.endsWith(u':') || text.endsWith(u'\uFF1A') || text.endsWith(QChar::Nbsp) || text.endsWith(u' '))
        text.chop(1);
    return text;
}

QJsonArray toArray(const JsonList &items)
{
    QJsonArray array;
    for (const Json &item : items)
        array.append(item);
    return array;
}

QJsonArray toArray(const QStringList &items)
{
    return QJsonArray::fromStringList(items);
}

QString jsonText(const Json &value)
{
    return QString::fromUtf8(QJsonDocument(value).toJson());
}

QPushButton *moreButton(const QString &text, FieldsForm *form, const QList<const char *> &fields, QDialog *dialog)
{
    auto *button = new QPushButton(Theme::icon(u"arrow-down go-down"_s), text);
    button->setFlat(true);
    button->setAutoDefault(false);
    for (const char *name : fields)
        form->setFieldVisible(name, false);
    QObject::connect(button, &QPushButton::clicked, form, [=] {
        button->hide();
        for (const char *name : fields)
            form->setFieldVisible(name, true);
        form->input(fields.first())->setFocus();
        dialog->adjustSize();
    });
    return button;
}

BatchDialog::BatchDialog(const QString &title, const JsonList &items, QWidget *parent)
    : AsyncDialog(title, parent)
    , m_items(items)
{
    body()->addStrut(460); // longer translations make the dialog wider
}

QVBoxLayout *BatchDialog::addWarning(const QString &question)
{
    auto *row = new QHBoxLayout;
    auto *icon = new QLabel;
    icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxWarning, nullptr, this).pixmap(style()->pixelMetric(QStyle::PM_MessageBoxIconSize)));
    row->addWidget(icon, 0, Qt::AlignTop);
    auto *texts = new QVBoxLayout;
    texts->addWidget(makeLabel(question));
    texts->addSpacing(8);
    row->addLayout(texts, 1);
    body()->addLayout(row, 1);
    return texts;
}

void BatchDialog::setDeleteButton(const QString &text)
{
    setSubmitButton(text, u"edit-delete"_s);
    const QList<QAbstractButton *> all = buttons()->buttons();
    for (QAbstractButton *button : all) {
        if (auto *push = qobject_cast<QPushButton *>(button); push && buttons()->buttonRole(button) == QDialogButtonBox::RejectRole) {
            push->setDefault(true);
            push->setFocus();
        }
    }
}

BatchResult BatchDialog::run()
{
    if (exec() == QDialog::Accepted)
        return BatchResult::Done;
    return m_changed ? BatchResult::Partly : BatchResult::Cancelled;
}

Task<> BatchDialog::runAll(std::function<Task<>(Json)> work, std::function<QString(const Json &)> name)
{
    const JsonList all = m_items;
    JsonList failed;
    QStringList problems;
    for (const Json &item : all) {
        try {
            co_await work(item);
            m_changed = true;
        } catch (const std::exception &e) {
            failed << item;
            problems << (all.size() == 1 ? describeError(e) : name(item) + describeError(e));
        }
    }
    m_items = failed;
    if (!problems.isEmpty())
        throw AppError(problems.join(u'\n'));
}

PropertiesDialog::PropertiesDialog(const QString &title, bool canEdit, QWidget *parent)
    : AsyncDialog(title, parent)
    , m_canEdit(canEdit)
    , m_tabs(new QTabWidget)
{
    resize(620, 640);
    body()->addWidget(m_tabs);
    static constexpr Loc loc("ImagePropertiesDialog");
    if (canEdit) {
        setSubmitButton(loc("btnOk.Text"));
        m_apply = buttons()->addButton(Dialogs::plain(loc("btnApply.Text")), QDialogButtonBox::ApplyRole);
        m_apply->setIcon(Theme::icon(u"dialog-ok-apply"_s));
        m_apply->setEnabled(false);
        connect(m_apply, &QPushButton::clicked, this, [this] { runAction([this] { return locked([this] { return saveAll(); }); }); });
    } else {
        QPushButton *close = buttons()->addButton(Dialogs::plain(Loc("TextViewerDialog")("btnClose.Text")), QDialogButtonBox::RejectRole);
        close->setIcon(Theme::icon(u"dialog-close window-close"_s));
        close->setDefault(true);
    }
}

bool PropertiesDialog::run()
{
    exec();
    return m_saved || m_savedPartly;
}

QVBoxLayout *PropertiesDialog::addTab(const QString &title)
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    m_tabs->addTab(page, title);
    return layout;
}

void PropertiesDialog::addHeader(QVBoxLayout *layout, const QString &icon, QWidget *widget)
{
    auto *row = new QHBoxLayout;
    auto *picture = new QLabel;
    picture->setPixmap(Theme::icon(icon).pixmap(48));
    row->addWidget(picture, 0, Qt::AlignTop);
    row->addWidget(widget, 1);
    layout->addLayout(row);
    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    layout->addWidget(line);
}

void PropertiesDialog::addSettingsTab(const QString &title, const QString &copyText)
{
    QVBoxLayout *layout = addTab(title);
    m_settings = new QTreeWidget;
    m_settings->setColumnCount(2);
    m_settings->setHeaderHidden(true);
    m_settings->setAlternatingRowColors(true);
    layout->addWidget(m_settings);
    auto *copy = new QPushButton(Theme::icon(u"edit-copy"_s), copyText);
    copy->setAutoDefault(false);
    connect(copy, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(jsonText(m_value)); });
    layout->addWidget(copy, 0, Qt::AlignLeft);
}

static void addValue(QTreeWidgetItem *parent, const QString &name, const QJsonValue &value)
{
    auto *item = new QTreeWidgetItem(parent, {name});
    if (value.isObject()) {
        const Json object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            addValue(item, it.key(), it.value());
    } else if (value.isArray()) {
        const QJsonArray array = value.toArray();
        item->setText(1, u"[%1]"_s.arg(array.size()));
        for (qsizetype i = 0; i < array.size(); ++i)
            addValue(item, QString::number(i + 1), array.at(i));
    } else {
        item->setText(1, value.toVariant().toString());
        item->setToolTip(1, item->text(1));
    }
}

void PropertiesDialog::showSettings(const Json &value)
{
    m_value = value;
    m_settings->clear();
    for (auto it = value.begin(); it != value.end(); ++it)
        addValue(m_settings->invisibleRootItem(), it.key(), it.value());
    m_settings->resizeColumnToContents(0);
}

void PropertiesDialog::updateApply()
{
    if (m_apply)
        m_apply->setEnabled(isDirty() && !isBusy());
}

Task<> PropertiesDialog::saveAll()
{
    if (!isDirty())
        co_return;
    co_await save();
    m_saved = true;
    // What was applied is not undone by leaving now.
    const QList<QAbstractButton *> all = buttons()->buttons();
    for (QAbstractButton *button : all) {
        if (buttons()->buttonRole(button) == QDialogButtonBox::RejectRole) {
            button->setText(Dialogs::plain(Loc("TextViewerDialog")("btnClose.Text")));
            button->setIcon(Theme::icon(u"dialog-close window-close"_s));
        }
    }
}

Task<> PropertiesDialog::submit()
{
    return saveAll();
}

void PropertiesDialog::setBusy(bool busy)
{
    AsyncDialog::setBusy(busy);
    updateApply();
}

RowsTable::RowsTable(const QList<Heading> &headings, QWidget *parent)
    : QTableWidget(0, int(headings.size()), parent)
    , m_headings(headings)
{
    QStringList titles;
    for (const Heading &heading : headings)
        titles << heading.title;
    setHorizontalHeaderLabels(titles);
    verticalHeader()->hide();
    setSelectionBehavior(SelectRows);
    for (int i = 0; i < headings.size(); ++i)
        horizontalHeader()->setSectionResizeMode(i, headings.at(i).choices.isEmpty() ? QHeaderView::Stretch : QHeaderView::ResizeToContents);
    connect(this, &QTableWidget::itemChanged, this, &RowsTable::changed);
}

void RowsTable::setEditable(bool editable)
{
    m_editable = editable;
    setEditTriggers(editable ? AllEditTriggers : NoEditTriggers);
    for (QPushButton *button : std::as_const(m_buttons))
        button->setEnabled(editable);
}

void RowsTable::clearRows()
{
    setRowCount(0);
}

void RowsTable::addRow(const QStringList &values)
{
    const int row = rowCount();
    insertRow(row);
    for (int i = 0; i < m_headings.size(); ++i) {
        const QString value = values.value(i);
        if (m_headings.at(i).choices.isEmpty()) {
            setItem(row, i, new QTableWidgetItem(value));
            continue;
        }
        auto *combo = new QComboBox;
        for (const auto &[key, text] : m_headings.at(i).choices)
            combo->addItem(text, key);
        int index = combo->findData(value);
        if (index < 0 && !value.isEmpty()) {
            combo->addItem(value, value);
            index = combo->count() - 1;
        }
        combo->setCurrentIndex(std::max(0, index));
        combo->setEnabled(m_editable);
        connect(combo, &QComboBox::currentIndexChanged, this, &RowsTable::changed);
        setCellWidget(row, i, combo);
    }
    resizeRowToContents(row);
}

void RowsTable::removeSelected()
{
    QList<int> numbers;
    const QModelIndexList selected = selectionModel()->selectedRows();
    for (const QModelIndex &index : selected)
        numbers << index.row();
    if (numbers.isEmpty() && currentRow() >= 0)
        numbers << currentRow();
    if (numbers.isEmpty())
        return;
    std::sort(numbers.begin(), numbers.end(), std::greater<>());
    for (const int row : std::as_const(numbers))
        QTableWidget::removeRow(row);
    Q_EMIT changed();
}

QList<QStringList> RowsTable::rows() const
{
    QList<QStringList> result;
    for (int row = 0; row < rowCount(); ++row) {
        QStringList values;
        for (int i = 0; i < m_headings.size(); ++i) {
            if (const auto *combo = qobject_cast<QComboBox *>(cellWidget(row, i)))
                values << combo->currentData().toString();
            else
                values << (item(row, i) ? item(row, i)->text().trimmed() : QString());
        }
        result << values;
    }
    return result;
}

QLayout *RowsTable::buttonRow(const QString &add, const QString &remove)
{
    auto *layout = new QHBoxLayout;
    auto *addButton = new QPushButton(Theme::icon(u"list-add"_s), add);
    auto *removeButton = new QPushButton(Theme::icon(u"list-remove"_s), remove);
    for (QPushButton *button : {addButton, removeButton}) {
        button->setAutoDefault(false);
        button->setEnabled(m_editable);
        layout->addWidget(button);
        m_buttons << button;
    }
    layout->addStretch(1);
    connect(addButton, &QPushButton::clicked, this, [this] {
        addRow();
        for (int i = 0; i < m_headings.size(); ++i) {
            if (m_headings.at(i).choices.isEmpty()) {
                setCurrentCell(rowCount() - 1, i);
                editItem(item(rowCount() - 1, i));
                break;
            }
        }
        Q_EMIT changed();
    });
    connect(removeButton, &QPushButton::clicked, this, &RowsTable::removeSelected);
    return layout;
}

RowsTable *driverFilterTable(const Loc &loc)
{
    return new RowsTable({{loc("colType.HeaderText"), describeAll("FilterType", Values::DriverFilterTypes)},
                          {loc("colPolicy.HeaderText"), describeAll("FilterPolicy", Values::FilterPolicies)},
                          {loc("colValues.HeaderText"), {}}});
}

void showDriverFilters(RowsTable *table, const JsonList &filters)
{
    table->clearRows();
    for (const Json &filter : filters)
        table->addRow({str(filter, "type"), str(filter, "policy"), strs(filter, "values").join(", "_L1)});
}

QJsonArray readDriverFilters(const RowsTable *table)
{
    QJsonArray filters;
    const QList<QStringList> rows = table->rows();
    for (const QStringList &row : rows)
        filters.append(Json{{u"type"_s, row.at(0)}, {u"policy"_s, row.at(1)}, {u"values"_s, toArray(splitList(row.at(2)))}});
    return filters;
}

UnattendPicker::UnattendPicker(const Loc &loc, const char *titleKey, std::function<void(const QString &)> showError, QWidget *parent)
    : QWidget(parent)
    , m_showError(std::move(showError))
    , m_file(new QLineEdit)
    , m_remove(new QPushButton(Theme::icon(u"edit-delete"_s), Dialogs::plain(loc("btnRemoveFile.Text"))))
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_file->setReadOnly(true);
    layout->addWidget(m_file, 1);
    auto *select = new QPushButton(Theme::icon(u"document-open"_s), Dialogs::plain(loc("btnSelectFile.Text")));
    layout->addWidget(select);
    layout->addWidget(m_remove);
    m_remove->setEnabled(false);
    const QString title = loc(titleKey);
    const QString filter = Dialogs::fileFilter(loc("UnattendFilesXmlXmlAll.Message"));
    connect(select, &QPushButton::clicked, this, [this, title, filter] {
        const QString file = QFileDialog::getOpenFileName(window(), title, {}, filter);
        if (!file.isEmpty())
            load(file);
    });
    connect(m_remove, &QPushButton::clicked, this, [this] { set({}, {}); });
}

void UnattendPicker::load(const QString &fileName)
{
    try {
        set(readXmlFile(fileName), fileName);
    } catch (const AppError &e) {
        m_showError(e.message());
    }
}

void UnattendPicker::set(const QString &xml, const QString &fileName)
{
    m_xml = xml;
    m_file->setText(fileName);
    m_remove->setEnabled(!xml.isEmpty());
    m_showError({});
}

UnattendOption::UnattendOption(const Loc &loc, const QString &pickerTitle, bool canEdit, std::function<void(const QString &)> showError, QWidget *parent)
    : QWidget(parent)
    , m_showError(std::move(showError))
    , m_canEdit(canEdit)
    , m_check(new QCheckBox(loc("chkUnattend.Text")))
    , m_file(new QLineEdit)
    , m_select(new QPushButton(Theme::icon(u"document-open"_s), loc("btnSelectFile.Text")))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_check);
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(loc("lblUnattendFileCaption.Text")));
    m_file->setReadOnly(true);
    row->addWidget(m_file, 1);
    row->addWidget(m_select);
    layout->addLayout(row);
    m_check->setEnabled(canEdit);
    m_select->setAutoDefault(false);
    const QString filter = Dialogs::fileFilter(loc("UnattendFilesXmlXmlAll.Message"));
    connect(m_select, &QPushButton::clicked, this, [this, pickerTitle, filter] {
        const QString file = QFileDialog::getOpenFileName(window(), pickerTitle, {}, filter);
        if (!file.isEmpty())
            load(file);
    });
    connect(m_check, &QCheckBox::toggled, this, [this] {
        updateFields();
        Q_EMIT changed();
    });
    updateFields();
}

void UnattendOption::show(bool hasFile, const QString &stored)
{
    m_xml.clear();
    m_file->setText(hasFile ? stored : QString());
    m_check->setChecked(hasFile);
    updateFields();
}

bool UnattendOption::isUsed() const
{
    return m_check->isChecked();
}

void UnattendOption::load(const QString &fileName)
{
    if (!m_canEdit)
        return;
    try {
        m_xml = readXmlFile(fileName);
    } catch (const AppError &e) {
        m_showError(e.message());
        return;
    }
    m_showError({});
    m_file->setText(fileName);
    m_check->setChecked(true);
    Q_EMIT changed();
}

void UnattendOption::updateFields()
{
    m_file->setEnabled(m_check->isChecked());
    m_select->setEnabled(m_canEdit && m_check->isChecked());
}

JobPanel::JobPanel(Api &api, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
    , m_status(makeLabel())
    , m_error(makeLabel())
    , m_progress(new QProgressBar)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_status);
    layout->addWidget(m_progress);
    layout->addWidget(m_error);
    setLabelColor(m_error, Theme::bad());
}

Task<Json> JobPanel::follow(Json job)
{
    show(job);
    while (!isFinished(job)) {
        co_await delay(1000);
        try {
            const Json latest = co_await m_api.job(str(job, "id"));
            if (!latest.isEmpty())
                job = latest;
            m_error->clear();
        } catch (const std::exception &e) {
            m_error->setText(describeError(e));
        }
        show(job);
    }
    co_return job;
}

void JobPanel::show(const Json &job)
{
    m_status->setText(u"%1\n%2 (%3)"_s.arg(str(job, "description"), describe("JobStatus", str(job, "status")), describeJobProgress(job)));
    m_progress->setValue(int(num(job, "progress")));
}

Task<> discardUpload(Api &api, QString uploadId)
{
    try {
        co_await api.deleteUpload(uploadId);
    } catch (const std::exception &e) {
        qWarning("An unused upload was not deleted: %s", e.what());
    }
}

QPlainTextEdit *summaryView()
{
    auto *view = new QPlainTextEdit;
    view->setReadOnly(true);
    return view;
}

void setLabelColor(QLabel *label, const QColor &color)
{
    Theme::setTextColor(label, color);
}

CheckList::CheckList(const QStringList &titles, QWidget *parent)
    : QTreeWidget(parent)
{
    setHeaderLabels(titles);
    setRootIsDecorated(false);
    setAlternatingRowColors(true);
    setUniformRowHeights(true);
    setSelectionMode(ExtendedSelection);
}

void CheckList::add(const Json &item, const QStringList &texts, bool isChecked, const QString &tip)
{
    auto *row = new QTreeWidgetItem(this, texts);
    row->setData(0, Qt::UserRole, item);
    row->setCheckState(0, isChecked ? Qt::Checked : Qt::Unchecked);
    if (!tip.isEmpty()) {
        for (int i = 0; i < texts.size(); ++i)
            row->setToolTip(i, tip);
    }
}

JsonList CheckList::checkedItems() const
{
    JsonList result;
    for (int i = 0; i < topLevelItemCount(); ++i) {
        if (topLevelItem(i)->checkState(0) == Qt::Checked)
            result << topLevelItem(i)->data(0, Qt::UserRole).toJsonObject();
    }
    return result;
}

void CheckList::checkAll(bool isChecked)
{
    for (int i = 0; i < topLevelItemCount(); ++i)
        topLevelItem(i)->setCheckState(0, isChecked ? Qt::Checked : Qt::Unchecked);
}

void CheckList::keyPressEvent(QKeyEvent *event)
{
    if (event->key() != Qt::Key_Space || !currentItem()) {
        QTreeWidget::keyPressEvent(event);
        return;
    }
    const Qt::CheckState state = currentItem()->checkState(0) == Qt::Checked ? Qt::Unchecked : Qt::Checked;
    const QList<QTreeWidgetItem *> selected = selectedItems();
    for (QTreeWidgetItem *item : selected)
        item->setCheckState(0, state);
}
