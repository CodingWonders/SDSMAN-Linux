// What several dialogs of the pages have in common.
#pragma once

#include "show.h"
#include "ui/dialogs.h"
#include "ui/fieldsform.h"
#include "ui/filedrop.h"
#include "ui/theme.h"

#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTabWidget;


/// Label of a form from a text such as "&Name:": the form adds the colon.
QString caption(QString text);
QJsonArray toArray(const JsonList &items);
QJsonArray toArray(const QStringList &items);
QString jsonText(const Json &value);

/// Button that shows further fields of a form and goes away.
QPushButton *moreButton(const QString &text, FieldsForm *form, const QList<const char *> &fields, QDialog *dialog);

/// Dialog that does the same to several items. What failed stays, so that OK tries only that again.
class BatchDialog : public AsyncDialog
{
    Q_OBJECT
public:
    BatchDialog(const QString &title, const JsonList &items, QWidget *parent);
    BatchResult run();

protected:
    const JsonList &items() const { return m_items; }
    /// Shows the question of a dialog that deletes, next to a warning; gives the layout for what follows.
    QVBoxLayout *addWarning(const QString &question);
    /// The buttons of such a dialog: Enter does not delete.
    void setDeleteButton(const QString &text);
    Task<> runAll(std::function<Task<>(Json)> work, std::function<QString(const Json &)> name);
    /// The server is not as it was, also when the dialog is cancelled now.
    void setChanged() { m_changed = true; }

private:
    JsonList m_items;
    bool m_changed = false;
};

/// Properties of one thing of the server on tabs, with OK, Cancel and Apply.
class PropertiesDialog : public AsyncDialog
{
    Q_OBJECT
public:
    PropertiesDialog(const QString &title, bool canEdit, QWidget *parent);
    /// True when something was saved.
    bool run();

protected:
    bool canEdit() const { return m_canEdit; }
    QTabWidget *tabs() const { return m_tabs; }
    QVBoxLayout *addTab(const QString &title);
    /// Row with an icon and a widget next to it, and a line below.
    void addHeader(QVBoxLayout *layout, const QString &icon, QWidget *widget);
    /// Last tab, with everything the server sent.
    void addSettingsTab(const QString &title, const QString &copyText);
    void showSettings(const Json &value);

    virtual bool isDirty() const = 0;
    /// Saves what changed; may be called again when only a part was saved.
    virtual Task<> save() = 0;
    void updateApply();
    Task<> submit() override;
    void setBusy(bool busy) override;
    /// Also what failed halfway has changed something.
    bool m_savedPartly = false;

private:
    Task<> saveAll();

    bool m_canEdit;
    bool m_saved = false;
    QTabWidget *m_tabs;
    QPushButton *m_apply = nullptr;
    QTreeWidget *m_settings = nullptr;
    Json m_value;
};

/// Small table to edit, whose columns are text or a choice.
class RowsTable : public QTableWidget
{
    Q_OBJECT
public:
    struct Heading {
        QString title;
        Choices choices = {}; ///< text when empty
    };
    explicit RowsTable(const QList<Heading> &headings, QWidget *parent = nullptr);

    void setEditable(bool editable);
    void clearRows();
    void addRow(const QStringList &values = {});
    void removeSelected();
    QList<QStringList> rows() const;
    /// Buttons that add and remove rows.
    QLayout *buttonRow(const QString &add, const QString &remove);

Q_SIGNALS:
    void changed();

private:
    QList<Heading> m_headings;
    QList<QPushButton *> m_buttons;
    bool m_editable = true;
};

/// The table of the filters of a driver group.
RowsTable *driverFilterTable(const Loc &loc);
void showDriverFilters(RowsTable *table, const JsonList &filters);
QJsonArray readDriverFilters(const RowsTable *table);

/// Picks an unattend file for a wizard.
class UnattendPicker : public QWidget
{
    Q_OBJECT
public:
    UnattendPicker(const Loc &loc, const char *titleKey, std::function<void(const QString &)> showError, QWidget *parent = nullptr);
    /// Empty when there is none.
    QString xml() const { return m_xml; }
    void load(const QString &fileName);

private:
    void set(const QString &xml, const QString &fileName);

    std::function<void(const QString &)> m_showError;
    QLineEdit *m_file;
    QPushButton *m_remove;
    QString m_xml;
};

/// "Use an unattend file" of a properties dialog: a check box and the file.
class UnattendOption : public QWidget
{
    Q_OBJECT
public:
    UnattendOption(const Loc &loc, const QString &pickerTitle, bool canEdit, std::function<void(const QString &)> showError, QWidget *parent = nullptr);
    /// `stored`: what the field says when the server has a file.
    void show(bool hasFile, const QString &stored);
    bool isUsed() const;
    /// The file that was picked here; empty when none was.
    QString xml() const { return m_xml; }
    void load(const QString &fileName);

Q_SIGNALS:
    void changed();

private:
    void updateFields();

    std::function<void(const QString &)> m_showError;
    bool m_canEdit;
    QCheckBox *m_check;
    QLineEdit *m_file;
    QPushButton *m_select;
    QString m_xml;
};

/// Shows a job on a page of a wizard.
class JobPanel : public QWidget
{
    Q_OBJECT
public:
    explicit JobPanel(Api &api, QWidget *parent = nullptr);
    /// Ends with the finished job. A server that does not answer for a while is asked again.
    Task<Json> follow(Json job);

private:
    void show(const Json &job);

    Api &m_api;
    QLabel *m_status;
    QLabel *m_error;
    QProgressBar *m_progress;
};

/// Removes an upload that nothing uses. Never throws.
Task<> discardUpload(Api &api, QString uploadId);

/// Text to read on a page of a wizard.
QPlainTextEdit *summaryView();
/// Makes a label show good or bad news.
void setLabelColor(QLabel *label, const QColor &color);

/// List with check boxes and columns; the item is kept in the row.
class CheckList : public QTreeWidget
{
    Q_OBJECT
public:
    explicit CheckList(const QStringList &titles, QWidget *parent = nullptr);
    void add(const Json &item, const QStringList &texts, bool isChecked, const QString &tip = {});
    JsonList checkedItems() const;
    void checkAll(bool isChecked);

protected:
    /// The space bar changes everything selected.
    void keyPressEvent(QKeyEvent *event) override;
};
