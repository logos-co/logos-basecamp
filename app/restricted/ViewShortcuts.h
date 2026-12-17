#pragma once
// A view's QML `Shortcut` takes no key from a dialog of the shell's over it: the password prompts
// (views/ShellPromptDialog.h, lcn/SensitivePrompt.h) keep Return, Esc and a character typed with Option
// (Alt), whatever context the view's shortcut has (Fable's stack review §1).
//
// Each QML `Shortcut` asks one process-wide function, the shortcut context matcher, whether it applies
// to a key, and takes the one in place when it loads (QQuickShortcut::grabShortcut). Qt has two, and
// each alone lets a view take the prompt's keys:
// - Qt Quick's own (qquickshortcut.cpp) matches an application shortcut whatever window is in front,
//   the prompt included; a window shortcut only while the view's window (for a QQuickWidget, the shell's
//   window it sits in) is the focus window, which it isn't while the prompt is.
// - QtQuick.Templates' (qquickshortcutcontext.cpp), put in place when Templates first loads (any
//   `import QtQuick.Controls` loads it; qtquicktemplates2plugin.cpp), matches an application shortcut
//   only in a visible window, which a QQuickWidget's own never is; a window shortcut while the view's
//   window is active, and QWindow::isActive() is true too while the focus is in a transient child of
//   it: the prompt, whose parent is the shell's window.
// So the shell installs a matcher that says yes only when both do, and asks both about the window
// whatever context the shortcut names (Fable's stack review §6). For an application shortcut Templates
// asks only whether the window is visible: a QQuickWidget's never is, but a QQuickView's, in a window
// container or on its own, is, and there Qt Quick's own says yes too. Asked about the window, a view's
// application shortcut works as a window shortcut does: while the view's window has the focus.
//
// Private API, tied to the Qt version: the two functions below are exported by Qt Quick but declared in
// no header (Templates declares them the same way). Checked on Qt 6.10.2 by view_windows_test, and on
// 6.12.1 by Fable; check again at each Qt move.

#include "RefusedModulesInterceptor.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QUrl>

#include <memory>

using ShortcutContextMatcher = bool (*)(QObject*, Qt::ShortcutContext);
ShortcutContextMatcher qt_quick_shortcut_context_matcher();
void qt_quick_set_shortcut_context_matcher(ShortcutContextMatcher matcher);

namespace QmlSandbox {

namespace detail {
inline ShortcutContextMatcher g_quickShortcutMatcher = nullptr;
inline ShortcutContextMatcher g_templatesShortcutMatcher = nullptr;

inline bool bothShortcutMatchersAgree(QObject* object, Qt::ShortcutContext context)
{
    if (context != Qt::WindowShortcut && context != Qt::ApplicationShortcut) return false;  // as both do
    return g_quickShortcutMatcher(object, Qt::WindowShortcut) && g_templatesShortcutMatcher(object, Qt::WindowShortcut);
}
}  // namespace detail

// Installs the matcher that needs both. Call it before any QML loads (the shell's main, right after the
// application): it reads Qt Quick's own, loads QtQuick.Templates in an engine of its own to read
// Templates' matcher, and puts the pair in place. Templates puts its matcher in place once per process,
// so no later `import QtQuick.Controls`, the shell's or a view's, replaces this one. Returns false and
// changes nothing if Templates had loaded already (Qt Quick's own is gone then) or doesn't load.
inline bool keepViewShortcutsOffShellDialogs()
{
    const ShortcutContextMatcher before = qt_quick_shortcut_context_matcher();
    if (before == &detail::bothShortcutMatchersAgree) return true;
    {
        QQmlEngine engine;
        refuseHandingModules(&engine);
        QQmlComponent component(&engine);
        component.setData("import QtQml\nimport QtQuick.Templates\nQtObject {}\n",
                          QUrl(QStringLiteral("qrc:/basecamp/shortcut-matcher.qml")));
        std::unique_ptr<QObject> object(component.create());
    }
    const ShortcutContextMatcher templates = qt_quick_shortcut_context_matcher();
    if (!before || !templates || templates == before) return false;
    detail::g_quickShortcutMatcher = before;
    detail::g_templatesShortcutMatcher = templates;
    qt_quick_set_shortcut_context_matcher(&detail::bothShortcutMatchersAgree);
    return true;
}

}  // namespace QmlSandbox
