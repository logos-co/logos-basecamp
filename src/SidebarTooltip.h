#pragma once

#include <QPointF>
#include <QWidget>

// The sidebar's buttons give their tooltip's y in the sidebar view, which sits
// inside the window's margins; the overlay view that draws the tooltip covers
// the window. This is that y in the overlay.
namespace SidebarTooltip {

inline qreal overlayY(const QWidget* sidebar, const QWidget* overlay, qreal y)
{
    return overlay->mapFromGlobal(sidebar->mapToGlobal(QPointF(0, y))).y();
}

} // namespace SidebarTooltip
