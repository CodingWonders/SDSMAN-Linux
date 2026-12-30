#include "filedrop.h"

#include <QDropEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QTimer>
#include <QUrl>
#include <QWidget>

namespace
{
class DropFilter : public QObject
{
public:
    DropFilter(QWidget *target, const QStringList &extensions, std::function<void(const QString &)> dropped, std::function<bool()> canDrop)
        : QObject(target)
        , m_extensions(extensions)
        , m_dropped(std::move(dropped))
        , m_canDrop(std::move(canDrop))
    {
        target->setAcceptDrops(true);
        target->installEventFilter(this);
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove && event->type() != QEvent::Drop)
            return false;
        auto *drop = static_cast<QDropEvent *>(event);
        const QString file = fileOf(drop->mimeData());
        if (file.isEmpty() || (m_canDrop && !m_canDrop())) {
            drop->ignore();
            return event->type() == QEvent::Drop;
        }
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        // The program the file comes from waits until the drop is over, so a dialog must not open in it.
        if (event->type() == QEvent::Drop)
            QTimer::singleShot(0, this, [this, file] { m_dropped(file); });
        return true;
    }

private:
    QString fileOf(const QMimeData *data) const
    {
        const QList<QUrl> urls = data->urls();
        if (urls.size() != 1 || !urls.first().isLocalFile())
            return {};
        const QFileInfo info(urls.first().toLocalFile());
        return info.isFile() && m_extensions.contains(QLatin1Char('.') + info.suffix(), Qt::CaseInsensitive) ? info.filePath() : QString();
    }

    QStringList m_extensions;
    std::function<void(const QString &)> m_dropped;
    std::function<bool()> m_canDrop;
};
}

void acceptFileDrops(QWidget *target, const QStringList &extensions, std::function<void(const QString &)> dropped, std::function<bool()> canDrop)
{
    new DropFilter(target, extensions, std::move(dropped), std::move(canDrop));
}
