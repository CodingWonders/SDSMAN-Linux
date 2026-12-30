#include "dialogs.h"

#include "core/format.h"
#include "theme.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace
{
/// A dialog of a coroutine. Its parent may be gone, and have deleted it, before the coroutine is.
template<class T>
struct Owned {
    QPointer<T> dialog;
    explicit Owned(T *d)
        : dialog(d)
    {
    }
    Owned(const Owned &) = delete;
    Owned &operator=(const Owned &) = delete;
    ~Owned() { delete dialog; }
    T *operator->() const { return dialog; }
};

constexpr Loc buttonTexts("MessageBox");

class JobDialog : public QDialog
{
    Q_OBJECT
public:
    JobDialog(Api &api, const Json &job, const QString &title, QWidget *parent)
        : QDialog(parent)
        , m_api(api)
        , m_job(job)
        , m_status(makeLabel())
        , m_error(makeLabel())
        , m_progress(new QProgressBar)
    {
        setWindowTitle(title);
        setMinimumWidth(480);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(m_status);
        layout->addWidget(m_progress);
        layout->addWidget(m_error);
        layout->addStretch();
        auto *buttons = new QDialogButtonBox;
        m_close = buttons->addButton(Loc("JobProgressDialog")("btnClose.Text"), QDialogButtonBox::RejectRole);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
        Theme::setTextColor(m_error, Theme::bad());
        showJob();
        spawn(follow());
    }
    /// The finished job, or nothing.
    Json jobResult() const { return isFinished(m_job) ? m_job : Json(); }

private:
    Task<> follow()
    {
        while (!isFinished(m_job)) {
            co_await delay(1000);
            try {
                m_job = co_await m_api.job(str(m_job, "id"));
                m_error->clear();
                showJob();
            } catch (const std::exception &e) {
                m_error->setText(describeError(e));
            }
        }
        if (succeeded(m_job))
            accept();
        else
            m_close->setText(Loc("JobProgressDialog")("Close.Label"));
    }

    void showJob()
    {
        QStringList lines{str(m_job, "description"), u"%1 (%2)"_s.arg(describe("JobStatus", str(m_job, "status")), describeJobProgress(m_job))};
        if (has(m_job, "stage"))
            lines << str(m_job, "stage");
        m_status->setText(lines.join(u'\n'));
        m_progress->setValue(int(num(m_job, "progress")));
        if (has(m_job, "error"))
            m_error->setText(str(m_job, "error"));
        m_error->setVisible(!m_error->text().isEmpty());
    }

    Api &m_api;
    Json m_job;
    QLabel *m_status;
    QLabel *m_error;
    QProgressBar *m_progress;
    QPushButton *m_close;
};

class TransferDialog : public QDialog
{
    Q_OBJECT
public:
    TransferDialog(const QString &title, const QString &message, QWidget *parent)
        : QDialog(parent)
        , m_message(message)
        , m_label(makeLabel(message))
        , m_progress(new QProgressBar)
    {
        setWindowTitle(title);
        setWindowModality(Qt::WindowModal);
        setMinimumWidth(440);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(m_label);
        layout->addWidget(m_progress);
        layout->addStretch();
        auto *buttons = new QDialogButtonBox;
        m_cancel = buttons->addButton(Loc("TransferProgressDialog")("btnCancel.Text"), QDialogButtonBox::RejectRole);
        connect(buttons, &QDialogButtonBox::rejected, this, &TransferDialog::reject);
        layout->addWidget(buttons);
        m_watch.start();
    }

    void reject() override
    {
        m_cancel->setEnabled(false);
        token.cancel();
    }

    void setProgress(int percent)
    {
        m_progress->setValue(percent);
        const double worked = double(m_watch.elapsed()) / 1000;
        if (percent < 1 || worked < 3)
            return;
        const qint64 left = qint64(worked * (100 - percent) / percent);
        m_label->setText(m_message + u'\n' + QString::number(percent) + "%, "_L1 + Loc("JobProgress").f("Left.Label", formatDuration(left)));
    }

    CancelToken token;

private:
    QString m_message;
    QLabel *m_label;
    QProgressBar *m_progress;
    QPushButton *m_cancel;
    QElapsedTimer m_watch;
};
}

QLabel *makeLabel(const QString &text, bool muted)
{
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    if (muted)
        Theme::setTextColor(label, Theme::muted());
    return label;
}

QString Dialogs::plain(QString text)
{
    return text.remove(u'&');
}

bool Dialogs::confirm(QWidget *parent, const QString &title, const QString &question)
{
    QMessageBox box(QMessageBox::Warning, title, question, QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    const QPushButton *yes = box.addButton(buttonTexts("Yes.Button"), QMessageBox::YesRole);
    QPushButton *no = box.addButton(buttonTexts("No.Button"), QMessageBox::NoRole);
    box.setDefaultButton(no);
    box.setEscapeButton(no);
    box.exec();
    return box.clickedButton() == yes;
}

static void showBox(QWidget *parent, QMessageBox::Icon icon, const QString &title, const QString &message)
{
    QMessageBox box(icon, title, message, QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    box.addButton(buttonTexts("OK.Button"), QMessageBox::AcceptRole);
    box.exec();
}

void Dialogs::error(QWidget *parent, const QString &title, const QString &message)
{
    showBox(parent, QMessageBox::Critical, title, message);
}

void Dialogs::information(QWidget *parent, const QString &title, const QString &message)
{
    showBox(parent, QMessageBox::Information, title, message);
}

void Dialogs::showText(QWidget *parent, const QString &title, const QString &text)
{
    static constexpr Loc loc("TextViewerDialog");
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(720, 520);
    auto *layout = new QVBoxLayout(&dialog);
    auto *view = new QPlainTextEdit(text);
    view->setReadOnly(true);
    view->setFont(Theme::mono());
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    layout->addWidget(view);
    auto *buttons = new QDialogButtonBox;
    QPushButton *copy = buttons->addButton(loc("btnCopy.Text"), QDialogButtonBox::ActionRole);
    copy->setIcon(Theme::icon(u"edit-copy"_s));
    QObject::connect(copy, &QPushButton::clicked, &dialog, [text] { QGuiApplication::clipboard()->setText(text); });
    buttons->addButton(loc("btnClose.Text"), QDialogButtonBox::RejectRole)->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

Task<Json> Dialogs::trackJob(QWidget *parent, Api &api, Json job, QString title)
{
    if (str(job, "id").isEmpty())
        co_return Json();
    const Owned dialog(new JobDialog(api, job, title, parent));
    Completion<> closed;
    QObject::connect(dialog.dialog.data(), &QDialog::finished, dialog.dialog.data(), [closed] { closed.complete(); });
    dialog->open();
    co_await closed;
    co_return dialog.dialog ? dialog->jobResult() : Json();
}

Task<Json> Dialogs::transfer(QWidget *parent, QString title, QString message, TransferWork work)
{
    const Owned dialog(new TransferDialog(title, message, parent));
    dialog->show();
    const auto progress = [shown = dialog.dialog](int percent) {
        if (shown)
            shown->setProgress(percent);
    };
    co_return co_await work(progress, dialog->token);
}

QString Dialogs::fileFilter(const QString &filter)
{
    const QStringList parts = filter.split(u'|');
    QStringList filters;
    for (qsizetype i = 0; i + 1 < parts.size(); i += 2) {
        // Names on Linux are case sensitive, those that come from Windows often are in capitals.
        QStringList patterns;
        const QStringList given = parts.at(i + 1).split(u';');
        for (const QString &pattern : given) {
            const QString one = pattern.trimmed() == "*.*"_L1 ? u"*"_s : pattern.trimmed();
            patterns << one;
            if (one.toUpper() != one)
                patterns << one.toUpper();
        }
        QString name = parts.at(i);
        if (const qsizetype bracket = name.indexOf(" (*"_L1); bracket > 0)
            name.truncate(bracket);
        filters << name + " ("_L1 + patterns.join(u' ') + u')';
    }
    return filters.join(";;"_L1);
}

AsyncDialog::AsyncDialog(const QString &title, QWidget *parent)
    : QDialog(parent)
    , m_body(new QVBoxLayout)
    , m_messages(new MessageBar(this))
    , m_buttons(new QDialogButtonBox)
    , m_progress(new QProgressBar)
{
    setWindowTitle(title);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(m_body, 1);
    layout->addWidget(m_messages);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    m_progress->setMaximumHeight(4);
    QSizePolicy policy = m_progress->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    m_progress->setSizePolicy(policy);
    m_progress->hide();
    layout->addWidget(m_progress);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &AsyncDialog::reject);
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        runAction([this]() -> Task<> {
            co_await locked([this] { return submit(); });
            accept();
        });
    });
}

void AsyncDialog::setSubmitButton(const QString &text, const QString &icon)
{
    QPushButton *ok = m_buttons->addButton(Dialogs::plain(text), QDialogButtonBox::AcceptRole);
    ok->setIcon(Theme::icon(icon.isEmpty() ? u"dialog-ok-apply dialog-ok"_s : icon));
    ok->setDefault(true);
    m_buttons->addButton(buttonTexts("Cancel.Button"), QDialogButtonBox::RejectRole)->setIcon(Theme::icon(u"dialog-cancel"_s));
}

Task<> AsyncDialog::submit()
{
    co_return;
}

void AsyncDialog::setBusy(bool busy)
{
    const QList<QAbstractButton *> all = m_buttons->buttons();
    for (QAbstractButton *button : all) {
        if (m_buttons->buttonRole(button) != QDialogButtonBox::RejectRole)
            button->setEnabled(!busy);
    }
}

void AsyncDialog::runAction(std::function<Task<>()> action)
{
    spawn([](AsyncDialog &self, std::function<Task<>()> work) -> Task<> { co_await self.attempt(std::move(work)); }(*this, std::move(action)));
}

Task<bool> AsyncDialog::attempt(std::function<Task<>()> action)
{
    struct Waiting {
        QPointer<AsyncDialog> dialog;
        explicit Waiting(AsyncDialog *d)
            : dialog(d)
        {
            if (++dialog->m_busy == 1) {
                dialog->m_progress->show();
                dialog->setBusy(true);
            }
        }
        ~Waiting()
        {
            if (dialog && --dialog->m_busy == 0) {
                dialog->m_progress->hide();
                dialog->setBusy(false);
            }
        }
    };
    m_messages->clear();
    QString problem;
    try {
        const Waiting waiting(this);
        co_await action();
        co_return true;
    } catch (const Cancelled &) {
        problem = Loc("SdsPage")("Cancelled.Message");
    } catch (const std::exception &e) {
        problem = describeError(e);
    }
    m_messages->showMessage(problem, MessageBar::Error);
    co_return false;
}

Task<> AsyncDialog::locked(std::function<Task<>()> action)
{
    struct Lock {
        QPointer<AsyncDialog> dialog;
        explicit Lock(AsyncDialog *d)
            : dialog(d)
        {
            ++dialog->m_locked;
        }
        ~Lock()
        {
            if (dialog)
                --dialog->m_locked;
        }
    };
    const Lock lock(this);
    co_await action();
}

void AsyncDialog::reject()
{
    if (m_locked == 0)
        QDialog::reject();
}

WizardDialog::WizardDialog(const QString &title, const QString &icon, QWidget *parent)
    : AsyncDialog(title, parent)
    , m_pages(new QStackedWidget)
    , m_title(new QLabel)
    , m_subtitle(makeLabel({}, true))
{
    resize(760, 560);
    m_title->setFont(Theme::scaled(1.3));
    m_title->setTextFormat(Qt::PlainText);
    auto *header = new QHBoxLayout;
    auto *texts = new QVBoxLayout;
    texts->addWidget(m_title);
    texts->addWidget(m_subtitle);
    header->addLayout(texts, 1);
    auto *picture = new QLabel;
    picture->setPixmap(Theme::icon(icon).pixmap(48));
    header->addWidget(picture, 0, Qt::AlignTop);
    body()->addLayout(header);
    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    body()->addWidget(line);
    body()->addWidget(m_pages, 1);

    m_back = buttons()->addButton(Loc("LinuxShell")("Back.Label"), QDialogButtonBox::ActionRole);
    m_back->setIcon(Theme::icon(u"go-previous"_s));
    m_next = buttons()->addButton(QString(), QDialogButtonBox::ActionRole);
    m_next->setObjectName(u"next"_s);
    m_next->setDefault(true);
    m_cancel = buttons()->addButton(buttonTexts("Cancel.Button"), QDialogButtonBox::RejectRole);
    m_cancel->setIcon(Theme::icon(u"dialog-cancel"_s));
    // Enter goes on, also while Next was disabled for a moment.
    m_back->setAutoDefault(false);
    m_cancel->setAutoDefault(false);
    connect(m_back, &QPushButton::clicked, this, [this] {
        messages()->clear();
        showPage(previousPage(currentPage()));
    });
    connect(m_next, &QPushButton::clicked, this, [this] {
        runAction([this]() -> Task<> {
            int page = -1;
            co_await locked([this, &page]() -> Task<> { page = co_await leave(currentPage()); });
            if (page >= 0)
                showPage(page);
            else
                accept();
        });
    });
}

QVBoxLayout *WizardDialog::addPage(const QString &title, const QString &subtitle)
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 6, 0, 0);
    m_headers.append({title, subtitle});
    m_pages->addWidget(page);
    return layout;
}

int WizardDialog::currentPage() const
{
    return m_pages->currentIndex();
}

void WizardDialog::showPage(int index)
{
    m_pages->setCurrentIndex(index);
    m_title->setText(m_headers.at(index).title);
    m_subtitle->setText(m_headers.at(index).subtitle);
    m_subtitle->setVisible(!m_headers.at(index).subtitle.isEmpty());
    m_nextEnabled = true;
    entered(index);
    updateButtons();
}

void WizardDialog::setNextEnabled(bool enabled)
{
    m_nextEnabled = enabled;
    updateButtons();
}

void WizardDialog::updateButtons()
{
    const QString text = nextText(currentPage());
    m_next->setText(text.isEmpty() ? Loc("LinuxShell")("Next.Label") : Dialogs::plain(text));
    m_next->setIcon(Theme::icon(text.isEmpty() ? u"go-next"_s : u"dialog-ok-apply"_s));
    m_next->setVisible(!m_finished && !m_stop);
    m_next->setEnabled(m_nextEnabled && !isBusy());
    m_back->setVisible(!m_finished && !m_stop);
    m_back->setEnabled(!isBusy() && previousPage(currentPage()) >= 0);
    m_cancel->setEnabled(!m_stop || !m_stopping);
    if (m_stop) {
        m_cancel->setText(m_stopText);
    } else if (m_finished) {
        m_cancel->setText(Dialogs::plain(Loc("TextViewerDialog")("btnClose.Text")));
        m_cancel->setIcon(Theme::icon(u"dialog-close window-close"_s));
    }
    if (m_finished)
        m_cancel->setDefault(true);
    else if (m_next->isEnabled())
        m_next->setDefault(true); // Qt takes it from a button that is disabled
    const QList<QPushButton *> others = m_pages->findChildren<QPushButton *>();
    for (QPushButton *button : others)
        button->setAutoDefault(false); // so that it does not take it when it gets the focus
}

void WizardDialog::setBusy(bool)
{
    m_pages->setEnabled(!isBusy());
    updateButtons();
}

void WizardDialog::setFinished()
{
    m_finished = true;
    updateButtons();
}

void WizardDialog::beginWork(const QString &stopText, std::function<void()> stop)
{
    m_stopText = Dialogs::plain(stopText);
    m_stop = std::move(stop);
    m_stopping = false;
    updateButtons();
}

void WizardDialog::endWork()
{
    m_stop = nullptr;
    updateButtons();
}

void WizardDialog::setStopping()
{
    m_stopping = true;
    updateButtons();
}

void WizardDialog::reject()
{
    if (!m_stop)
        AsyncDialog::reject();
    else if (!m_stopping)
        std::function<void()>{m_stop}(); // it may end the work
}

#include "dialogs.moc"
