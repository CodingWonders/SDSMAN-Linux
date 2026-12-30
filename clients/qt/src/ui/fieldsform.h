// A form whose fields are described in code and read back as JSON.
#pragma once

#include "core/format.h"
#include "core/json.h"

#include <QHash>
#include <QWidget>

class QFormLayout;

struct Field {
    enum Kind { Text, Multiline, Number, Check, Choice, EditableChoice, DateTime };

    const char *name;
    QString label;
    Kind kind = Text;
    QJsonValue value = {};
    QString placeholder = {};
    Choices choices = {};
    int rows = 5;
    bool readOnly = false;

    static Field text(const char *name, const QString &label, const QJsonValue &value = {}, const QString &placeholder = {});
    static Field multiline(const char *name, const QString &label, const QJsonValue &value = {}, int rows = 5);
    static Field number(const char *name, const QString &label, const QJsonValue &value = {}, const QString &placeholder = {});
    static Field check(const char *name, const QString &label, bool value = false);
    /// An empty label adds no "nothing chosen" entry.
    static Field choice(const char *name, const QString &label, Choices choices, const QJsonValue &value = {}, const QString &emptyLabel = {});
    static Field editableChoice(const char *name, const QString &label, const QStringList &choices, const QJsonValue &value = {}, const QString &placeholder = {});
    static Field dateTime(const char *name, const QString &label, const QJsonValue &value = {});
    /// Text that cannot be changed, but can be copied.
    static Field info(const char *name, const QString &label, const QString &value);
};

class FieldsForm : public QWidget
{
    Q_OBJECT
public:
    explicit FieldsForm(const QList<Field> &fields = {}, QWidget *parent = nullptr);

    void setFields(const QList<Field> &fields);
    QWidget *input(const char *name) const { return m_inputs.value(name); }
    /// Null for an empty field. Throws AppError when a number is not one.
    QJsonValue value(const char *name) const;
    QString text(const char *name) const { return value(name).toString(); }
    bool isChecked(const char *name) const { return value(name).toBool(); }
    void setValue(const char *name, const QJsonValue &value);
    void setFieldVisible(const char *name, bool visible);
    void setFieldEnabled(const char *name, bool enabled);
    void setReadOnly();
    /// Every field, the empty ones as null.
    Json toJson() const;

Q_SIGNALS:
    void changed();

private:
    QWidget *createInput(const Field &field);

    QFormLayout *m_layout;
    QList<Field> m_fields;
    QHash<QByteArray, QWidget *> m_inputs;
};
