// Works the windows of the program against the mock server and saves pictures of them.
//
//   sdsman-qt-uitest SCENARIO SERVER[:PORT] OUTPUT-FOLDER [LANGUAGE]
//
// Give it XDG_CONFIG_HOME, XDG_DATA_HOME and XDG_CACHE_HOME of its own: it changes the preferences.
#include "core/error.h"
#include "core/format.h"
#include "core/localizer.h"
#include "shell/mainwindow.h"
#include "shell/settingsmenu.h"
#include "shell/navigation.h"
#include "ui/itemtable.h"
#include "ui/messagebar.h"
#include "ui/theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QCheckBox>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QToolButton>
#include <QStandardPaths>
#include <QTreeWidget>

#include <cstdio>
#include <cstdlib>

#ifdef HAVE_BREEZE_ICONS
#include <BreezeIcons>
#endif

using namespace Qt::StringLiterals;

namespace
{
QString output;
QString server;
int problems = 0;
int pictures = 0;

void report(const QString &text)
{
    ++problems;
    printf("PROBLEM: %s\n", qUtf8Printable(text));
    fflush(stdout);
}

void expect(bool good, const QString &what)
{
    if (!good)
        report("expected: "_L1 + what);
}

/// The window that the user can use now.
QWidget *top()
{
    if (QWidget *modal = QApplication::activeModalWidget())
        return modal;
    const QWidgetList windows = QApplication::topLevelWidgets();
    for (QWidget *window : windows) {
        if (window->isVisible() && (qobject_cast<QMainWindow *>(window) || qobject_cast<QDialog *>(window)))
            return window;
    }
    return nullptr;
}

QString bare(QString text)
{
    return text.remove(u'&').trimmed();
}

template<class T>
QList<T *> visible()
{
    QList<T *> found;
    if (QWidget *window = top()) {
        const QList<T *> all = window->findChildren<T *>();
        for (T *one : all) {
            if (one->isVisibleTo(window))
                found << one;
        }
    }
    return found;
}

/// Texts that do not fit where they are.
void checkFit(const QString &where)
{
    const QList<QTreeWidget *> trees = visible<NavigationTree>().isEmpty() ? QList<QTreeWidget *>() : QList<QTreeWidget *>{visible<NavigationTree>().first()};
    for (const QTreeWidget *tree : trees) {
        for (QTreeWidgetItemIterator it(const_cast<QTreeWidget *>(tree)); *it; ++it) {
            if (tree->fontMetrics().horizontalAdvance((*it)->text(0)) + tree->style()->pixelMetric(QStyle::PM_SmallIconSize) + 4 > tree->visualItemRect(*it).width())
                report(u"%1: page name \"%2\" is cut off"_s.arg(where, (*it)->text(0)));
        }
    }
    const QWidgetList all = visible<QWidget>();
    for (const QWidget *one : all) {
        const auto isText = [](const QWidget *w) { return qobject_cast<const QLabel *>(w) || qobject_cast<const QLineEdit *>(w) || qobject_cast<const QAbstractButton *>(w) || qobject_cast<const QComboBox *>(w); };
        for (const QWidget *other : all) {
            // Those inside the frame of another widget, as in a list or an editor, are not next to each other.
            if (one < other && one->parentWidget() == other->parentWidget() && isText(one) && isText(other) && one->parentWidget()->layout()
                && one->geometry().adjusted(1, 1, -1, -1).intersects(other->geometry()))
                report(u"%1: %2 and %3 overlap"_s.arg(where, QString::fromLatin1(one->metaObject()->className()), QString::fromLatin1(other->metaObject()->className())));
        }
    }
    const QList<QLineEdit *> edits = visible<QLineEdit>();
    for (const QLineEdit *edit : edits) {
        if (edit->fontMetrics().horizontalAdvance(edit->placeholderText()) > edit->width() - 8)
            report(u"%1: hint \"%2\" is cut off"_s.arg(where, edit->placeholderText()));
    }
    const QList<QAbstractButton *> buttons = visible<QAbstractButton>();
    for (const QAbstractButton *button : buttons) {
        if (!button->text().isEmpty() && !qobject_cast<const QToolButton *>(button) && button->width() < button->minimumSizeHint().width() - 1)
            report(u"%1: button \"%2\" is cut off"_s.arg(where, button->text()));
    }
    const QList<QLabel *> labels = visible<QLabel>();
    for (const QLabel *label : labels) {
        if (label->text().isEmpty() || !label->pixmap().isNull() || label->sizePolicy().horizontalPolicy() == QSizePolicy::Ignored)
            continue;
        if (label->wordWrap() ? label->heightForWidth(label->width()) > label->height() + 1 : label->sizeHint().width() > label->width() + 1)
            report(u"%1: label \"%2\" is cut off"_s.arg(where, label->text().left(60)));
    }
}

Task<> settle(int milliseconds = 250)
{
    co_await delay(milliseconds);
}

Task<> shot(QString name)
{
    co_await settle();
    QWidget *window = top();
    if (!window) {
        report("no window for "_L1 + name);
        co_return;
    }
    checkFit(name);
    window->grab().save(u"%1/%2-%3.png"_s.arg(output).arg(QString::number(++pictures).rightJustified(3, u'0')).arg(name));
}

/// Waits for something that takes a moment.
Task<bool> until(std::function<bool()> condition, QString what, int milliseconds = 15000)
{
    for (int waited = 0; waited < milliseconds; waited += 50) {
        if (condition())
            co_return true;
        co_await delay(50);
    }
    report("waited in vain for "_L1 + what);
    co_return false;
}

QAbstractButton *button(const QString &text)
{
    const QList<QAbstractButton *> buttons = visible<QAbstractButton>();
    for (QAbstractButton *one : buttons) {
        if (bare(one->text()) == bare(text))
            return one;
    }
    return nullptr;
}

/// Clicks from the event loop, because the click may open a dialog that waits.
Task<> click(QString text)
{
    if (!co_await until([text] { return button(text) && button(text)->isEnabled(); }, "button "_L1 + text, 8000))
        co_return;
    QMetaObject::invokeMethod(button(text), &QAbstractButton::click, Qt::QueuedConnection);
    co_await settle(150);
}

QAction *action(const QString &text)
{
    QWidget *window = top();
    const QList<QAction *> actions = window ? window->findChildren<QAction *>() : QList<QAction *>();
    for (QAction *one : actions) {
        if (bare(one->text()) == bare(text) && one->isVisible() && !one->menu())
            return one;
    }
    return nullptr;
}

Task<> act(QString text)
{
    if (!co_await until([text] { return action(text) && action(text)->isEnabled(); }, "action "_L1 + text, 8000))
        co_return;
    QMetaObject::invokeMethod(action(text), &QAction::trigger, Qt::QueuedConnection);
    co_await settle(300);
}

/// The field next to a label, or the one with a placeholder.
QWidget *input(const QString &label)
{
    const QList<QLabel *> labels = visible<QLabel>();
    for (const QLabel *one : labels) {
        if (bare(one->text()).remove(u':') == bare(label).remove(u':') && one->buddy())
            return one->buddy();
    }
    const QList<QLineEdit *> edits = visible<QLineEdit>();
    for (QLineEdit *one : edits) {
        if (one->placeholderText() == label)
            return one;
    }
    return nullptr;
}

void type(const QString &label, const QString &text)
{
    QWidget *widget = input(label);
    if (auto *edit = qobject_cast<QLineEdit *>(widget)) {
        edit->setText(text);
        edit->setModified(true);
        Q_EMIT edit->textEdited(text);
    } else if (auto *plain = qobject_cast<QPlainTextEdit *>(widget)) {
        plain->setPlainText(text);
    } else {
        report("no field "_L1 + label);
    }
}

QString message()
{
    const QList<MessageBar *> bars = visible<MessageBar>();
    QStringList texts;
    for (const MessageBar *bar : bars)
        texts << bar->text();
    return texts.join(u' ').trimmed();
}

/// Everything that is written in the window.
QString allText()
{
    QStringList texts;
    const QList<QLabel *> labels = visible<QLabel>();
    for (const QLabel *label : labels)
        texts << label->text();
    const QList<QPlainTextEdit *> views = visible<QPlainTextEdit>();
    for (const QPlainTextEdit *view : views)
        texts << view->toPlainText();
    if (const auto *box = qobject_cast<QMessageBox *>(top()))
        texts << box->text();
    return texts.join(u'\n');
}

Task<> tabs(QString name)
{
    const QList<QTabWidget *> found = visible<QTabWidget>();
    if (found.isEmpty()) {
        report("no tabs in "_L1 + name);
        co_return;
    }
    QPointer<QTabWidget> widget = found.first();
    for (int i = 0; widget && i < widget->count(); ++i) {
        widget->setCurrentIndex(i);
        co_await shot(u"%1-tab%2"_s.arg(name).arg(i + 1));
    }
}

Task<> close()
{
    if (auto *dialog = qobject_cast<QDialog *>(top())) {
        QMetaObject::invokeMethod(dialog, &QDialog::reject, Qt::QueuedConnection);
        co_await settle(200);
    }
}

ItemTable *table()
{
    // The main list of a page is the topmost one.
    const QList<ItemTable *> tables = visible<ItemTable>();
    const auto y = [](const ItemTable *t) { return t->mapToGlobal(QPoint()).y(); };
    const auto top = std::min_element(tables.begin(), tables.end(), [y](const ItemTable *a, const ItemTable *b) { return y(a) < y(b); });
    return top == tables.end() ? nullptr : *top;
}

Task<> select(QString text)
{
    const auto row = [text] {
        const ItemTable *list = table();
        for (int i = 0; list && i < list->model()->rowCount(); ++i) {
            for (int c = 0; c < list->model()->columnCount(); ++c) {
                if (list->model()->index(i, c).data().toString() == text)
                    return i;
            }
        }
        return -1;
    };
    if (co_await until([row] { return row() >= 0; }, "row "_L1 + text))
        table()->selectionModel()->select(table()->model()->index(row(), 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    co_await settle(100);
}

int rows()
{
    return table() ? table()->model()->rowCount() : -1;
}

/// Goes to a page through the tree, as a user does.
Task<> go(QString key)
{
    for (auto *tree : visible<QTreeWidget>()) {
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            if ((*it)->data(0, Qt::UserRole).toString() == key) {
                tree->setCurrentItem(*it);
                co_await settle(600);
                co_return;
            }
        }
    }
    report("no page "_L1 + key);
}

/// Chooses a file in the dialog of Qt that is open.
Task<> pickFile(QString path)
{
    if (!co_await until([] { return qobject_cast<QFileDialog *>(top()); }, u"a file dialog"_s))
        co_return;
    auto *dialog = qobject_cast<QFileDialog *>(top());
    dialog->setDirectory(QFileInfo(path).path());
    co_await settle(300);
    if (auto *name = dialog->findChild<QLineEdit *>(u"fileNameEdit"_s))
        name->setText(QFileInfo(path).fileName());
    QMetaObject::invokeMethod(dialog, [dialog] { static_cast<QDialog *>(dialog)->accept(); }, Qt::QueuedConnection);
    co_await settle(400);
}

QString makeFile(const QString &name, const QByteArray &content)
{
    const QString path = output + u'/' + name;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write(content);
    return path;
}

Task<> signIn(QString user, QString password)
{
    static constexpr Loc loc("MainForm");
    co_await until([] { return qobject_cast<SignInDialog *>(top()); }, u"the sign-in dialog"_s);
    if (QAbstractButton *way = button(loc("rbPasswordSignIn.Text")))
        way->click();
    type(loc("Label3.Text"), server);
    type(loc("lblUserName.Text"), user);
    type(loc("lblPassword.Text"), password);
    co_await click(loc("btnSignIn.Text"));
}

bool inSession()
{
    return qobject_cast<QMainWindow *>(top()) != nullptr;
}

#include "scenarios.inc"
}

int main(int argc, char *argv[])
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QApplication::setApplicationName(u"sdsman-qt-uitest"_s);
    QApplication::setQuitOnLastWindowClosed(false);
#ifdef HAVE_BREEZE_ICONS
    BreezeIcons::initIcons();
#endif
    const QStringList arguments = QApplication::arguments();
    if (arguments.size() < 4 || !scenarios().contains(arguments.at(1))) {
        printf("Scenarios: %s\n", qUtf8Printable(QStringList(scenarios().keys()).join(u' ')));
        return 2;
    }
    server = arguments.at(2);
    output = arguments.at(3);
    QDir().mkpath(output);
    Preferences preferences;
    preferences.language = arguments.size() > 4 ? arguments.at(4) : u"en-US"_s;
    if (arguments.at(1) == "idle"_L1) {
        // As a user sets it: in the file. XDG_CONFIG_HOME must be a folder for the test.
        const QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/sdsman-qt"_L1;
        QDir().mkpath(folder);
        QFile file(folder + "/preferences.json"_L1);
        if (!file.exists() && file.open(QIODevice::WriteOnly))
            file.write(R"({"idleLockMinutes": 1, "language": "en-US"})");
        file.close();
        preferences.load();
    }
    preferences.useHttps = false;
    if (QStringList{u"https"_s, u"stranger"_s, u"signedin"_s}.contains(arguments.at(1)) && !qEnvironmentVariableIsSet("SDSMAN_TEST_HTTP"))
        preferences.useHttps = true;
    if (arguments.at(1) == "signedin"_L1)
        preferences.serverAddress = arguments.at(2);
    SettingsMenu::applyLanguage(preferences);
    MainWindow window(preferences);
    window.showSignIn();
    spawn([](std::function<Task<>(MainWindow &)> scenario, MainWindow &main) -> Task<> {
        co_await scenario(main);
        printf("%s: %d pictures, %d problems\n", qUtf8Printable(output), pictures, problems);
        fflush(stdout);
        std::_Exit(problems == 0 ? 0 : 1);
    }(scenarios().value(arguments.at(1)), window));
    QTimer::singleShot(arguments.at(1) == "signedin"_L1 ? 1500000 : 280000, [] {
        report(u"too slow"_s);
        std::_Exit(3);
    });
    return QApplication::exec();
}
