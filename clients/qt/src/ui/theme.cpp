#include "theme.h"

#include <QApplication>
#include <QFile>
#include <QStandardPaths>
#include <QStyle>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIconEngine>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QStyleHints>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <cstdlib>
#include <utility>

using namespace Qt::StringLiterals;

namespace
{
/// The colors of Breeze, for desktops whose Qt plugin cannot switch between light and dark.
QPalette breezePalette(bool dark, const QColor &accent)
{
    const auto pick = [dark](QRgb light, QRgb darkColor) { return QColor(dark ? darkColor : light); };
    QPalette palette(pick(0xfffcfcfc, 0xff292c30), pick(0xffeff0f1, 0xff202326));
    const QColor text = pick(0xff232629, 0xfffcfcfc);
    const QColor faint = pick(0xff707d8a, 0xffa1a9b1);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Base, pick(0xffffffff, 0xff141618));
    palette.setColor(QPalette::AlternateBase, pick(0xfff7f7f7, 0xff1d1f22));
    palette.setColor(QPalette::ToolTipBase, pick(0xfff7f7f7, 0xff292c30));
    palette.setColor(QPalette::PlaceholderText, faint);
    palette.setColor(QPalette::Highlight, accent);
    palette.setColor(QPalette::Accent, accent);
    palette.setColor(QPalette::HighlightedText, accent.lightness() < 170 ? Qt::white : Qt::black);
    palette.setColor(QPalette::Link, pick(0xff2980b9, 0xff1d99f3));
    palette.setColor(QPalette::LinkVisited, QColor(0xff9b59b6));
    for (const QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        palette.setColor(QPalette::Disabled, role, pick(0xffa0a4a8, 0xff6e7175));
    return palette;
}

/// The style of Breeze reads the colors of menu bars and toolbars from this file, as KColorSchemeManager does.
constexpr const char *SchemeProperty = "KDE_COLOR_SCHEME_PATH";
bool ownScheme = false;

/// `theme`, or the variant of it for the colors in use when it has one.
QString iconThemeFor(const QString &theme, bool dark)
{
    const QString plain = theme.endsWith("-dark"_L1) ? theme.chopped(5) : theme;
    const QString wanted = dark ? plain + "-dark"_L1 : plain;
    const QStringList paths = QIcon::themeSearchPaths();
    const bool exists = std::any_of(paths.begin(), paths.end(), [&wanted](const QString &path) { return QFile::exists(path + u'/' + wanted + "/index.theme"_L1); });
    return exists ? wanted : theme;
}
}

void Theme::matchIcons()
{
    static bool chosen = false;
    if (const QString fallback = iconThemeFor(QIcon::fallbackThemeName(), isDark()); fallback != QIcon::fallbackThemeName())
        QIcon::setFallbackThemeName(fallback);
    if (chosen || ownScheme) {
        QIcon::setThemeName({}); // the one of the desktop
        chosen = false;
    }
    if (const QString theme = iconThemeFor(QIcon::themeName(), isDark()); ownScheme && theme != QIcon::themeName()) {
        QIcon::setThemeName(theme);
        chosen = true;
    }
}

void Theme::applyColorMode(const QString &mode)
{
    QStyleHints *hints = QGuiApplication::styleHints();
    if (std::exchange(ownScheme, false))
        qApp->setProperty(SchemeProperty, QVariant());
    QApplication::setPalette(QPalette());
    if (mode != "Light"_L1 && mode != "Dark"_L1) {
        hints->unsetColorScheme();
        matchIcons();
        return;
    }
    const bool dark = mode == "Dark"_L1;
    hints->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    // The Qt plugin of Plasma does all of it; others do only a part of it, or nothing.
    const bool breeze = QApplication::style()->name().compare("breeze"_L1, Qt::CaseInsensitive) == 0;
    if (isDark() != dark || (breeze && qApp->property(SchemeProperty).toString().isEmpty())) {
        ownScheme = true;
        const QString scheme = QStandardPaths::locate(QStandardPaths::GenericDataLocation, dark ? u"color-schemes/BreezeDark.colors"_s : u"color-schemes/BreezeLight.colors"_s);
        qApp->setProperty(SchemeProperty, scheme);
        QApplication::setPalette(breezePalette(dark, QApplication::palette().color(QPalette::Highlight)));
    }
    matchIcons();
}

bool Theme::isDark()
{
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

QColor Theme::good()
{
    return isDark() ? QColor(108, 203, 95) : QColor(16, 124, 16);
}

QColor Theme::warn()
{
    return isDark() ? QColor(252, 185, 0) : QColor(157, 93, 0);
}

QColor Theme::bad()
{
    return isDark() ? QColor(255, 110, 100) : QColor(196, 43, 28);
}

QColor Theme::muted()
{
    const QPalette palette = QApplication::palette();
    QColor color = palette.color(QPalette::WindowText);
    color.setAlphaF(0.65f);
    return color;
}

QColor Theme::tint(const QColor &color, qreal amount)
{
    const QColor base = QApplication::palette().color(QPalette::Window);
    const auto mix = [amount](int from, int to) { return int(from + (to - from) * amount); };
    return QColor(mix(base.red(), color.red()), mix(base.green(), color.green()), mix(base.blue(), color.blue()));
}

namespace
{
constexpr const char *ToneProperty = "sdsTextTone";
constexpr const char *RoleProperty = "sdsTextRole";

QList<QColor> tones()
{
    return {Theme::good(), Theme::warn(), Theme::bad(), Theme::muted()};
}

void paintText(QWidget *widget, const QColor &color, QPalette::ColorRole role)
{
    QPalette palette;
    if (color.isValid())
        palette.setColor(role, color);
    if (role == QPalette::Text)
        palette.setColor(QPalette::Base, Qt::transparent); // read-only fields
    widget->setPalette(palette);
}

/// Colors the texts again after the colors of the program changed.
class ToneKeeper : public QObject
{
public:
    using QObject::QObject;
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == qApp && event->type() == QEvent::ApplicationPaletteChange && !m_isWaiting) {
            m_isWaiting = true;
            QTimer::singleShot(0, this, [this] {
                m_isWaiting = false;
                const QList<QColor> colors = tones();
                const QWidgetList widgets = QApplication::allWidgets();
                for (QWidget *widget : widgets) {
                    if (widget->metaObject()->indexOfMethod("updateColors()") >= 0)
                        QMetaObject::invokeMethod(widget, "updateColors");
                    if (const QVariant tone = widget->property(ToneProperty); tone.isValid())
                        paintText(widget, colors.at(tone.toInt()), QPalette::ColorRole(widget->property(RoleProperty).toInt()));
                }
            });
        }
        return false;
    }

private:
    bool m_isWaiting = false;
};
}

void Theme::setTextColor(QWidget *widget, const QColor &color, QPalette::ColorRole role)
{
    static ToneKeeper *keeper = nullptr;
    if (!keeper) {
        keeper = new ToneKeeper(qApp);
        qApp->installEventFilter(keeper);
    }
    const qsizetype tone = tones().indexOf(color);
    widget->setProperty(ToneProperty, tone < 0 ? QVariant() : QVariant(int(tone)));
    widget->setProperty(RoleProperty, int(role));
    paintText(widget, color, role);
}

QFont Theme::mono()
{
    return QFontDatabase::systemFont(QFontDatabase::FixedFont);
}

QFont Theme::scaled(qreal factor, bool bold)
{
    QFont font = QApplication::font();
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() * factor);
    else
        font.setPixelSize(int(font.pixelSize() * factor));
    font.setBold(bold);
    return font;
}

namespace
{
/// An icon of the theme whose drawing in the dark text color of Breeze takes the text color in use.
/// The icons library of KDE does this in its programs, but not everywhere.
class ThemeIconEngine : public QIconEngine
{
public:
    explicit ThemeIconEngine(const QString &name)
        : m_name(name)
        , m_icon(QIcon::fromTheme(name))
    {
    }
    QIconEngine *clone() const override { return new ThemeIconEngine(*this); }
    QString key() const override { return u"SdsThemeIconEngine"_s; }
    QString iconName() override { return m_name; }
    bool isNull() override { return m_icon.isNull(); }
    QSize actualSize(const QSize &size, QIcon::Mode mode, QIcon::State state) override { return m_icon.actualSize(size, mode, state); }
    QList<QSize> availableSizes(QIcon::Mode mode, QIcon::State state) override { return m_icon.availableSizes(mode, state); }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        const QPixmap pixmap = scaledPixmap(rect.size() * painter->device()->devicePixelRatio(), mode, state, painter->device()->devicePixelRatio());
        const QSize size = pixmap.deviceIndependentSize().toSize();
        painter->drawPixmap(QStyle::alignedRect(painter->layoutDirection(), Qt::AlignCenter, size, rect), pixmap);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        const QPalette palette = QApplication::palette();
        const QColor color = palette.color(mode == QIcon::Selected ? QPalette::HighlightedText : QPalette::WindowText);
        // `size` is in pixels of the device, and QIcon wants the size without its scale.
        const QSize logical = (QSizeF(size) / scale).toSize();
        if (mode != QIcon::Selected && !Theme::isDark())
            return m_icon.pixmap(logical, scale, mode, state);
        QImage image = m_icon.pixmap(logical, scale, QIcon::Normal, state).toImage().convertToFormat(QImage::Format_ARGB32);
        bool changed = false;
        for (int y = 0; y < image.height(); ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const QRgb pixel = line[x];
                if (qAlpha(pixel) == 0 || !takesTextColor(pixel, mode == QIcon::Selected))
                    continue;
                line[x] = qRgba(color.red(), color.green(), color.blue(), qAlpha(pixel));
                changed = true;
            }
        }
        if (!changed)
            return m_icon.pixmap(logical, scale, mode, state);
        QPixmap result = QPixmap::fromImage(image);
        if (mode == QIcon::Disabled) {
            QPixmap faint(result.size());
            faint.setDevicePixelRatio(result.devicePixelRatio());
            faint.fill(Qt::transparent);
            QPainter painter(&faint);
            painter.setOpacity(0.4);
            painter.drawPixmap(0, 0, result);
            painter.end();
            return faint;
        }
        return result;
    }

private:
    static bool takesTextColor(QRgb pixel, bool selected)
    {
        // The dark colors of Breeze, and its blue, which is lost on a selection.
        static constexpr QRgb Colors[]{0xff232629, 0xff31363b, 0xff2980b9, 0xff3daee9};
        // Rounding makes the color of faint pixels less exact.
        const int tolerance = qAlpha(pixel) < 64 ? 40 : 12;
        const auto isNear = [pixel, tolerance](QRgb color) {
            return std::abs(qRed(pixel) - qRed(color)) <= tolerance && std::abs(qGreen(pixel) - qGreen(color)) <= tolerance && std::abs(qBlue(pixel) - qBlue(color)) <= tolerance;
        };
        return std::any_of(std::begin(Colors), std::begin(Colors) + (selected ? 4 : 2), isNear);
    }

    QString m_name;
    QIcon m_icon;
};
}

QIcon Theme::icon(const QString &names)
{
    const QStringList list = names.split(u' ');
    for (const QString &name : list) {
        if (QIcon::hasThemeIcon(name))
            return QIcon(new ThemeIconEngine(name));
    }
    return {};
}
