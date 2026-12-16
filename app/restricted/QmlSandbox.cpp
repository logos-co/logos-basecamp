#include "restricted/QmlSandbox.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickImageProvider>

#include <memory>

#include "restricted/AllowedQtModules.h"
#include "restricted/DenyAllNAMFactory.h"
#include "restricted/RestrictedUrlInterceptor.h"
#include "restricted/SandboxImages.h"
#include "restricted/SandboxLogging.h"
#include "restricted/ViewConsoleFrames.h"
#include "restricted/ViewLog.h"
#include "restricted/ViewDrops.h"
#include "restricted/ViewWindows.h"

namespace QmlSandbox {

QStringList configure(QQmlEngine* engine,
                      const QString& installDir,
                      const QString& qmlViewPath,
                      const QString& appLibDir,
                      const QString& pluginLabel)
{
    const QStringList qtDefaultPaths = engine->importPathList();

    // Import paths: the module's own dir(s) first, then Qt's defaults. The module
    // needs its install dir on the import path so its own QML/JS resolves; the
    // interceptor below is what keeps that from being abused to load native code.
    // The shared Logos.* modules are the program's own resources (the design system
    // linked in: qrc:/qt/qml/Logos/…, on Qt's defaults), never a folder: one source
    // (Fable's conditions on the design system in the view host). So the app lib
    // dir is not an import path, and no Logos/<module> folder under it is a root.
    QStringList importPaths = qtDefaultPaths;
    importPaths.prepend(installDir);
    const QString qmlEntryDir = QFileInfo(qmlViewPath).absolutePath();
    if (!qmlEntryDir.isEmpty() && qmlEntryDir != installDir)
        importPaths.prepend(qmlEntryDir);
    engine->setImportPathList(importPaths);

    // SECURITY: Qt looks for a qmldir's plugin only beside the qmldir ("."),
    // which is how QtQuick and friends load theirs. That is the only place the
    // qmldir check in RestrictedUrlInterceptor below looks, so nothing else may
    // be searched: not the module's own dir (once prepended here, it let a
    // qmldir 'plugin' line load arbitrary native code), nor a dir from
    // $QML_PLUGIN_PATH, which Qt adds to every engine.
    engine->setPluginPathList({QStringLiteral(".")});
    // The engine's refusals, network and import alike, logged at most so many times (SandboxLogging.h).
    const auto refusals = std::make_shared<RefusalBudget>(pluginLabel);
    engine->setNetworkAccessManagerFactory(new DenyAllNAMFactory(pluginLabel, refusals));

    // Every ui_qml engine has a private, bounded, in-memory image provider.
    // It accepts only raster data supplied by this plugin and returns opaque
    // image IDs; no arbitrary network or filesystem access is introduced.
    auto* sandboxImages = new SandboxImages(engine);
    engine->addImageProvider(QStringLiteral("sandbox-media"), sandboxImages->createProvider());
    engine->rootContext()->setContextProperty(QStringLiteral("SandboxImages"), sandboxImages);

    // allowedRoots gate ALL local file/qmldir resolution. untrustedRoots is the
    // subset (the module's own dirs) where a qmldir may not declare a native
    // plugin — Qt would otherwise dlopen it without consulting this interceptor.
    QStringList allowedRoots;
    QStringList untrustedRoots;
    allowedRoots << installDir;
    untrustedRoots << installDir;
    if (!qmlEntryDir.isEmpty() && qmlEntryDir != installDir) {
        if (!allowedRoots.contains(qmlEntryDir))
            allowedRoots << qmlEntryDir;
        if (!untrustedRoots.contains(qmlEntryDir))
            untrustedRoots << qmlEntryDir;
    }
    // Of Qt's own modules, only the listed ones (AllowedQtModules.h, the view runtime's list). The
    // app's own dirs are on the import path too, but hold no Qt modules.
    const QStringList appRoots = {
        appLibDir.isEmpty() ? QString() : QDir(appLibDir).canonicalPath(),
        QDir(QCoreApplication::applicationDirPath()).canonicalPath()};
    QStringList qtRoots;
    QStringList exactDirs;
    QHash<QString, QString> refusedDirs;
    for (const QString& p : qtDefaultPaths) {
        if (p.startsWith(QStringLiteral("qrc:"))) continue;
        const QString root = QDir(p).canonicalPath();
        if (root.isEmpty() || appRoots.contains(root) || qtRoots.contains(root)) continue;
        qtRoots << root;
        // Each listed module's own folder, exact (F10): QtQml does not let QtQml/XmlListModel in.
        for (const QString& module : kAllowedQtModules()) {
            const QString dir = QDir(root + QLatin1Char('/') + module).canonicalPath();
            if (!dir.isEmpty() && !exactDirs.contains(dir))
                exactDirs << dir;
        }
        // Named in the log, and refused even if a listed folder held them.
        for (const RefusedQtModule& refused : kRefusedQtModules()) {
            const QString dir = QDir(root + QLatin1Char('/') + refused.dir).canonicalPath();
            if (!dir.isEmpty()) refusedDirs.insert(dir, refused.uri);
        }
    }
    // Drops hand a view a dropped file's path (DropArea): turned off on every window of this engine.
    refuseDropsOfEngine(engine);
    // The window guard's log line names the view as the host names it here, not by a URL the view
    // can choose (ViewWindows.h).
    nameViewEngine(engine, installDir, pluginLabel);
    // A console call Qt makes itself (Qt.callLater(console.count)) reads a frame that is not there:
    // every console call gets one (ViewConsoleFrames.h).
    giveConsoleCallsAFrame(engine);

    auto* interceptor =
        new RestrictedUrlInterceptor(allowedRoots, untrustedRoots, pluginLabel, qtRoots, refusedDirs, exactDirs);
    interceptor->setRefusalBudget(refusals);
    engine->addUrlInterceptor(interceptor);

    // One-line summary so a post-mortem log always shows what the sandbox
    // was configured with for this plugin (install/entry dirs, whether the
    // vetted appLibDir is present). Individual block/redirect events are
    // logged at Warning by the interceptor / DenyAllReply.
    qCInfo(lcBasecampSandbox).noquote()
        << QStringLiteral("Sandbox configured%1: install=\"%2\" entry=\"%3\" "
                          "appLibDir=%4 untrustedRoots=%5")
               .arg(pluginLabel.isEmpty()
                        ? QString()
                        : QStringLiteral(" for plugin=%1").arg(pluginLabel),
                    installDir,
                    qmlEntryDir,
                    appLibDir.isEmpty() ? QStringLiteral("(none)") : appLibDir,
                    QString::number(untrustedRoots.size()));
    // Last, outside script: what the view logs is named, one line each, bounded (ViewLog.h).
    logViewEngine(engine, pluginLabel.isEmpty() ? QFileInfo(installDir).fileName() : pluginLabel);
    return untrustedRoots;
}

QStringList refusedModulesInProcess(QQmlEngine* engine)
{
    QStringList reachable;
    if (!engine) return reachable;
    RestrictedUrlInterceptor* interceptor = nullptr;
    for (QQmlAbstractUrlInterceptor* i : engine->urlInterceptors())
        if ((interceptor = dynamic_cast<RestrictedUrlInterceptor*>(i))) break;
    if (!interceptor) {
        // Not a sandboxed engine: nothing here refuses anything, so every module counts.
        for (const RefusedQtModule& refused : kRefusedQtModules()) reachable << refused.uri;
        return reachable;
    }
    // Each import is refused at its qmldir, so it resolves only when the process already has the
    // module's types: the bypass AllowedQtModules.h describes.
    static int serial = 0;
    interceptor->setQuiet(true);
    for (const RefusedQtModule& refused : kRefusedQtModules()) {
        QQmlComponent probe(engine);
        probe.setData(QStringLiteral("import QtQml\nimport %1\nQtObject {}\n").arg(refused.uri).toUtf8(),
                      QUrl(QStringLiteral("qrc:/logos-basecamp-sandbox-check/%1.qml").arg(++serial)));
        QElapsedTimer waited;
        waited.start();
        while (probe.isLoading() && waited.elapsed() < 2000) QCoreApplication::processEvents();
        // Fail closed: one that is still loading counts as reachable.
        if (!probe.isError()) reachable << refused.uri;
    }
    interceptor->setQuiet(false);
    if (!reachable.isEmpty())
        qCWarning(lcBasecampSandbox).noquote()
            << QStringLiteral("Basecamp's process has loaded %1, which no view may use: a view would "
                              "import it past the sandbox, so none is loaded.")
                   .arg(reachable.join(QStringLiteral(", ")));
    return reachable;
}

} // namespace QmlSandbox
