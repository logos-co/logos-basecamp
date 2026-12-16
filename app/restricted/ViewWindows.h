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
// is shown, and then its modality, else Qt still counts it as modal and the shell takes no input. Both
// happen with the window's signals blocked, so none of the view's handlers runs inside a refusal: a
// handler could set the modality back (Fable's review of the branch §1), and one that shows the window
// again on onVisibleChanged was refused again inside its own refusal, about 725 deep, until QML's stack
// limit (the macOS Qt-host spike §7, finding 3; Fable's native-menus review §2). The modality goes
// last. A
// window is judged by its kind, not by whose engine made it: qmlEngine() names no engine for a popup's
// window, nor for a window released while its view is torn down. A view's menus, combo boxes, tooltips
// and dialogs open inside its own area (Popup.Item, the Basic style's default) and are not windows.
// QQuickWidget's own window never gets a Show (qquickwidget.cpp keeps it invisible), so a view shown in
// the shell, and the shell's own QML, are untouched.
//
// It stops plain QML. Native code in a shared host is not stopped: the design accepts that already.
//
// Native menus are off as well (refuseNativeMenus below): a view's `Menu` with `popupType: Popup.Native`,
// or one in a view's `MenuBar`, would be an AppKit menu on macOS, not a Qt window, so the guard would not
// see it.
namespace QmlSandbox {

// No native menus in a process that shows views (the macOS Qt-host spike §7, finding 4). A view's `Menu`
// with `popupType: Popup.Native` is otherwise an AppKit menu: no Qt window, so the guard above never sees
// it, and it stood on screen where it could hide a confirmation's text; and its tracking is a nested loop
// that Qt's loop level does not count, so a view stopped while it was open aborted the host. With
// Qt::AA_DontUseNativeMenuWindows such a menu is a Popup.Window, which the guard refuses. In Qt 6.10.2
// only Qt Quick's Menu reads that attribute (qquickmenu.cpp). A menu in a view's `MenuBar` does not: the
// bar decides, by Qt::AA_DontUseNativeMenuBar (qquickmenubar.cpp), and a native bar's menu opened with
// popup() was an AppKit menu over the shell's window; a `MenuBar` made later also gave the view's hidden
// window a native window (Fable's native-menus review §1). With both attributes a view's `MenuBar` is
// drawn inside the view and its menus open there. The shell's own menu bar stays native because
// Window::createMenuBar() sets it so before its first menu (QMenuBar::setNativeMenuBar overrides the
// attribute; set after a menu, the bar lost that menu); its widget menus read neither attribute. Called
// before the application object is made, in both mains, so no menu is made without them.
inline void refuseNativeMenus()
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuWindows);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);
}

// What the host names a view's engine by, for the guard's log line: QmlSandbox::configure() sets both
// on every view's engine (nameViewEngine below). A view's QML cannot reach its engine's properties, so
// it cannot choose them; a context's URL it can (the last argument of Qt.createQmlObject).
inline constexpr char kViewFolderProperty[] = "basecampViewFolder";
inline constexpr char kViewLabelProperty[] = "basecampViewLabel";

inline void nameViewEngine(QQmlEngine* engine, const QString& folder, const QString& label)
{
    if (!engine) return;
    engine->setProperty(kViewFolderProperty, folder);
    engine->setProperty(kViewLabelProperty, label);
}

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
        logOnce(window);  // first: once destroyed, a popup's window no longer holds its items
        {
            // No handler of the view's runs inside a refusal: hiding it would show it again, and a
            // modality it sets back would block the shell.
            const QSignalBlocker quiet(window);
            window->destroy();
            window->setModality(Qt::NonModal);
        }
        ++m_refused;
        return true;
    }

private:
    // One line per view, not per refusal: a view that keeps showing its windows says so once, by its
    // engine, as long as the engine lives. It names the view as the host named its engine. The title and
    // the class name are the view's own text (Qt makes a QML type's class name from the file name in the
    // URL the view gives Qt.createQmlObject), so they go in quoted, their line breaks escaped, and cannot
    // make a log line of their own (Fable's review of the branch §4 and its addenda).
    void logOnce(QQuickWindow* window)
    {
        QQmlContext* context = contextOf(window);
        QQmlEngine* engine = context ? context->engine() : qmlEngine(window);
        const QObject* key = engine;
        if (m_logged.contains(key)) return;
        m_logged.insert(key);
        if (engine)
            connect(engine, &QObject::destroyed, this, [this, key] { m_logged.remove(key); });
        qCWarning(lcBasecampSandbox).noquote()
            << QStringLiteral("Refused a window a view opened: %1 showed a %2 titled %3; a view shows no window of "
                              "its own")
                   .arg(whoIs(engine, context), quoted(QString::fromUtf8(window->metaObject()->className())),
                        quoted(window->title()));
    }

    // The QML context of `window`, or of an item in it at any depth (a popup's window holds the popup's
    // items, not its own context).
    static QQmlContext* contextOf(QQuickWindow* window)
    {
        if (QQmlContext* c = qmlContext(window)) return c;
        QList<QQuickItem*> todo;
        if (QQuickItem* content = window->contentItem()) todo = content->childItems();
        while (!todo.isEmpty()) {
            QQuickItem* item = todo.takeFirst();
            if (QQmlContext* c = qmlContext(item)) return c;
            todo += item->childItems();
        }
        return nullptr;
    }

    // The view as the host named its engine. An engine it did not name (none in Basecamp: configure()
    // names each) by the folder of the outermost context below the engine's root, the view's own file.
    static QString whoIs(QQmlEngine* engine, QQmlContext* context)
    {
        if (engine) {
            const QString folder = engine->property(kViewFolderProperty).toString();
            const QString label = engine->property(kViewLabelProperty).toString();
            if (!folder.isEmpty())
                return label.isEmpty() ? QStringLiteral("the view in ") + quoted(folder)
                                       : QStringLiteral("the view ") + quoted(label) + QStringLiteral(" in ")
                                             + quoted(folder);
        }
        if (engine && context) {
            QQmlContext* root = engine->rootContext();
            while (context->parentContext() && context->parentContext() != root) context = context->parentContext();
            const QUrl base = context->baseUrl();
            if (base.isLocalFile())
                return QStringLiteral("the view whose QML is in ")
                       + quoted(QFileInfo(base.toLocalFile()).absolutePath());
        }
        return QStringLiteral("a view Qt names no engine for");
    }

    // `s` in quotes, with its line breaks and other control characters escaped (QDebug's quoting).
    static QString quoted(const QString& s)
    {
        QString out;
        QDebug(&out).nospace() << s;
        return out;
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
