#pragma once

#include "ShellPicture.h"

#include <ThemeStore.h>

#include <QBrush>
#include <QColor>
#include <QEvent>
#include <QObject>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QQuickWidget>
#include <QRectF>
#include <QString>
#include <QTransform>
#include <QWidget>

#include <functional>

// The current theme's colours and sizes for the shell's widget chrome (QSS,
// QPalette, clear colours), which no QML binding reaches. Logos::ThemeStore
// resolves them exactly as it does Theme.palette, Theme.spacing and Theme.size.
namespace ThemeColours {

inline QColor color(const char* token)
{
    return Logos::ThemeStore::instance()->color(QLatin1String(token));
}

// A Theme size, as QML spells it: "spacing.small", "size.iconXSmall".
inline int metric(const char* token)
{
    return Logos::ThemeStore::metric(QLatin1String(token));
}

// `token` as a QSS colour, its alpha scaled by `alpha`.
inline QString css(const char* token, qreal alpha = 1.0)
{
    const QColor c = color(token);
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(c.red()).arg(c.green()).arg(c.blue())
        .arg(c.alphaF() * alpha, 0, 'f', 3);
}

// Runs `apply` now and on every palette change, until `context` is destroyed.
inline void bind(QObject* context, const std::function<void()>& apply)
{
    apply();
    QObject::connect(Logos::ThemeStore::instance(), &Logos::ThemeStore::paletteChanged,
                     context, apply);
}

inline void clearToBackground(QQuickWidget* widget)
{
    bind(widget, [widget] { widget->setClearColor(color("background")); });
}

// The theme's background at `widget`'s place in its window, laid over the
// whole window as the QML views draw it (LogosSurface's `picture`): its picture,
// covering the window and centred as Image.PreserveAspectCrop is, else its
// gradient, else the flat colour.
inline QBrush background(const QWidget* widget)
{
    const QWidget* window = widget->window();
    const ShellPicture* picture = ShellPicture::current();
    if (picture && !picture->image().isNull()) {
        const QImage image = picture->image();
        const QSizeF area(window->size());
        const qreal scale = qMax(area.width() / image.width(), area.height() / image.height());
        const QPointF at = (QPointF(area.width(), area.height())
                            - QPointF(image.width(), image.height()) * scale) / 2
                           - QPointF(widget->mapTo(window, QPoint(0, 0)));
        QBrush brush(image);
        brush.setTransform(QTransform::fromTranslate(at.x(), at.y()).scale(scale, scale));
        return brush;
    }
    return Logos::ThemeStore::instance()->brush(
        QStringLiteral("background"),
        QRectF(-QPointF(widget->mapTo(window, QPoint(0, 0))), QSizeF(window->size())),
        color("background"));
}

namespace detail {
class BackgroundPainter : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::Paint) return false;
        auto* widget = static_cast<QWidget*>(watched);
        const QBrush brush = background(widget);
        if (brush.style() != Qt::SolidPattern) {
            QPainter p(widget);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.fillRect(static_cast<QPaintEvent*>(event)->rect(), brush);
        }
        return false;
    }
};
} // namespace detail

inline void fillWithBackground(QWidget* widget)
{
    widget->setAutoFillBackground(true);
    bind(widget, [widget] {
        QPalette p = widget->palette();
        p.setColor(QPalette::Window, color("background"));
        widget->setPalette(p);
    });
}

// Repaints `widget` whenever background() changes, until it is destroyed.
inline void repaintOnBackground(QWidget* widget)
{
    QObject::connect(Logos::ThemeStore::instance(), &Logos::ThemeStore::gradientsChanged,
                     widget, [widget] { widget->update(); });
    if (ShellPicture* picture = ShellPicture::current())
        QObject::connect(picture, &ShellPicture::changed, widget, [widget] { widget->update(); });
}

// fillWithBackground(), with the theme's background picture or gradient
// painted over the fill, under what `widget` paints itself. The palette keeps
// the flat colour, so children don't take what is laid out for this widget.
inline void paintBackground(QWidget* widget)
{
    fillWithBackground(widget);
    widget->installEventFilter(new detail::BackgroundPainter(widget));
    repaintOnBackground(widget);
}

} // namespace ThemeColours
