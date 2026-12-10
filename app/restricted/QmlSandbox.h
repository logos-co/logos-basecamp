#pragma once

#include <QString>
#include <QStringList>

class QQmlEngine;

// The ui_qml sandbox policy, factored out of PluginLoader so it can be unit
// tested against a bare QQmlEngine (it depends only on Qt, never on the SDK,
// liblogos or the rest of basecamp).
namespace QmlSandbox {

// Applies the sandbox to a freshly-created QML engine:
//   * import paths  — module dir(s) first, then Qt's defaults, so the module's
//                     own QML/JS resolves;
//   * a deny-all QQmlNetworkAccessManagerFactory (no network);
//   * a RestrictedUrlInterceptor confining file/qmldir resolution to the
//     module's dir and Qt's allowlisted modules (AllowedQtModules.h),
//     forbidding a qmldir under the module's (untrusted) dir from declaring a
//     native C++ plugin, and keeping `import Logos.<Reserved>` from resolving in
//     the module's tree: the shared Logos.* modules are the program's own
//     resources (qrc:/qt/qml/Logos), never a folder.
//
// Deliberately does NOT add the untrusted installDir to the engine's native
// plugin search path, and keeps Qt's default pluginPathList intact.
//
// It also turns drops off (QML surface design §2 item 3, step 1): a DropArea hands a view a dropped
// file's path. Every window that shows the engine's view, or that the view makes (`Window {}`),
// refuses the drag events Qt delivers from outside; Qt Quick's own Drag inside the view still works
// (ViewDrops.h).
//
// `appLibDir` is the application library dir (in production <appDir>/../lib); tests
// pass an explicit value (often empty). It is kept off Qt's roots, and is no
// import path: nothing under it answers for a module. `pluginLabel`
// is an optional identifier (e.g. the module name) prefixed onto every sandbox
// diagnostic — omit in tests. Returns the set of import roots that were treated
// as untrusted — useful for assertions.
QStringList configure(QQmlEngine* engine,
                      const QString& installDir,
                      const QString& qmlViewPath,
                      const QString& appLibDir,
                      const QString& pluginLabel = QString());

// Which of Qt's refused modules (AllowedQtModules.h kRefusedQtModules: QtCore,
// QtQuick.Dialogs and the rest that hand a view paths) a view in `engine`, set
// up by configure(), could import anyway: Qt imports a module whose types the
// process already has without reading its qmldir, so the interceptor never sees
// it. Empty when none. The surfaces load no view while this is not empty.
QStringList refusedModulesInProcess(QQmlEngine* engine);

} // namespace QmlSandbox
