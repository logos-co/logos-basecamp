// srcdeps: views/IViewSurfaceHost.h views/InProcessQmlSurface.h views/InProcessQmlSurface.cpp views/ShellViewHost.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp QmlHotReload.cpp restricted/QmlSandbox.cpp restricted/DenyAllNAMFactory.cpp restricted/DenyAllNetworkAccessManager.cpp restricted/DenyAllReply.cpp restricted/RestrictedUrlInterceptor.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp

#include "../app/views/InProcessQmlSurface.h"
#include "../app/views/ShellViewHost.h"

#include <LogosQmlBridge.h>

#include <QDir>
#include <QFile>
#include <QMimeData>
#include <QQuickItem>

#include <logos/qt/app_route_session.hpp>
#include <logos/qt/contract_desc.hpp>
#include <logos/qt/view/context.hpp>
#include <QQuickWidget>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <QtTest/qtestspontaneevent.h>

using namespace logos::views;

namespace {

// A backend session with nothing behind it: every call is UNAVAILABLE, events never come.
class SilentSession final : public logos::qt::IAppRouteSession {
public:
    std::uint64_t submitCall(std::string_view, std::span<const std::uint8_t>, CallCallback done, ScopedEventCallback,
                             std::uint64_t, bool) override
    {
        logos::qt::CallResult r;
        r.code = 7;
        r.message = "silent";
        if (done) done(std::move(r));
        return ++m_next;
    }
    void cancelCall(std::uint64_t) override {}
    std::uint64_t subscribe(std::string_view, EventCallback) override { return ++m_next; }
    void unsubscribe(std::uint64_t) override {}
    void setSessionEndedCallback(SessionEndedCallback) override {}
    void close() override { m_open = false; }
    bool isOpen() const override { return m_open; }

private:
    std::uint64_t m_next = 0;
    bool m_open = true;
};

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
    // A view with a backend gets `Logos.View` beside the old bridge (QML surface design §3.1, step 1):
    // its `Host.active` follows the workspace's property on the view's widget, and a pick while it is
    // not in front is refused by the shell (ShellViewHost), not by the view. A reload keeps it; an
    // unload ends it before its host.
    void aViewGetsLogosViewAndFollowsTheWorkspace()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nimport Logos.View 1.0\n"
                "Item { id: root; width: 100; height: 100; property bool front: Host.active; property string got: ''\n"
                "  function ask() { Host.pickFile({title: 'x'}).then(v => root.got = 'picked', e => root.got = e.kind + ' ' + e.code) } }\n");
        f.close();

        InProcessQmlSurface surface;
        QSignalSpy failedSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("demo");
        spec.backendModule = QStringLiteral("demo_backend");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        spec.routeSession = std::make_shared<SilentSession>();
        spec.contractDesc = std::make_shared<logos::qt::ContractDescription>();
        surface.load(spec);
        QTRY_VERIFY(surface.isLoaded() || failedSpy.count() > 0);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().at(1).toString()));
        QVERIFY(surface.host());
        QVERIFY(surface.viewContext());
        QQuickWidget* widget = surface.quickWidget();
        QVERIFY(widget && widget->rootObject());
        QObject* root = widget->rootObject();

        QCOMPARE(root->property("front").toBool(), false);
        QMetaObject::invokeMethod(root, "ask");
        QTRY_COMPARE(root->property("got").toString(), QStringLiteral("runtime NOT_ACTIVE"));

        widget->setProperty(InProcessQmlSurface::kActiveProperty, true);
        QVERIFY(surface.host()->isActive());
        QTRY_COMPARE(root->property("front").toBool(), true);
        widget->setProperty(InProcessQmlSurface::kActiveProperty, false);
        QTRY_COMPARE(root->property("front").toBool(), false);

        QVERIFY(surface.reload());
        QVERIFY(surface.viewContext());
        root = surface.quickWidget()->rootObject();
        QVERIFY(root);
        QMetaObject::invokeMethod(root, "ask");
        QTRY_COMPARE(root->property("got").toString(), QStringLiteral("runtime NOT_ACTIVE"));

        surface.unload();
        QVERIFY(!surface.host());
        QVERIFY(!surface.isLoaded());
    }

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
