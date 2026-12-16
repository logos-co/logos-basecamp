#pragma once

#include "SandboxLogging.h"

#include <QCoreApplication>
#include <QEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSignalBlocker>

// No window of a view's own (design note O13; Fable's covering-windows note §2, §5 item 1). A view's
// `Window`, `ApplicationWindow`, a popup with `popupType: Popup.Window` or a window it makes with
// `Qt.createQmlObject` could stand over the shell's confirmations (the install and uninstall dialogs, the
// password prompts) and take the click meant for them. So in a process that shows views no Qt Quick
// window is ever shown but those the host names: the shell's own windows are Qt Widgets, so it names
// none; the Linux view host names its QQuickView.
//
// Refusing the import does not do it: `Window` is a type of QtQuick itself. So one filter on the
// application acts when a window is about to be shown (QEvent::Show, which Qt sends after it made the
// native window and before it shows it): a QQuickWindow not named loses its native window, so nothing
// is shown, and then its modality, else Qt still counts it as modal and the shell takes no input. The
// modality goes last and quietly: destroying the window runs the view's handlers (onVisibleChanged),
// and a handler could set the modality back (Fable's review of the branch §1). A
// window is judged by its kind, not by whose engine made it: qmlEngine() names no engine for a popup's
// window, nor for a window released while its view is torn down. A view's menus, combo boxes, tooltips
// and dialogs open inside its own area (Popup.Item, the Basic style's default) and are not windows.
// QQuickWidget's own window never gets a Show (qquickwidget.cpp keeps it invisible), so a view shown in
// the shell, and the shell's own QML, are untouched.
//
// It stops plain QML. Native code in a shared host is not stopped: the design accepts that already.
namespace QmlSandbox {

class WindowGuard final : public QObject {
public:
    // Filters every window of the application while it lives.
    explicit WindowGuard(QObject* parent = nullptr) : QObject(parent)
    {
        if (QCoreApplication* app = QCoreApplication::instance()) app->installEventFilter(this);
    }

    // `window` may show (the view host's QQuickView).
    void allow(QWindow* window)
    {
        if (!window || m_allowed.contains(window)) return;
        m_allowed.insert(window);
        connect(window, &QObject::destroyed, this, [this, window] { m_allowed.remove(window); });
    }

    // How many shows it refused, for the tests.
    int refused() const { return m_refused; }

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() != QEvent::Show) return false;
        auto* window = qobject_cast<QQuickWindow*>(obj);
        if (!window || m_allowed.contains(window)) return false;
        window->destroy();
        {
            const QSignalBlocker quiet(window);  // the view's handlers would set it back
            window->setModality(Qt::NonModal);
        }
        ++m_refused;
        logOnce(window);
        return true;
    }

private:
    // One line per view, not per refusal: a view that keeps showing its window says so once.
    void logOnce(QQuickWindow* window)
    {
        const QObject* key = engineOf(window);
        if (m_logged.contains(key)) return;
        m_logged.insert(key);
        if (key)
            connect(key, &QObject::destroyed, this, [this, key] { m_logged.remove(key); });
        qCWarning(lcBasecampSandbox).noquote()
            << QStringLiteral("Refused a window a view opened (%1 \"%2\"): a view shows no window of its own")
                   .arg(QString::fromLatin1(window->metaObject()->className()), window->title());
    }

    // The engine of the view that made `window`, or that put its items in it (a popup's window), if Qt
    // still names one; only the log line uses it.
    static const QObject* engineOf(QQuickWindow* window)
    {
        if (QQmlEngine* e = qmlEngine(window)) return e;
        if (QQuickItem* content = window->contentItem()) {
            for (QQuickItem* child : content->childItems())
                if (QQmlEngine* e = qmlEngine(child)) return e;
        }
        return nullptr;
    }

    QSet<const QObject*> m_allowed;
    QSet<const QObject*> m_logged;
    int m_refused = 0;
};

// The process's guard: installed by the first call, before the first view (the shell's main and the
// view host's), for as long as the application lives.
inline WindowGuard* refuseViewWindows()
{
    static QPointer<WindowGuard> guard;
    if (!guard && QCoreApplication::instance()) guard = new WindowGuard(QCoreApplication::instance());
    return guard;
}

// `window`, the host's own, may show.
inline void allowWindow(QWindow* window)
{
    if (WindowGuard* g = refuseViewWindows()) g->allow(window);
}

}  // namespace QmlSandbox
