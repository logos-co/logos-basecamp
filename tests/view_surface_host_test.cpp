// srcdeps: views/IViewSurfaceHost.h views/InProcessQmlSurface.h views/InProcessQmlSurface.cpp views/ShellViewHost.cpp views/ShellPromptDialog.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp QmlHotReload.cpp restricted/QmlSandbox.cpp restricted/ViewConsoleFrames.cpp restricted/ViewLog.cpp restricted/DenyAllNAMFactory.cpp restricted/DenyAllNetworkAccessManager.cpp restricted/DenyAllReply.cpp restricted/RestrictedUrlInterceptor.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp views/HostControlFrames.cpp
// libdeps: Qt6::QmlPrivate Qt6::GuiPrivate

#include "../app/views/InProcessQmlSurface.h"
#include "../app/views/ShellPromptDialog.h"
#include "../app/views/ShellViewHost.h"

#include <LogosQmlBridge.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QMimeData>
#include <QQuickItem>

#include <logos/qt/app_route_session.hpp>
#include <logos/qt/contract_desc.hpp>
#include <logos/qt/view/backend.hpp>
#include <logos/qt/view/context.hpp>
#include <logos/sdk/cbor.hpp>
#include <QQuickWidget>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <QtTest/qtestspontaneevent.h>
#include <qpa/qplatformdrag.h>
#include <qpa/qwindowsysteminterface.h>

#include <algorithm>
#include <functional>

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
    void setSessionEndedCallback(SessionEndedCallback cb) override { m_ended = std::move(cb); }
    void close() override { m_open = false; }
    bool isOpen() const override { return m_open; }
    // The backend stops: the session ends, as the relay ends it.
    void end()
    {
        if (m_ended) m_ended(1, "the backend stopped");
    }

private:
    std::uint64_t m_next = 0;
    bool m_open = true;
    SessionEndedCallback m_ended;
};

// The backend of o1_shown (QML surface design §3.9): answers each call at once, and records it as the
// view runtime sent it: the method, the flag, and the `text` it carried.
class ScriptedSession final : public logos::qt::IAppRouteSession {
public:
    struct Sent {
        std::string method;
        bool sensitive = false;
        std::string text;
    };
    std::vector<Sent> sent;

    std::uint64_t submitCall(std::string_view method, std::span<const std::uint8_t> params, CallCallback done,
                             ScopedEventCallback, std::uint64_t, bool sensitive) override
    {
        namespace cbor = logos::sdk::cbor;
        Sent s{std::string(method), sensitive, {}};
        if (auto v = cbor::decode(params))
            if (const auto* t = v->find("text"); t && t->is(cbor::Kind::Text)) s.text.assign(t->text_view());
        sent.push_back(s);
        std::vector<cbor::Entry> answer;
        if (method.ends_with("set_note_as_typed"))
            answer.push_back({cbor::Value::text("saved"), cbor::Value::boolean(true)});
        else
            answer.push_back({cbor::Value::text("text"), cbor::Value::text("plum")});
        logos::qt::CallResult r;
        r.payload_cbor = cbor::encode(cbor::Value::map(std::move(answer)));
        r.sensitive = sensitive;
        if (done) done(std::move(r));
        return ++m_next;
    }
    void cancelCall(std::uint64_t) override {}
    std::uint64_t subscribe(std::string_view, EventCallback) override { return ++m_next; }
    void unsubscribe(std::uint64_t) override {}
    void setSessionEndedCallback(SessionEndedCallback) override {}
    void close() override { m_open = false; }
    bool isOpen() const override { return m_open; }

    const Sent* last(std::string_view local) const
    {
        for (auto it = sent.rbegin(); it != sent.rend(); ++it)
            if (it->method == local || it->method.ends_with("." + std::string(local))) return &*it;
        return nullptr;
    }

private:
    std::uint64_t m_next = 0;
    bool m_open = true;
};

// Sets the view runtime's wipe probe for one test and unsets it on every way out, so a failed check
// leaves no probe writing into a vector that is gone.
struct WipeProbeGuard {
    explicit WipeProbeGuard(std::function<void(const logos::qt::view::MarkedWipe&)> probe)
    {
        logos::qt::view::setMarkedWipeProbe(std::move(probe));
    }
    ~WipeProbeGuard() { logos::qt::view::setMarkedWipeProbe({}); }
    WipeProbeGuard(const WipeProbeGuard&) = delete;
    WipeProbeGuard& operator=(const WipeProbeGuard&) = delete;
};

// A drag of `file` from outside onto `target`, marked spontaneous by hand: enter, move, drop.
// Through notify(), as QtTest sends input: sendEvent() clears the flag. Qt never marks a real drag so
// (platformDropOnto below); this is the second way the drop test tries.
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

// The same drag entered where the platform enters a real one: QWindowSystemInterface, into the
// top-level window that holds `target`, at `target`'s (50, 50). Qt sends each drag event with
// sendEvent from there, so none is marked spontaneous (qguiapplication.cpp processDrag, processDrop);
// QWidgetWindow hands it on to the widget under the point.
void platformDropOnto(QWidget* target, const QString& file)
{
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    QWindow* window = target->window()->windowHandle();
    const QPoint at = target->mapTo(target->window(), QPoint(50, 50));
    QWindowSystemInterface::handleDrag(window, &mime, at, Qt::CopyAction, Qt::LeftButton, Qt::NoModifier);
    QWindowSystemInterface::handleDrop(window, &mime, at, Qt::CopyAction, Qt::LeftButton, Qt::NoModifier);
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

    // Unload, don't cover (Fable, 2026-12-10). The session's end is what makes a surface report
    // backendCrashed (the surface's own end callback, Q1); the shell then stops the view behind its
    // stopped panel: the view's context, QML and route session go, and its widget stays in the
    // workspace. (UIPluginManager makes the call; not driven here.)
    void aStoppedBackendStopsTheViewAndKeepsItsPlace()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nimport Logos.View 1.0\nItem { width: 100; height: 100; property bool up: Backend.ready }\n");
        f.close();

        InProcessQmlSurface surface;
        QSignalSpy failedSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashedSpy(&surface, &IViewSurfaceHost::backendCrashed);
        auto session = std::make_shared<SilentSession>();
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("demo");
        spec.backendModule = QStringLiteral("demo_backend");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        spec.routeSession = session;
        spec.contractDesc = std::make_shared<logos::qt::ContractDescription>();
        surface.load(spec);
        QTRY_VERIFY(surface.isLoaded() || failedSpy.count() > 0);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().at(1).toString()));
        QPointer<QWidget> place = surface.widget();
        QPointer<QQuickWidget> quick = surface.quickWidget();
        QVERIFY(place && quick && quick->rootObject());

        session->end();
        QTRY_COMPARE(crashedSpy.count(), 1);
        QCOMPARE(crashedSpy.first().at(0).toString(), QStringLiteral("demo"));
        QTest::qWait(50);
        QCOMPARE(crashedSpy.count(), 1);  // once, though the old bridge reports the backend and its alias

        surface.stopView();
        QVERIFY(!surface.isLoaded());
        QVERIFY(!surface.viewContext());
        QVERIFY(!surface.host());
        QVERIFY(!session->isOpen());
        QVERIFY2(place, "stopView() took the view's place away");
        QVERIFY2(quick && !quick->rootObject(), "the view's QML outlived stopView()");

        surface.unload();
        delete place.data();  // the workspace owns it in the shell
    }

    // Q1 (Fable's QML step 1 review): the surface sees the backend stop itself, not through the old
    // bridge. With nothing registered on the old bridge, the session's end still fires
    // `Backend.stopped` (UNAVAILABLE), `Backend.ready` goes false, and the surface reports
    // backendCrashed once. Before Q1 the old bridge held the session's one end callback and, with
    // nothing registered, reported nothing: "unload, don't cover" never started.
    void aStoppedBackendIsSeenWithoutTheOldBridge()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nimport Logos.View 1.0\n"
                "Item { width: 100; height: 100; property bool up: Backend.ready; property string stoppedWith: ''\n"
                "  property int stops: 0\n"
                "  Connections { target: Backend; function onStopped(e) { stops += 1; stoppedWith = e.code } } }\n");
        f.close();

        InProcessQmlSurface surface;
        QSignalSpy failedSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashedSpy(&surface, &IViewSurfaceHost::backendCrashed);
        auto session = std::make_shared<SilentSession>();
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("demo");
        spec.backendModule = QStringLiteral("demo_backend");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        spec.routeSession = session;
        spec.contractDesc = std::make_shared<logos::qt::ContractDescription>();
        surface.load(spec);
        QTRY_VERIFY(surface.isLoaded() || failedSpy.count() > 0);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().at(1).toString()));
        QObject* root = surface.quickWidget() ? surface.quickWidget()->rootObject() : nullptr;
        QVERIFY(root);
        QTRY_VERIFY(root->property("up").toBool());

        // Nothing on the old bridge.
        QVERIFY(surface.bridge());
        surface.bridge()->unregisterViewModule(QStringLiteral("demo_backend"));
        QVERIFY(!surface.bridge()->hasViewModule(QStringLiteral("demo_backend")));
        QVERIFY(!surface.bridge()->hasViewModule(QStringLiteral("demo")));

        session->end();
        QTRY_COMPARE(crashedSpy.count(), 1);
        QCOMPARE(crashedSpy.first().at(0).toString(), QStringLiteral("demo"));
        QCOMPARE(root->property("stops").toInt(), 1);
        QCOMPARE(root->property("stoppedWith").toString(), QStringLiteral("UNAVAILABLE"));
        QVERIFY(!root->property("up").toBool());
        QTest::qWait(50);
        QCOMPARE(crashedSpy.count(), 1);
        QCOMPARE(root->property("stops").toInt(), 1);

        // A session's end after an unload is not reported: the load it belonged to is gone.
        surface.unload();
        session->end();
        QTest::qWait(50);
        QCOMPARE(crashedSpy.count(), 1);
    }

    // §3.9, §7 "secrets": while the shell's prompt is up with a value typed in it, a planted view walks
    // its window, its overlay and every parent and child, and finds no item that holds the text. The
    // sheet is the shell's widget, outside the view's scene. Control: a value the view itself holds is
    // found by the same walk. (The prompt form's path from `Backend` to `HostServices::prompt` is the
    // SDK's own test, tst_view_backend; here the host is asked directly, as that path asks it.)
    void thePromptIsNotInTheViewsTree()
    {
        // The Controls style the shell sets (MainContainer.cpp, QQuickStyle): only Basic's folders are
        // on the list. Set as tst_qml_sandbox sets it, before Controls first loads in this process.
        qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nimport QtQuick.Controls\nimport Logos.View 1.0\n"
                "Item { id: root; width: 200; height: 200\n"
                "  TextInput { id: own; objectName: 'own' }\n"
                "  function holds(item, s, seen) {\n"
                "    if (!item || seen.indexOf(item) >= 0) return 0; seen.push(item);\n"
                "    let n = ['text', 'displayText', 'preeditText', 'title', 'placeholderText'].some(p =>\n"
                "      item[p] !== undefined && item[p] !== null && String(item[p]).indexOf(s) >= 0) ? 1 : 0;\n"
                "    for (const c of (item.children || [])) n += holds(c, s, seen);\n"
                "    for (const c of (item.data || [])) n += holds(c, s, seen);\n"
                "    return n; }\n"
                "  function walk(s) {\n"
                "    const seen = []; let n = 0;\n"
                "    for (let p = root; p; p = p.parent) n += holds(p, s, seen);\n"
                "    const w = root.Window.window;\n"
                "    if (w) { n += holds(w.contentItem, s, seen); n += holds(w.activeFocusItem, s, seen); }\n"
                "    n += holds(Overlay.overlay, s, seen);\n"
                "    return n; }\n"
                "  function plant(s) { own.text = s } }\n");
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
        QQuickWidget* widget = surface.quickWidget();
        QVERIFY(widget && widget->rootObject());
        widget->show();
        QVERIFY(QTest::qWaitForWindowExposed(widget));
        widget->setProperty(InProcessQmlSurface::kActiveProperty, true);
        QObject* root = widget->rootObject();
        const auto walk = [root](const QString& s) {
            QVariant n;
            QMetaObject::invokeMethod(root, "walk", Q_RETURN_ARG(QVariant, n), Q_ARG(QVariant, s));
            return n.toInt();
        };
        const QString secret = QStringLiteral("hunter2-correct-horse");

        logos::qt::view::PromptRequest req;
        req.title = QStringLiteral("Unlock");
        req.fields = {logos::qt::view::PromptField{QStringLiteral("passphrase"), QStringLiteral("Passphrase"), false, 0}};
        QByteArray got;
        bool answered = false;
        surface.host()->prompt(req, [&](logos::qt::view::SecretValues* v, logos::qt::view::HostError e) {
            answered = true;
            QVERIFY2(v, qPrintable(e.code));
            got = QByteArray(reinterpret_cast<const char*>(v->at(0).data()), qsizetype(v->at(0).size()));
        });
        ShellPromptDialog* sheet = nullptr;
        QTRY_VERIFY((sheet = [] {
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto* d = qobject_cast<ShellPromptDialog*>(w); d && d->isVisible()) return d;
            return static_cast<ShellPromptDialog*>(nullptr);
        }()));
        sheet->findChild<QLineEdit*>(QStringLiteral("value.0"))->setText(secret);
        QCOMPARE(walk(secret), 0);
        // Control: the same walk finds the text when the view holds it, in exactly one item.
        QMetaObject::invokeMethod(root, "plant", Q_ARG(QVariant, secret));
        QCOMPARE(walk(secret), 1);
        QMetaObject::invokeMethod(root, "plant", Q_ARG(QVariant, QString()));
        QCOMPARE(walk(secret), 0);

        sheet->accept();
        QTRY_VERIFY(answered);
        QCOMPARE(got, secret.toUtf8());
        QCOMPARE(walk(secret), 0);
        surface.unload();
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

    // O1 (QML surface design §3.9), in process: for an app in `ui_views.in_process` the shell's own
    // engine runs the view runtime's codec. A shown answer reaches the view's QML; a typed request is
    // sent flagged with the text, in the plain form; the view runtime wipes both payloads (read
    // through its probe). Control: `get_note`, the shown answer's twin without the suffix, resolves
    // with no value.
    void shownAndTypedTextGoThroughTheShellsCodec()
    {
        const QByteArray contract = qgetenv("BASECAMP_TEST_O1_CONTRACT");
        QVERIFY2(!contract.isEmpty(), "BASECAMP_TEST_O1_CONTRACT is not set: nix/unit-tests.nix describes the fixture");
        QFile c(QString::fromLocal8Bit(contract));
        QVERIFY2(c.open(QIODevice::ReadOnly), contract.constData());
        const QByteArray bytes = c.readAll();
        auto desc = logos::qt::ContractDescription::parse_lcnbd(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())));
        QVERIFY2(desc, desc ? "" : desc.error().c_str());

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nimport Logos.View 1.0\n"
                "Item { id: root; width: 100; height: 100\n"
                "  property string shown: ''; property string twin: ''; property string saved: ''\n"
                "  function show() { Backend.getNoteToShow({id: 'a'}).then(v => root.shown = v.text, e => root.shown = e.code) }\n"
                "  function showTwin() { Backend.getNote({id: 'a'}).then(v => root.twin = (v === undefined ? 'none' : 'value'),"
                " e => root.twin = e.code) }\n"
                "  function save(t) { Backend.setNoteAsTyped({id: 'a', text: t}).then(v => root.saved = 'saved ' + v.saved,"
                " e => root.saved = e.code) } }\n");
        f.close();

        struct Wiped {
            std::string method;
            bool request = false;
            std::size_t size = 0;
            bool zero = false;
            bool decoded = false;
            bool emptied = false;
        };
        std::vector<Wiped> wipes;
        const WipeProbeGuard probe([&wipes](const logos::qt::view::MarkedWipe& w) {
            wipes.push_back({std::string(w.method), w.request, w.bytes.size(),
                             std::all_of(w.bytes.begin(), w.bytes.end(), [](std::uint8_t b) { return b == 0; }),
                             w.decoded, w.tree_emptied});
        });
        const auto wipeOf = [&wipes](std::string_view local, bool request) -> const Wiped* {
            for (const auto& w : wipes)
                if (w.request == request && (w.method == local || w.method.ends_with("." + std::string(local)))) return &w;
            return nullptr;
        };

        auto session = std::make_shared<ScriptedSession>();
        InProcessQmlSurface surface;
        QSignalSpy failedSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("o1_shown");
        spec.backendModule = QStringLiteral("o1_shown_backend");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        spec.routeSession = session;
        spec.contractDesc = *desc;
        surface.load(spec);
        QTRY_VERIFY(surface.isLoaded() || failedSpy.count() > 0);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().at(1).toString()));
        QVERIFY(surface.viewContext());
        QObject* root = surface.quickWidget()->rootObject();
        QVERIFY(root);

        QMetaObject::invokeMethod(root, "show");
        QTRY_COMPARE(root->property("shown").toString(), QStringLiteral("plum"));
        QMetaObject::invokeMethod(root, "showTwin");
        QTRY_COMPARE(root->property("twin").toString(), QStringLiteral("none"));
        QMetaObject::invokeMethod(root, "save", Q_ARG(QVariant, QStringLiteral("quince")));
        QTRY_COMPARE(root->property("saved").toString(), QStringLiteral("saved true"));

        const auto* shown = session->last("get_note_to_show");
        const auto* twin = session->last("get_note");
        const auto* typed = session->last("set_note_as_typed");
        QVERIFY(shown && shown->sensitive);
        QVERIFY(twin && twin->sensitive);
        QVERIFY(typed && typed->sensitive);
        QCOMPARE(typed->text, std::string("quince"));

        const Wiped* answer = wipeOf("get_note_to_show", false);
        QVERIFY(answer && answer->decoded && answer->emptied && answer->zero && answer->size > 0);
        const Wiped* request = wipeOf("set_note_as_typed", true);
        QVERIFY(request && request->emptied && request->zero && request->size > 0);
        surface.unload();
    }

    // No drops on a view (QML surface design §2 item 3, step 1): the widget an in-process view is
    // shown in takes no drop, so a planted DropArea never sees a dropped file's path. Each drag comes
    // in as the platform's does, unmarked, and as one marked spontaneous. Planted control: the same
    // view in a plain QQuickWidget takes it.
    void theViewsWidgetRefusesDrops_data()
    {
        QTest::addColumn<bool>("platform");
        QTest::newRow("the platform's drag (sendEvent, not spontaneous)") << true;
        QTest::newRow("a drag marked spontaneous") << false;
    }
    void theViewsWidgetRefusesDrops()
    {
        QFETCH(bool, platform);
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

        if (platform) {
            platformDropOnto(widget, secret);
            platformDropOnto(&control, secret);
        } else {
            dragFileOnto(widget, secret);
            dragFileOnto(&control, secret);
        }
        const QString seen = widget->rootObject()->property("seen").toString();
        const QString seenControl = control.rootObject()->property("seen").toString();
        QCOMPARE(seenControl, QStringLiteral("enter;drop:") + QUrl::fromLocalFile(secret).toString() + QLatin1Char(';'));
        QVERIFY2(seen.isEmpty(), qPrintable(QStringLiteral("SANDBOX BREACH: a view's widget took a drop: ") + seen));
        surface.unload();
    }
};

QTEST_MAIN(ViewSurfaceHostTest)
#include "view_surface_host_test.moc"
