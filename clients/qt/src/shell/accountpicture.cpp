#include "accountpicture.h"

#include "core/error.h"
#include "core/localizer.h"
#include "ui/dialogs.h"
#include "ui/theme.h"

#include <QCheckBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSlider>
#include <QStandardPaths>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("AccountPictureDialog");
constexpr int SavedSize = 256;

QString filePath(const QString &account)
{
    const QByteArray name = QCryptographicHash::hash(account.toLower().toUtf8(), QCryptographicHash::Sha256).toHex().first(32);
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/sdsman-qt/pictures/"_L1 + QString::fromLatin1(name) + ".png"_L1;
}

QString initials(const QString &account)
{
    const QString name = account.section(u'\\', -1).section(u'@', 0, 0);
    QString result;
    const QStringList words = name.split(QRegularExpression(u"[\\s._-]+"_s), Qt::SkipEmptyParts);
    for (const QString &word : words)
        result += word.at(0).toUpper();
    return result.size() > 2 ? QString(result.front()) + result.back() : result;
}

/// Shows a square part of a picture, which can be moved and zoomed.
class CropView : public QWidget
{
public:
    explicit CropView(const QImage &image)
    {
        setFixedSize(300, 300);
        setCursor(Qt::OpenHandCursor);
        setAccessibleName(loc("picCrop.AccessibleName"));
        setFocusPolicy(Qt::StrongFocus);
        setImage(image);
    }
    std::function<void(int)> zoomBy;

    void setImage(const QImage &image)
    {
        m_image = image;
        m_center = QRectF(image.rect()).center();
        setZoom(m_zoom);
    }
    void setZoom(qreal zoom)
    {
        m_zoom = zoom;
        move({});
    }
    QImage result() const
    {
        QImage target(SavedSize, SavedSize, QImage::Format_ARGB32_Premultiplied);
        target.fill(Qt::transparent);
        QPainter painter(&target);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(target.rect()), m_image, part());
        return target;
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        painter.drawImage(QRectF(rect()), m_image, part());
        // Only the circle will be seen.
        QPainterPath outside;
        outside.addRect(rect());
        outside.addEllipse(rect());
        painter.fillPath(outside, QColor(0, 0, 0, 130));
        if (hasFocus())
            painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
        else
            painter.setPen(QPen(Qt::white, 1));
        painter.drawEllipse(QRectF(rect()).adjusted(1, 1, -1, -1));
    }
    void mousePressEvent(QMouseEvent *event) override { m_last = event->position(); }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!(event->buttons() & Qt::LeftButton))
            return;
        move(m_last - event->position());
        m_last = event->position();
    }
    void wheelEvent(QWheelEvent *event) override { zoomBy(event->angleDelta().y() / 12); }
    void keyPressEvent(QKeyEvent *event) override
    {
        switch (event->key()) {
        case Qt::Key_Left: move({-10, 0}); break;
        case Qt::Key_Right: move({10, 0}); break;
        case Qt::Key_Up: move({0, -10}); break;
        case Qt::Key_Down: move({0, 10}); break;
        default: QWidget::keyPressEvent(event);
        }
    }

private:
    qreal side() const { return std::min(m_image.width(), m_image.height()) / m_zoom; }
    QRectF part() const { return {m_center.x() - side() / 2, m_center.y() - side() / 2, side(), side()}; }
    void move(const QPointF &pixels)
    {
        m_center += pixels * side() / width();
        m_center.setX(std::clamp(m_center.x(), side() / 2, std::max(side() / 2, m_image.width() - side() / 2)));
        m_center.setY(std::clamp(m_center.y(), side() / 2, std::max(side() / 2, m_image.height() - side() / 2)));
        update();
    }

    QImage m_image;
    QPointF m_center;
    QPointF m_last;
    qreal m_zoom = 1;
};

QImage read(const QString &file, bool upright, bool *canTurn)
{
    QImageReader reader(file);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(upright);
    *canTurn = reader.transformation() != QImageIOHandler::TransformationNone;
    // Photos are large; more than this is never seen.
    if (const QSize size = reader.size(); size.width() > 2000 || size.height() > 2000)
        reader.setScaledSize(size.scaled(2000, 2000, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull())
        throw AppError(Loc("AccountPictureStore")("FileNotPictureProgramCan.Message"));
    return image;
}
}

QPixmap AccountPicture::round(const QString &account, int size, qreal devicePixelRatio)
{
    QPixmap pixmap(QSize(size, size) * devicePixelRatio);
    pixmap.setDevicePixelRatio(devicePixelRatio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRectF area(0, 0, size, size);
    QPainterPath circle;
    circle.addEllipse(area);
    painter.setClipPath(circle);
    const QImage image(filePath(account));
    if (!image.isNull()) {
        painter.drawImage(area, image);
        return pixmap;
    }
    const QPalette palette = QGuiApplication::palette();
    painter.fillRect(area, palette.color(QPalette::Highlight));
    painter.setPen(palette.color(QPalette::HighlightedText));
    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(8, int(size * 0.42)));
    font.setBold(true);
    painter.setFont(font);
    painter.drawText(area, Qt::AlignCenter, initials(account));
    return pixmap;
}

bool AccountPicture::exists(const QString &account)
{
    return QFile::exists(filePath(account));
}

void AccountPicture::remove(const QString &account)
{
    QFile::remove(filePath(account));
}

bool AccountPicture::choose(QWidget *parent, const QString &account)
{
    const QString file = QFileDialog::getOpenFileName(parent, Loc("MainForm").f("ChoosePicture.Label", account), QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                                      Dialogs::fileFilter(Loc("AccountPictureStore")("PicturesPngJpgJpegBmp.Message")));
    if (file.isEmpty())
        return false;
    bool canTurn = false;
    const QImage image = read(file, true, &canTurn);

    QDialog dialog(parent);
    dialog.setWindowTitle(loc("Form.Text"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(makeLabel(loc("lblLead.Text")));
    auto *view = new CropView(image);
    layout->addWidget(view, 0, Qt::AlignHCenter);
    auto *row = new QHBoxLayout;
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(100, 500);
    slider->setPageStep(25);
    auto *label = new QLabel(loc("lblZoom.Text"));
    label->setBuddy(slider);
    row->addWidget(label);
    row->addWidget(slider, 1);
    layout->addLayout(row);
    QObject::connect(slider, &QSlider::valueChanged, view, [view](int value) { view->setZoom(value / 100.0); });
    view->zoomBy = [slider](int step) { slider->setValue(slider->value() + step); };
    if (canTurn) {
        auto *upright = new QCheckBox(loc("chkUpright.Text"));
        upright->setChecked(true);
        layout->addWidget(upright);
        QObject::connect(upright, &QCheckBox::toggled, view, [view, file](bool on) {
            bool ignored = false;
            view->setImage(read(file, on, &ignored));
        });
    }
    auto *buttons = new QDialogButtonBox;
    QPushButton *ok = buttons->addButton(Dialogs::plain(loc("btnOk.Text")), QDialogButtonBox::AcceptRole);
    ok->setIcon(Theme::icon(u"dialog-ok-apply"_s));
    ok->setDefault(true);
    buttons->addButton(Dialogs::plain(loc("btnCancel.Text")), QDialogButtonBox::RejectRole)->setIcon(Theme::icon(u"dialog-cancel"_s));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return false;

    const QString path = filePath(account);
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile target(path);
    if (!target.open(QIODevice::WriteOnly) || !view->result().save(&target, "PNG") || !target.commit())
        throw AppError(target.errorString());
    return true;
}
