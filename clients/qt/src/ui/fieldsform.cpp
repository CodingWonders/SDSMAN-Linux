#include "fieldsform.h"

#include "core/error.h"
#include "core/localizer.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>

using namespace Qt::StringLiterals;

namespace
{
/// A date that can also be "none".
class OptionalDateTime : public QWidget
{
public:
    QCheckBox *check = new QCheckBox(this);
    QDateTimeEdit *edit = new QDateTimeEdit(this);

    OptionalDateTime()
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(check);
        layout->addWidget(edit, 1);
        edit->setCalendarPopup(true);
        edit->setDisplayFormat(QLocale().dateTimeFormat(QLocale::ShortFormat).replace("yy"_L1, "yyyy"_L1).replace("yyyyyyyy"_L1, "yyyy"_L1));
        edit->setEnabled(false);
        QObject::connect(check, &QCheckBox::toggled, edit, &QWidget::setEnabled);
        setFocusProxy(check);
    }
    void set(const QDateTime &time)
    {
        edit->setDateTime(time.isValid() ? time.toLocalTime() : QDateTime::currentDateTime());
        check->setChecked(time.isValid());
    }
};
}

Field Field::text(const char *name, const QString &label, const QJsonValue &value, const QString &placeholder)
{
    return {name, label, Text, value, placeholder};
}

Field Field::multiline(const char *name, const QString &label, const QJsonValue &value, int rows)
{
    return {name, label, Multiline, value, {}, {}, rows};
}

Field Field::number(const char *name, const QString &label, const QJsonValue &value, const QString &placeholder)
{
    return {name, label, Number, value, placeholder};
}

Field Field::check(const char *name, const QString &label, bool value)
{
    return {name, label, Check, value};
}

Field Field::choice(const char *name, const QString &label, Choices choices, const QJsonValue &value, const QString &emptyLabel)
{
    if (!emptyLabel.isEmpty())
        choices.prepend({QString(), emptyLabel});
    return {name, label, Choice, value, {}, choices};
}

Field Field::editableChoice(const char *name, const QString &label, const QStringList &choices, const QJsonValue &value, const QString &placeholder)
{
    Choices entries;
    for (const QString &choice : choices)
        entries.append({choice, choice});
    return {name, label, EditableChoice, value, placeholder, entries};
}

Field Field::dateTime(const char *name, const QString &label, const QJsonValue &value)
{
    return {name, label, DateTime, value};
}

Field Field::info(const char *name, const QString &label, const QString &value)
{
    return {name, label, Text, value, {}, {}, 5, true};
}

FieldsForm::FieldsForm(const QList<Field> &fields, QWidget *parent)
    : QWidget(parent)
    , m_layout(new QFormLayout(this))
{
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    setFields(fields);
}

void FieldsForm::setFields(const QList<Field> &fields)
{
    while (m_layout->rowCount() > 0)
        m_layout->removeRow(0);
    m_inputs.clear();
    m_fields = fields;
    for (const Field &field : fields) {
        QWidget *widget = createInput(field);
        m_inputs.insert(field.name, widget);
        if (field.kind == Field::Check)
            m_layout->addRow(QString(), widget);
        else if (field.kind == Field::Multiline) {
            auto *label = new QLabel(field.label + u':');
            label->setBuddy(widget);
            label->setAlignment(Qt::AlignRight | Qt::AlignTop);
            m_layout->addRow(label, widget);
        } else
            m_layout->addRow(field.label + u':', widget);
        setValue(field.name, field.value);
    }
}

QWidget *FieldsForm::createInput(const Field &field)
{
    switch (field.kind) {
    case Field::Check: {
        auto *box = new QCheckBox(field.label);
        connect(box, &QCheckBox::toggled, this, &FieldsForm::changed);
        return box;
    }
    case Field::Choice: {
        auto *combo = new QComboBox;
        for (const auto &[value, text] : field.choices)
            combo->addItem(text, value);
        connect(combo, &QComboBox::currentIndexChanged, this, &FieldsForm::changed);
        return combo;
    }
    case Field::EditableChoice: {
        auto *combo = new QComboBox;
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        for (const auto &[value, text] : field.choices)
            combo->addItem(text, value);
        combo->lineEdit()->setPlaceholderText(field.placeholder);
        connect(combo, &QComboBox::currentTextChanged, this, &FieldsForm::changed);
        return combo;
    }
    case Field::DateTime: {
        auto *input = new OptionalDateTime;
        connect(input->check, &QCheckBox::toggled, this, &FieldsForm::changed);
        connect(input->edit, &QDateTimeEdit::dateTimeChanged, this, &FieldsForm::changed);
        return input;
    }
    case Field::Multiline: {
        auto *edit = new QPlainTextEdit;
        edit->setFont(Theme::mono());
        edit->setLineWrapMode(QPlainTextEdit::NoWrap);
        edit->setTabChangesFocus(true);
        edit->setMinimumHeight(edit->fontMetrics().lineSpacing() * field.rows + 12);
        connect(edit, &QPlainTextEdit::textChanged, this, &FieldsForm::changed);
        return edit;
    }
    case Field::Text:
    case Field::Number:
        break;
    }
    auto *edit = new QLineEdit;
    edit->setPlaceholderText(field.placeholder);
    if (!field.placeholder.isEmpty())
        edit->setMinimumWidth(edit->fontMetrics().horizontalAdvance(field.placeholder) + 24);
    if (field.readOnly) {
        edit->setReadOnly(true);
        edit->setFrame(false);
        QPalette palette;
        palette.setColor(QPalette::Base, Qt::transparent);
        edit->setPalette(palette);
    }
    connect(edit, &QLineEdit::textChanged, this, &FieldsForm::changed);
    return edit;
}

QJsonValue FieldsForm::value(const char *name) const
{
    const auto spec = std::find_if(m_fields.begin(), m_fields.end(), [name](const Field &f) { return qstrcmp(f.name, name) == 0; });
    Q_ASSERT(spec != m_fields.end());
    const QWidget *widget = m_inputs.value(name);
    switch (spec->kind) {
    case Field::Check:
        return static_cast<const QCheckBox *>(widget)->isChecked();
    case Field::Choice:
        return orNull(static_cast<const QComboBox *>(widget)->currentData().toString());
    case Field::EditableChoice:
        return orNull(static_cast<const QComboBox *>(widget)->currentText());
    case Field::DateTime: {
        const auto *input = static_cast<const OptionalDateTime *>(widget);
        return input->check->isChecked() ? QJsonValue(input->edit->dateTime().toUTC().toString(Qt::ISODate)) : QJsonValue(QJsonValue::Null);
    }
    case Field::Multiline: {
        const QString text = static_cast<const QPlainTextEdit *>(widget)->toPlainText();
        return text.trimmed().isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text);
    }
    case Field::Number: {
        const QString text = static_cast<const QLineEdit *>(widget)->text().trimmed();
        if (text.isEmpty())
            return QJsonValue::Null;
        bool valid = false;
        const int number = QLocale().toInt(text, &valid);
        if (valid)
            return number;
        const int plain = text.toInt(&valid);
        if (!valid)
            throw AppError(Loc("FieldsPanel").f("EnterWholeNumber.Message", spec->label));
        return plain;
    }
    case Field::Text:
        break;
    }
    return orNull(static_cast<const QLineEdit *>(widget)->text());
}

void FieldsForm::setValue(const char *name, const QJsonValue &value)
{
    QWidget *widget = m_inputs.value(name);
    const QString text = value.isDouble() ? QString::number(value.toInteger()) : value.toString();
    if (auto *check = qobject_cast<QCheckBox *>(widget)) {
        check->setChecked(value.toBool());
    } else if (auto *combo = qobject_cast<QComboBox *>(widget)) {
        if (combo->isEditable()) {
            combo->setCurrentText(text);
            return;
        }
        // A value this program does not know is shown as it is, so that saving does not change it.
        int index = combo->findData(text);
        if (index < 0 && !text.isEmpty()) {
            combo->addItem(text, text);
            index = combo->count() - 1;
        }
        combo->setCurrentIndex(std::max(0, index));
    } else if (auto *edit = qobject_cast<QPlainTextEdit *>(widget)) {
        edit->setPlainText(text);
    } else if (auto *line = qobject_cast<QLineEdit *>(widget)) {
        line->setText(text);
        line->setCursorPosition(0);
    } else {
        static_cast<OptionalDateTime *>(widget)->set(parseTime(text));
    }
}

void FieldsForm::setFieldVisible(const char *name, bool visible)
{
    m_layout->setRowVisible(m_inputs.value(name), visible);
}

void FieldsForm::setFieldEnabled(const char *name, bool enabled)
{
    m_inputs.value(name)->setEnabled(enabled);
}

void FieldsForm::setReadOnly()
{
    for (QWidget *widget : std::as_const(m_inputs)) {
        if (auto *line = qobject_cast<QLineEdit *>(widget))
            line->setReadOnly(true);
        else if (auto *edit = qobject_cast<QPlainTextEdit *>(widget))
            edit->setReadOnly(true);
        else
            widget->setEnabled(false);
    }
}

Json FieldsForm::toJson() const
{
    Json result;
    for (const Field &field : m_fields)
        result.insert(QLatin1String(field.name), value(field.name));
    return result;
}
