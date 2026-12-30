#include "messagebar.h"

#include "theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QStyle>
#include <QTimer>
#include <QToolButton>

using namespace Qt::StringLiterals;

MessageBar::MessageBar(QWidget *parent)
    : QFrame(parent)
    , m_icon(new QLabel(this))
    , m_label(new QLabel(this))
    , m_timer(new QTimer(this))
{
    setObjectName(u"messageBar"_s);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 6, 4, 6);
    layout->addWidget(m_icon, 0, Qt::AlignTop);
    layout->addWidget(m_label, 1);
    auto *close = new QToolButton(this);
    close->setAutoRaise(true);
    close->setIcon(Theme::icon(u"dialog-close window-close"_s));
    if (close->icon().isNull())
        close->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
    layout->addWidget(close, 0, Qt::AlignTop);
    connect(close, &QToolButton::clicked, this, &MessageBar::clear);

    m_label->setWordWrap(true);
    m_label->setTextFormat(Qt::PlainText);
    m_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_timer->setSingleShot(true);
    m_timer->setInterval(6000);
    connect(m_timer, &QTimer::timeout, this, &MessageBar::clear);
    hide();
}

void MessageBar::showMessage(const QString &text, Kind kind)
{
    if (text.isEmpty()) {
        clear();
        return;
    }
    m_kind = kind;
    m_label->setText(text);
    static const char *const icons[] = {"dialog-information", "dialog-ok-apply dialog-positive", "dialog-warning", "dialog-error"};
    m_icon->setPixmap(Theme::icon(QLatin1String(icons[kind])).pixmap(16));
    updateColors();
    show();
    if (kind == Info || kind == Good)
        m_timer->start();
    else
        m_timer->stop();
}

void MessageBar::clear()
{
    m_timer->stop();
    m_label->clear();
    hide();
}

QString MessageBar::text() const
{
    return m_label->text();
}

void MessageBar::updateColors()
{
    if (m_label->text().isEmpty())
        return;
    const QColor color = m_kind == Good ? Theme::good() : m_kind == Warning ? Theme::warn() : m_kind == Error ? Theme::bad() : palette().color(QPalette::Highlight);
    // Setting a style sheet changes the palette as well, so the same one is not set again.
    const QString style = u"#messageBar { background: %1; border: 1px solid %2; border-radius: 4px; }"_s.arg(Theme::tint(color, 0.15).name(), color.name());
    if (style != styleSheet())
        setStyleSheet(style);
}

void MessageBar::changeEvent(QEvent *event)
{
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && !m_label->text().isEmpty())
        QTimer::singleShot(0, this, &MessageBar::updateColors);
}
