#pragma once

#include <QPointF>
#include <QWidget>

// A frame gives a tooltip's place in its own coordinates; the overlay view
// that draws it covers the window. This is that place in the overlay.
namespace OverlayTooltip {

inline QPointF map(const QWidget* from, const QWidget* overlay, const QPointF& at)
{
    return overlay->mapFromGlobal(from->mapToGlobal(at));
}

} // namespace OverlayTooltip
