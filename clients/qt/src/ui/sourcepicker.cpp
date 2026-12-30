#include "sourcepicker.h"

#include "core/format.h"
#include "dialogs.h"
#include "filedrop.h"
#include "theme.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("SourcePicker");
}

SourcePicker::SourcePicker(Api &api, const QString &filter, const QString &serverPlaceholder, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
    , m_filter(filter)
    , m_serverLabel(new QLabel(loc("lblServer.Text")))
    , m_localLabel(new QLabel(loc("lblLocal.Text")))
    , m_serverPath(new QLineEdit)
    , m_localFile(new QLineEdit)
    , m_status(makeLabel({}, true))
{
    auto *layout = new QGridLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_serverLabel, 0, 0, 1, 2);
    layout->addWidget(m_serverPath, 1, 0, 1, 2);
    layout->addWidget(m_localLabel, 2, 0, 1, 2);
    layout->addWidget(m_localFile, 3, 0);
    auto *browse = new QPushButton(Theme::icon(u"document-open"_s), Dialogs::plain(loc("btnBrowse.Text")));
    layout->addWidget(browse, 3, 1);
    layout->addWidget(m_status, 4, 0, 1, 2);
    m_status->hide();
    m_serverLabel->setBuddy(m_serverPath);
    m_localLabel->setBuddy(m_localFile);
    m_serverPath->setPlaceholderText(serverPlaceholder);
    m_localFile->setPlaceholderText(loc("BrowseDropFileHere.Message"));

    connect(browse, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, Dialogs::plain(loc("btnBrowse.Text")), QFileInfo(localFile()).path(), Dialogs::fileFilter(m_filter));
        if (!file.isEmpty())
            m_localFile->setText(file);
    });
    connect(m_serverPath, &QLineEdit::textChanged, this, &SourcePicker::changed);
    connect(m_localFile, &QLineEdit::textChanged, this, &SourcePicker::changed);

    QStringList extensions;
    const QStringList patterns = filter.section(u'|', 1, 1).split(u';');
    for (const QString &pattern : patterns)
        extensions << pattern.trimmed().mid(1);
    // The whole dialog takes the file, not only the narrow field. It has no window before it is shown.
    QTimer::singleShot(0, this, [this, extensions] {
        acceptFileDrops(window(), extensions, [this](const QString &file) { setLocalFile(file); }, [this] { return isVisible() && isEnabled(); });
        m_localFile->setAcceptDrops(false);
        m_serverPath->setAcceptDrops(false);
    });
}

void SourcePicker::setServerCaption(const QString &text)
{
    m_serverLabel->setText(text);
}

void SourcePicker::setLocalCaption(const QString &text)
{
    m_localLabel->setText(text);
}

void SourcePicker::setServerPathAllowed(bool allowed)
{
    m_serverLabel->setVisible(allowed);
    m_serverPath->setVisible(allowed);
}

QString SourcePicker::localFile() const
{
    return m_localFile->text().trimmed();
}

void SourcePicker::setLocalFile(const QString &file)
{
    m_localFile->setText(file);
}

QString SourcePicker::serverPath() const
{
    return m_serverPath->isHidden() ? QString() : m_serverPath->text().trimmed();
}

Task<Source> SourcePicker::resolve()
{
    const QString local = localFile();
    if (!local.isEmpty()) {
        const QFileInfo info(local);
        if (!info.isFile())
            throw AppError(loc.f("LocalFileDoesNotExist.Message", local));
        if (local != m_uploadedFile) {
            const Json result = co_await Dialogs::transfer(window(), loc("Uploading.Label"), loc.f("SendingServer.Message", info.fileName(), formatBytes(info.size())),
                                                           [this, local](std::function<void(int)> progress, CancelToken token) { return m_api.upload(local, progress, token); });
            m_uploadId = str(result, "uploadId");
            m_uploadedFile = local;
            m_status->setText(loc.f("Uploaded.Label", info.fileName()));
            m_status->show();
        }
        co_return Source{{}, m_uploadId};
    }
    if (m_serverPath->isHidden())
        throw AppError(loc("ChooseFileComputer.Message"));
    if (serverPath().isEmpty())
        throw AppError(loc("EnterPathServerChooseFile.Message"));
    co_return Source{serverPath(), {}};
}
