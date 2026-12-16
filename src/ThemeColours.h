#pragma once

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

// The theme's background at `widget`'s place in its window: its gradient laid
// over the whole window, as the QML views draw it, else the flat colour.
inline QBrush background(const QWidget* widget)
{
    const QWidget* window = widget->window();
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
        if (brush.gradient()) {
            QPainter p(widget);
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

// fillWithBackground(), with the theme's background gradient painted over the
// fill, under what `widget` paints itself. The palette keeps the flat colour, so children
// don't take the gradient laid out for this widget.
inline void paintBackground(QWidget* widget)
{
    fillWithBackground(widget);
    widget->installEventFilter(new detail::BackgroundPainter(widget));
    QObject::connect(Logos::ThemeStore::instance(), &Logos::ThemeStore::gradientsChanged,
                     widget, [widget] { widget->update(); });
}

} // namespace ThemeColours
