// srcdeps: views/IViewSurfaceHost.h views/InProcessQmlSurface.h views/InProcessQmlSurface.cpp QmlHotReload.cpp restricted/QmlSandbox.cpp restricted/DenyAllNAMFactory.cpp restricted/DenyAllNetworkAccessManager.cpp restricted/DenyAllReply.cpp restricted/RestrictedUrlInterceptor.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp

#include "../app/views/InProcessQmlSurface.h"

#include <LogosQmlBridge.h>

#include <QDir>
#include <QFile>
#include <QMimeData>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <QtTest/qtestspontaneevent.h>

using namespace logos::views;

namespace {

// A drag of `file` from outside, as the platform delivers it (spontaneous), onto `target`: enter,
// move, drop. Through notify(), as QtTest sends input: sendEvent() clears the flag.
void dragFileOnto(QWidget* target, const QString& file)
{
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    const QPoint at(50, 50);
    QDragEnterEvent enter(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QSpontaneKeyEvent::setSpontaneous(&enter);
    QCoreApplication::instance()->notify(target, &enter);
    QDragMoveEvent move(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QSpontaneKeyEvent::setSpontaneous(&move);
    QCoreApplication::instance()->notify(target, &move);
    QDropEvent drop(QPointF(at), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QSpontaneKeyEvent::setSpontaneous(&drop);
    QCoreApplication::instance()->notify(target, &drop);
}

}  // namespace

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

    // No drops on a view (QML surface design §2 item 3, step 1): the widget an in-process view is
    // shown in takes no drop, so a planted DropArea never sees a dropped file's path. Planted control:
    // the same view in a plain QQuickWidget takes it.
    void theViewsWidgetRefusesDrops()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString secret = tmp.filePath(QStringLiteral("secret.txt"));
        QFile(secret).open(QIODevice::WriteOnly);
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\n"
                "Item {\n"
                "    id: root\n"
                "    width: 200; height: 200\n"
                "    property string seen: \"\"\n"
                "    DropArea {\n"
                "        anchors.fill: parent\n"
                "        onEntered: (drag) => { root.seen += \"enter;\" }\n"
                "        onDropped: (drop) => { root.seen += \"drop:\" + String(drop.urls) + \";\" }\n"
                "    }\n"
                "}\n");
        f.close();

        InProcessQmlSurface surface;
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("drop_probe");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);
        auto* widget = qobject_cast<QQuickWidget*>(surface.widget());
        QVERIFY(widget && widget->rootObject());
        QVERIFY(!widget->acceptDrops());
        widget->resize(200, 200);
        widget->show();
        QVERIFY(QTest::qWaitForWindowExposed(widget));

        QQuickWidget control;
        control.setResizeMode(QQuickWidget::SizeRootObjectToView);
        control.setSource(QUrl::fromLocalFile(qmlPath));
        QVERIFY(control.rootObject());
        control.resize(200, 200);
        control.show();
        QVERIFY(QTest::qWaitForWindowExposed(&control));

        dragFileOnto(widget, secret);
        dragFileOnto(&control, secret);
        const QString seen = widget->rootObject()->property("seen").toString();
        const QString seenControl = control.rootObject()->property("seen").toString();
        QCOMPARE(seenControl, QStringLiteral("enter;drop:") + QUrl::fromLocalFile(secret).toString() + QLatin1Char(';'));
        QVERIFY2(seen.isEmpty(), qPrintable(QStringLiteral("SANDBOX BREACH: a view's widget took a drop: ") + seen));
        surface.unload();
    }
};

QTEST_MAIN(ViewSurfaceHostTest)
#include "view_surface_host_test.moc"
