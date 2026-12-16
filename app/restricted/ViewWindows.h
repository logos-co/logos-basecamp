#pragma once

#include "SandboxLogging.h"

#include <QCoreApplication>
#include <QDebug>
#include <QEvent>
#include <QFileInfo>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSignalBlocker>
#include <QUrl>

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
    // One line per view, not per refusal: a view that keeps showing its window says so once. It names
    // the view by its folder; the title is the view's own text, so it goes in quoted, its line breaks
    // escaped, and cannot make a log line of its own (Fable's review of the branch §4).
    void logOnce(QQuickWindow* window)
    {
        const QString folder = viewFolderOf(window);
        if (m_logged.contains(folder)) return;
        m_logged.insert(folder);
        const QString who = folder.isEmpty() ? QStringLiteral("a view Qt names no file for")
                                             : QStringLiteral("the view in ") + quoted(folder);
        qCWarning(lcBasecampSandbox).noquote()
            << QStringLiteral("Refused a window a view opened: %1 showed a %2 titled %3; a view shows no window of "
                              "its own")
                   .arg(who, QString::fromLatin1(window->metaObject()->className()), quoted(window->title()));
    }

    // The folder of the view that made `window`, or that put its items in it (a popup's window), if Qt
    // still names one; only the log line uses it.
    static QString viewFolderOf(QQuickWindow* window)
    {
        QQmlContext* context = qmlContext(window);
        if (!context) {
            if (QQuickItem* content = window->contentItem()) {
                for (QQuickItem* child : content->childItems())
                    if ((context = qmlContext(child))) break;
            }
        }
        if (!context) return {};
        const QUrl base = context->baseUrl();
        if (base.isEmpty()) return {};
        return base.isLocalFile() ? QFileInfo(base.toLocalFile()).absolutePath() : base.toString();
    }

    // `s` in quotes, with its line breaks and other control characters escaped (QDebug's quoting).
    static QString quoted(const QString& s)
    {
        QString out;
        QDebug(&out).nospace() << s;
        return out;
    }

    QSet<const QObject*> m_allowed;
    QSet<QString> m_logged;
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
