#include "WindowParts.h"

#include <QApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QTimer>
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

bool isClose(const QKeyEvent* key)
{
#ifdef Q_OS_WIN
    // With a layout of other letters, as the Russian one, Qt has such a letter for the key, and Windows still has W.
    if (key->nativeVirtualKey() == 'W' && key->modifiers() == Qt::ControlModifier) return true;
#endif
    return key->matches(QKeySequence::Close);
}

// The key itself. Its letter may change while it is held: with a Russian layout Qt has W for it on Linux while Ctrl is down, and another after.
quint32 theKey(const QKeyEvent* key)
{
#ifdef Q_OS_MACOS
    return key->nativeVirtualKey();   // no scan codes there
#else
    return key->nativeScanCode();
#endif
}

bool isUse(const QEvent* event)
{
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::TouchBegin:
    case QEvent::TabletPress:
    case QEvent::Wheel: return true;
    case QEvent::KeyPress: {
        const auto* key = static_cast<const QKeyEvent*>(event);
        if (key->key() >= Qt::Key_Shift && key->key() <= Qt::Key_ScrollLock) return false;   // Alt by itself is the way to another window
        return key->text().isEmpty() || !key->text().front().isPrint();   // who was typing when the window before ended types on here
    }
    default: return false;
    }
}

} // namespace

WindowParts::WindowParts(QWidget* inWindow, std::function<QList<QWidget*>()> parts, std::function<void()> closeTheApp)
    : QObject(inWindow), m_inWindow(inWindow), m_parts(std::move(parts)), m_closeTheApp(std::move(closeTheApp))
{
    qApp->installEventFilter(this);
}

bool WindowParts::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::WindowDeactivate && m_inWindow && watched == m_inWindow->window()) {
        // The held key's end goes to the window that the person is in now. Not at once: an app that had the keyboard may do this by its end.
        QTimer::singleShot(0, this, [this] { if (!m_inWindow || !m_inWindow->isActiveWindow()) m_closedBy = 0; });
    }
    if (!m_wasUsed && m_inWindow && watched == m_inWindow->window()->windowHandle()) m_wasUsed = isUse(event);
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) return false;
    const auto* key = static_cast<QKeyEvent*>(event);
    if (!m_inWindow || watched != m_inWindow->window()->windowHandle()) return false;
    const bool isF6 = key->key() == Qt::Key_F6 && !(key->modifiers() & ~Qt::ShiftModifier);
    if (!isF6 && !takesClose(key)) return false;
    event->accept();   // so that Qt looks for no shortcut
    if (isF6 && event->type() == QEvent::KeyPress && !key->isAutoRepeat()) go(key->modifiers() & Qt::ShiftModifier);
    return true;
}

bool WindowParts::takesClose(const QKeyEvent* key)
{
    bool held = m_closedBy && (key->key() == m_closedBy || (m_closedAt && theKey(key) == m_closedAt));
#ifdef Q_OS_MACOS
    if (held && key->type() != QEvent::KeyRelease && !key->isAutoRepeat()) {   // pressed again: under Cmd macOS tells of no key's end
        m_closedBy = 0;
        held = false;
    }
#endif
    if (held) {   // also when Ctrl is up before it. On Windows a repeat is no repeat then: Qt tells of a press, with no end before it
        if (key->type() == QEvent::KeyRelease && !key->isAutoRepeat()) m_closedBy = 0;
        return true;
    }
    if (key->type() == QEvent::KeyRelease || !isClose(key)) return false;
    if (key->type() == QEvent::KeyPress) {
        m_closedBy = key->key();
        m_closedAt = theKey(key);
        if (!key->isAutoRepeat()) m_closeTheApp();   // one app for each press
    }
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
