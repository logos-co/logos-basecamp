#include "WindowParts.h"

#include <QApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QWidget>
#include <QWindow>

#include <utility>

namespace {

// Where the keyboard goes in `part`: where it was before, or else the first place.
QWidget* placeIn(QWidget* part)
{
    const auto takesIt = [](const QWidget* w) { return w && w->isVisible() && w->isEnabled() && (w->focusPolicy() & Qt::TabFocus); };
    if (QWidget* before = part->focusWidget(); takesIt(before)) return before;
    if (takesIt(part)) return part;
    for (QWidget* w : part->findChildren<QWidget*>())
        if (takesIt(w)) return w;
    return nullptr;
}

// A page of QML gives the keyboard to its first item for Tab's reason. When a person has been in it, it goes to the item that they were at,
// which shows it for this reason too.
Qt::FocusReason reasonFor(const QWidget* place)
{
    const auto* page = qobject_cast<const QQuickWidget*>(place);
    return page && page->quickWindow()->contentItem()->scopedFocusItem() ? Qt::ShortcutFocusReason : Qt::TabFocusReason;
}

} // namespace

WindowParts::WindowParts(QWidget* inWindow, std::function<QList<QWidget*>()> parts)
    : QObject(inWindow), m_inWindow(inWindow), m_parts(std::move(parts))
{
    qApp->installEventFilter(this);
}

bool WindowParts::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) return false;
    const auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() != Qt::Key_F6 || (key->modifiers() & ~Qt::ShiftModifier)) return false;
    if (!m_inWindow || watched != m_inWindow->window()->windowHandle()) return false;
    event->accept();   // so that Qt looks for no shortcut
    if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) go(key->modifiers() & Qt::ShiftModifier);
    return true;
}

void WindowParts::go(bool back) const
{
    const QList<QWidget*> parts = m_parts();
    const qsizetype count = parts.size();
    const QWidget* now = QApplication::focusWidget();
    qsizetype at = back ? 0 : -1;   // when it is nowhere, F6 goes to the first and Shift+F6 to the last
    for (qsizetype i = 0; now && i < count; ++i)
        if (parts.at(i) == now || parts.at(i)->isAncestorOf(now)) at = i;
    for (qsizetype step = 1; step <= count; ++step) {
        QWidget* place = placeIn(parts.at((at + (back ? count - step : step)) % count));
        if (!place) continue;   // "Loading App Manager…"
        place->setFocus(reasonFor(place));
        return;
    }
}
