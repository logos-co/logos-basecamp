#pragma once

#include <QCoreApplication>
#include <QDropEvent>
#include <QEvent>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>

// No drops on a view (QML surface design §2 item 3, step 1): a DropArea hands a view a dropped file's
// path. Header-only so the view host's and the shell's surfaces share it without the sandbox's sources.
//
// One filter on the application refuses the drag events the platform delivers (spontaneous: a drag
// from another window, another app or the desktop) to:
//   * every window that shows a view of an engine QmlSandbox::configure() set up, or that such a view
//     made (`Window {}`) — the view host's window included;
//   * each widget refuseDrops() names: QQuickWidget hands a drag to its window directly, past the
//     filter, so the widget refuses every drag event (and its acceptDrops is set false by the caller).
// Qt Quick's own Drag inside a view is not the platform's, so it keeps working.
namespace QmlSandbox {
namespace detail {

inline bool isDragEvent(QEvent::Type t)
{
    return t == QEvent::DragEnter || t == QEvent::DragMove || t == QEvent::DragLeave || t == QEvent::Drop;
}

class DropRefuser final : public QObject {
public:
    void addEngine(QQmlEngine* engine)
    {
        if (!engine || m_engines.contains(engine)) return;
        m_engines.insert(engine);
        connect(engine, &QObject::destroyed, this, [this, engine] { m_engines.remove(engine); });
    }
    void addTarget(QObject* target)
    {
        if (!target || m_targets.contains(target)) return;
        m_targets.insert(target);
        connect(target, &QObject::destroyed, this, [this, target] { m_targets.remove(target); });
    }

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (!isDragEvent(e->type())) return false;
        if (!m_targets.contains(obj) && !(e->spontaneous() && showsAView(obj))) return false;
        if (e->type() != QEvent::DragLeave) {
            auto* drop = static_cast<QDropEvent*>(e);
            drop->setDropAction(Qt::IgnoreAction);
            drop->ignore();
        }
        return true;
    }

private:
    // A window a view made, or one whose content is a view's root.
    bool showsAView(QObject* obj) const
    {
        auto* window = qobject_cast<QQuickWindow*>(obj);
        if (!window) return false;
        if (QQmlEngine* e = qmlEngine(window); e && m_engines.contains(e)) return true;
        if (QQuickItem* content = window->contentItem()) {
            for (QQuickItem* child : content->childItems())
                if (QQmlEngine* e = qmlEngine(child); e && m_engines.contains(e)) return true;
        }
        return false;
    }

    QSet<const QObject*> m_engines;
    QSet<const QObject*> m_targets;
};

inline DropRefuser* dropRefuser()
{
    static QPointer<DropRefuser> refuser;
    if (!refuser && QCoreApplication::instance()) {
        refuser = new DropRefuser;
        refuser->setParent(QCoreApplication::instance());
        QCoreApplication::instance()->installEventFilter(refuser);
    }
    return refuser;
}

}  // namespace detail

// Every window of `engine` refuses drops (QmlSandbox::configure() calls it).
inline void refuseDropsOfEngine(QQmlEngine* engine)
{
    if (detail::DropRefuser* r = detail::dropRefuser()) r->addEngine(engine);
}

// `target`, a widget that shows a view, refuses drops.
inline void refuseDrops(QObject* target)
{
    if (detail::DropRefuser* r = detail::dropRefuser()) r->addTarget(target);
}

}  // namespace QmlSandbox
