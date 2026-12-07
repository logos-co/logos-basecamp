// srcdeps: views/IViewSurfaceHost.h views/InProcessQmlSurface.h views/InProcessQmlSurface.cpp QmlHotReload.cpp restricted/QmlSandbox.cpp restricted/DenyAllNAMFactory.cpp restricted/DenyAllNetworkAccessManager.cpp restricted/DenyAllReply.cpp restricted/RestrictedUrlInterceptor.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp

#include "../app/views/InProcessQmlSurface.h"

#include <LogosQmlBridge.h>

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace logos::views;

class ViewSurfaceHostTest : public QObject {
    Q_OBJECT
private slots:
    void loadsReloadsAndUnloadsPureQmlAssetPackWithZeroRoutes()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nRectangle { width: 200; height: 100; property bool hasBridge: typeof logos !== 'undefined' }\n");
        f.close();

        InProcessQmlSurface surface;
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failedSpy(&surface, &IViewSurfaceHost::surfaceFailed);

        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("passive_pack");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        // Zero backendModule -> zero route sessions ([BC-C2])

        surface.load(spec);

        QCOMPARE(failedSpy.count(), 0);
        QCOMPARE(readySpy.count(), 1);
        QVERIFY(surface.isLoaded());
        QVERIFY(surface.widget() != nullptr);
        QVERIFY(surface.bridge() != nullptr);
        QVERIFY(surface.routeSession() == nullptr);

        QVERIFY(surface.reload());
        QVERIFY(surface.isLoaded());

        surface.unload();
        QVERIFY(!surface.isLoaded());
    }
};

QTEST_MAIN(ViewSurfaceHostTest)
#include "view_surface_host_test.moc"
