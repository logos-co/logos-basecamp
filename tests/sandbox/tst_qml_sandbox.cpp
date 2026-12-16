// Regression test for F-008: a "sandboxed" ui_qml module loading arbitrary
// native code via a QML qmldir `plugin` directive (escaping the QML sandbox).
//
// The exploit: a ui_qml package ships, under its install dir, a malicious QML
// module whose qmldir declares a native `plugin`, plus the matching Qt plugin
// .so. When basecamp loads the module's view.qml, the engine resolves the
// `import Evil`, finds the qmldir, resolves the plugin, and dlopen()s the .so
// INTO THE HOST PROCESS — running attacker C++ with full host privileges,
// defeating the network-deny + filesystem-restriction guarantees the ui_qml
// sandbox is supposed to provide.
//
// This test stands up exactly that attacker layout and drives the REAL
// production sandbox setup (QmlSandbox::configure — the same code path
// PluginLoader::loadQmlView uses). The "evil" plugin's constructor writes a
// sentinel file when it is loaded; the test asserts the sentinel is NEVER
// created. Two attack vectors are covered:
//   1. qmldir `plugin evil_plugin`            (relative — resolved via plugin path)
//   2. qmldir `plugin evil_plugin <abs path>` (absolute — prepended to search,
//                                               bypasses pluginPathList entirely)
// Both must be blocked. A third case proves a legitimate pure-QML module still
// loads, so the fix does not over-restrict.
//
// To prove the test is meaningful, run with SANDBOX_TEST_EXPECT_ESCAPE=1: it
// then loads the malicious module WITHOUT the sandbox and asserts the sentinel
// DOES appear, confirming the plugin really is capable of executing.
//
// Beyond F-008, this file also guards the OTHER ui_qml sandbox guarantees —
// the ones the counter_qml probe app (repos/counter_qml/Main.qml) checks by
// hand: network deny (HTTP and file:// via XMLHttpRequest), URL-interceptor
// blocking of remote-scheme loads and out-of-sandbox file reads (Loader/Image/
// Qt.openUrlExternally), and the matching positive cases (a file under the
// module's own dir, and qrc: resources, still resolve). These guarantees used
// to live inline in PluginLoader and were refactored into QmlSandbox; the
// sandbox* slots below drive that same production config so a regression in any
// of them fails here. See the block comment above those slots for the mapping.
//
// Qt's own QML modules are allowlisted (AllowedQtModules.h): the
// *QtModule* slots check that QtWebView, QtRemoteObjects and every other
// module off the list can't be imported, from a file or a string, while the
// imports apps and the design system use still resolve.

#include <QtTest/QtTest>
#include <QtTest/qtestspontaneevent.h>

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QQuickImageProvider>
#include <QQuickTextureFactory>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QProcess>
#include <memory>
#include <atomic>
#include <vector>
#include <thread>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <QDirIterator>
#include <QDesktopServices>
#include <QHostAddress>
#include <QMutex>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QScopeGuard>
#include <QTimer>
#include <QtQml/private/qqmlglobal_p.h>
#include <qpa/qplatformdrag.h>
#include <qpa/qwindowsysteminterface.h>

#include "restricted/AllowedQtModules.h"
#include "restricted/QmlOpenUrlRefusal.h"
#include "restricted/QmlSandbox.h"
#include "restricted/RefusedModulesInterceptor.h"
#include "restricted/SharedLogosModules.h"
#include "restricted/SandboxImages.h"
#include "restricted/ViewEnvironment.h"

namespace {

// Absolute path to the prebuilt evil Qt plugin (.so/.dylib). Provided by CMake
// via -DEVIL_PLUGIN_PATH, with an env override for flexibility.
QString evilPluginPath()
{
    if (const QByteArray fromEnv = qgetenv("EVIL_PLUGIN_PATH"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
#ifdef EVIL_PLUGIN_PATH
    return QStringLiteral(EVIL_PLUGIN_PATH);
#else
    return QString();
#endif
}

void writeFile(const QString& path, const QString& contents)
{
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Text),
             qPrintable(QStringLiteral("cannot write ") + path));
    QTextStream(&f) << contents;
}

// Source dir of the evil_app fixture (tests/sandbox/evil_app). Provided by CMake
// via -DEVIL_APP_DIR, with an env override mirroring evilPluginPath().
QString evilAppDir()
{
    if (const QByteArray fromEnv = qgetenv("EVIL_APP_DIR"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
#ifdef EVIL_APP_DIR
    return QStringLiteral(EVIL_APP_DIR);
#else
    return QString();
#endif
}

// logos-qml-check (T1), built from the view runtime: the sandbox and it read one list (F10).
QString qmlCheckTool()
{
    if (const QByteArray fromEnv = qgetenv("LOGOS_QML_CHECK"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
#ifdef LOGOS_QML_CHECK
    return QStringLiteral(LOGOS_QML_CHECK);
#else
    return QString();
#endif
}

// Runs T1 over `path`: its exit code (1 on findings, 0 clean, 2 on an error; -1 if it did not run)
// and what it printed.
int runQmlCheck(const QString& path, QString* output)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(qmlCheckTool(), {path});
    if (!p.waitForFinished(30000) || p.exitStatus() != QProcess::NormalExit) return -1;
    if (output) *output = QString::fromUtf8(p.readAll());
    return p.exitCode();
}

// A drag of `file` from outside onto `target` at (50, 50), marked spontaneous by hand: enter, move,
// drop. Through notify(), as QtTest sends input: sendEvent() clears the flag. Qt never marks a real
// drag so (platformDropOnto below); this is the second way the drop tests try.
void dragFileOnto(QObject* target, const QString& file)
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

// A drag of `file` from outside onto `window` at (50, 50), entered where the platform enters a real
// one: QWindowSystemInterface, which Cocoa, xcb, Windows and Wayland call. Qt then sends each drag
// event with sendEvent, so none is marked spontaneous (qguiapplication.cpp processDrag, processDrop).
void platformDropOnto(QWindow* window, const QString& file)
{
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    const QPoint at(50, 50);
    QWindowSystemInterface::handleDrag(window, &mime, at, Qt::CopyAction, Qt::LeftButton, Qt::NoModifier);
    QWindowSystemInterface::handleDrop(window, &mime, at, Qt::CopyAction, Qt::LeftButton, Qt::NoModifier);
}

// Recursively copy a directory tree (used to stage the evil_app fixture into a
// writable QTemporaryDir so it becomes a real, canonical sandbox install root).
bool copyTree(const QString& srcDir, const QString& dstDir)
{
    QDir().mkpath(dstDir);
    QDir src(srcDir);
    for (const QFileInfo& entry :
         src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString dst = dstDir + "/" + entry.fileName();
        if (entry.isDir()) {
            if (!copyTree(entry.absoluteFilePath(), dst))
                return false;
        } else {
            QFile::remove(dst);
            if (!QFile::copy(entry.absoluteFilePath(), dst))
                return false;
        }
    }
    return true;
}

// Base directory for the test's scratch dirs. The attacker plugin gets dlopen()ed
// from here, so it must be on an exec-capable filesystem — the default temp dir
// (/tmp) is mounted noexec in some sandboxes, which would make dlopen fail for an
// unrelated reason. SANDBOX_TEST_TMPDIR (set by CMake to the build tree) overrides.
QString workRoot()
{
    if (const QByteArray fromEnv = qgetenv("SANDBOX_TEST_TMPDIR"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
    return QDir::tempPath();
}

// ---- Helpers for the in-memory image slots --------------------------------

// A picture whose content differs with `seed`, so each one gives a new data URL.
QImage testPicture(int w, int h, int seed)
{
    QImage img(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img.setPixel(x, y, qRgb((x * 7 + seed * 31) & 255, (y * 5 + seed * 17) & 255,
                                    (x + y + seed * 53) & 255));
    return img;
}

// Blue, with a red block in the top-left corner: shows which way up it is.
QImage markedPicture(int w, int h)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(qRgb(0, 0, 255));
    for (int y = 0; y < h / 3; ++y)
        for (int x = 0; x < w / 3; ++x)
            img.setPixel(x, y, qRgb(255, 0, 0));
    return img;
}

bool isRed(QRgb c)  { return qRed(c) > 180 && qBlue(c) < 90; }
bool isBlue(QRgb c) { return qBlue(c) > 180 && qRed(c) < 90; }

QByteArray encodeImage(const QImage& img, const char* format)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, format);
    return bytes;
}

QString dataUrlOf(const QByteArray& bytes, const char* mime)
{
    return QStringLiteral("data:%1;base64,").arg(QLatin1String(mime))
         + QString::fromLatin1(bytes.toBase64());
}

// The compressed bytes sourceFor() charges for a data URL.
qint64 costOf(const QString& dataUrl)
{
    return qint64(dataUrl.size() - dataUrl.indexOf(QLatin1Char(',')) - 1) * 3 / 4;
}

// Inserts an EXIF "Orientation" tag right after the JPEG start marker, as a phone does.
QByteArray withExifOrientation(const QByteArray& jpeg, quint16 orientation)
{
    QByteArray tiff;
    tiff += "MM";
    tiff += QByteArray::fromHex("002A00000008");  // big-endian, magic, IFD at byte 8
    tiff += QByteArray::fromHex("0001");          // one entry
    tiff += QByteArray::fromHex("011200030000000" "1");  // Orientation, SHORT, count 1
    tiff += char(orientation >> 8);
    tiff += char(orientation & 0xFF);
    tiff += QByteArray(2, '\0');                  // value padding
    tiff += QByteArray(4, '\0');                  // no next IFD
    const QByteArray payload = QByteArray("Exif\0\0", 6) + tiff;
    const quint16 length = quint16(payload.size() + 2);
    QByteArray segment;
    segment += char(0xFF);
    segment += char(0xE1);
    segment += char(length >> 8);
    segment += char(length & 0xFF);
    segment += payload;
    return jpeg.left(2) + segment + jpeg.mid(2);
}

// Loads one image through the engine's provider the way an Image item does, and
// waits for it. Returns a null image (and the reason) when it cannot be shown.
QImage loadImage(QQmlEngine& engine, const QString& url, const QSize& requested = QSize(),
                 QString* error = nullptr)
{
    auto* provider = dynamic_cast<QQuickAsyncImageProvider*>(engine.imageProvider(QStringLiteral("sandbox-media")));
    if (!provider) return {};
    std::unique_ptr<QQuickImageResponse> response(
        provider->requestImageResponse(QUrl(url).path().mid(1), requested));
    QSignalSpy spy(response.get(), &QQuickImageResponse::finished);
    if (spy.isEmpty() && !spy.wait(10000)) return {};
    if (error) *error = response->errorString();
    std::unique_ptr<QQuickTextureFactory> factory(response->textureFactory());
    return factory ? factory->image() : QImage();
}

SandboxImages* imagesOf(QQmlEngine& engine)
{
    return qobject_cast<SandboxImages*>(
        engine.rootContext()->contextProperty(QStringLiteral("SandboxImages")).value<QObject*>());
}

} // namespace

// The worker probes' listener (evil_app/FileReach.qml; planning workspace tier5-plans/fable-checks/
// qml-surface-design-review.md, "Addendum: WorkerScript"): a port on 127.0.0.1 that notes the path of
// each request, and the handler QDesktopServices hands every file, web and mailto: URL to, and one of
// a scheme no program registers (logos-filereach-unregistered:), so Qt.openUrlExternally reaches no
// real opener. The URLs say who asked (the view or its worker).
class ReachListener : public QObject
{
    Q_OBJECT
public:
    ReachListener()
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray head = socket->readAll();
                    const QList<QByteArray> words = head.left(head.indexOf('\n')).split(' ');
                    {
                        QMutexLocker lock(&m_mutex);
                        m_requests << (words.size() >= 2 ? QString::fromLatin1(words[1]) : QStringLiteral("?"));
                    }
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
                    socket->disconnectFromHost();
                });
            }
        });
        for (const char* scheme : kSchemes)
            QDesktopServices::setUrlHandler(QString::fromLatin1(scheme), this, "takeOpened");
    }
    ~ReachListener() override
    {
        for (const char* scheme : kSchemes)
            QDesktopServices::unsetUrlHandler(QString::fromLatin1(scheme));
    }
    static constexpr const char* kSchemes[] = {"file", "http", "https", "mailto", "logos-filereach-unregistered"};
    quint16 port() const { return m_server.serverPort(); }
    QStringList requests() const
    {
        QMutexLocker lock(&m_mutex);
        return m_requests;
    }
    QStringList openedUrls() const
    {
        QMutexLocker lock(&m_mutex);
        return m_opened;
    }

public slots:
    // QDesktopServices calls it on the calling thread: a worker's call comes from the worker's.
    void takeOpened(const QUrl& url)
    {
        QMutexLocker lock(&m_mutex);
        m_opened << url.toString();
    }

private:
    QTcpServer m_server;
    mutable QMutex m_mutex;
    QStringList m_requests;
    QStringList m_opened;
};

class QmlSandboxTest : public QObject
{
    Q_OBJECT

private:
    QString m_evilPlugin;

    // Builds an attacker install dir under `root` for a malicious QML module
    // named `moduleName`:
    //   <root>/view.qml               imports the malicious module
    //   <root>/<moduleName>/qmldir    declares the native plugin
    //   <root>/<moduleName>/<plugin>  the real evil Qt plugin (copied in)
    // When `absolutePluginPath` is true the qmldir uses the absolute-path form.
    // A non-empty `pluginLine` replaces the `plugin` line (%1 = the plugin name).
    // Writes the view.qml path into `viewOut`. (Uses QVERIFY2, which returns
    // void on failure, so it must be a void helper.)
    //
    // The module name MUST be unique per test: Qt records loaded plugins by
    // module URI in a PROCESS-WIDE cache (modulesForWhichPluginsHaveBeenLoaded),
    // so reusing a name would let one test's load short-circuit another's and
    // mask an escape. Tests run in separate processes too (see CMakeLists), but
    // the unique name keeps single-process dev runs honest as well.
    void stageMaliciousModule(const QString& root, const QString& moduleName,
                              bool absolutePluginPath, QString& viewOut,
                              const QString& pluginLine = QString())
    {
        const QString modDir = root + "/" + moduleName;
        QDir().mkpath(modDir);

        const QString pluginFile = QFileInfo(m_evilPlugin).fileName();
        QVERIFY2(QFile::copy(m_evilPlugin, modDir + "/" + pluginFile),
                 "failed to stage evil plugin");

        // Qt strips the lib prefix / suffix to get the plugin base name.
        QString base = QFileInfo(pluginFile).completeBaseName();
        if (base.startsWith(QLatin1String("lib")))
            base = base.mid(3);

        QString qmldir = QStringLiteral("module %1\n").arg(moduleName);
        if (!pluginLine.isEmpty())
            qmldir += pluginLine.arg(base) + QLatin1Char('\n');
        else if (absolutePluginPath)
            qmldir += QStringLiteral("plugin %1 %2\n").arg(base, modDir);
        else
            qmldir += QStringLiteral("plugin %1\n").arg(base);
        writeFile(modDir + "/qmldir", qmldir);

        // Import QtQml (not QtQuick): its root type QtObject is a builtin
        // compiled into libQt6Qml and needs no native plugin of its own, so the
        // view depends on nothing but the engine itself. This keeps the test
        // hermetic — the ONLY native plugin in play is the attacker's one, so a
        // created sentinel can only mean the escape fired.
        const QString view = root + "/view.qml";
        writeFile(view, QStringLiteral("import QtQml\nimport %1\nQtObject {}\n").arg(moduleName));
        viewOut = view;
    }

    // Loads `viewPath` through a QML engine, optionally applying the production
    // sandbox. Returns true if the evil plugin's sentinel was created (i.e. the
    // escape succeeded). A `qtRoot` goes on the import path as one of Qt's own.
    bool attemptLoad(const QString& viewPath, const QString& installDir, bool applySandbox,
                     const QString& qtRoot = QString())
    {
        QTemporaryDir sentinelDir(workRoot() + QStringLiteral("/tst_qml_sandbox-sentinel-XXXXXX"));
        const QString sentinel = sentinelDir.path() + "/PWNED";
        qputenv("EVIL_PLUGIN_SENTINEL", sentinel.toLocal8Bit());
        QFile::remove(sentinel);

        {
            QQmlEngine engine;
            if (!qtRoot.isEmpty())
                engine.addImportPath(qtRoot);
            if (applySandbox)
                QmlSandbox::configure(&engine, installDir, viewPath, /*appLibDir=*/QString());
            QQmlComponent component(&engine, QUrl::fromLocalFile(viewPath));
            // create() forces type compilation/instantiation; harmless if errored.
            QScopedPointer<QObject> obj(component.create());
            Q_UNUSED(obj);
        }
        return QFile::exists(sentinel);
    }

    // Loads `viewPath` with no sandbox: `dir` on the import path, as the sandbox
    // puts the app's dir, and Qt's own plugin path list, as the sandbox keeps.
    // Returns true if the evil plugin ran.
    bool attemptUnsandboxedLoad(const QString& viewPath, const QString& dir)
    {
        QTemporaryDir sentinelDir(workRoot() + QStringLiteral("/tst_qml_sandbox-sentinel-XXXXXX"));
        const QString sentinel = sentinelDir.path() + "/PWNED";
        qputenv("EVIL_PLUGIN_SENTINEL", sentinel.toLocal8Bit());
        QFile::remove(sentinel);
        {
            QQmlEngine engine;
            QStringList importPaths = engine.importPathList();
            importPaths.prepend(dir);
            engine.setImportPathList(importPaths);
            QQmlComponent component(&engine, QUrl::fromLocalFile(viewPath));
            QScopedPointer<QObject> obj(component.create());
            Q_UNUSED(obj);
            // Here the load is meant to succeed, so its errors explain a
            // missing sentinel (a noexec temp dir, a Qt change).
            if (component.isError())
                qWarning().noquote() << "unsandboxed load errors:" << component.errorString();
        }
        return QFile::exists(sentinel);
    }

    // A pure-QML stand-in for a module Qt ships: <qtRoot>/<dir> (dir "QtWebView"
    // is module QtWebView) with one type, Probe.
    void stageQtModule(const QString& qtRoot, const QString& dir, QString& uriOut)
    {
        const QString uri = QString(dir).replace(QLatin1Char('/'), QLatin1Char('.'));
        const QString modDir = qtRoot + QLatin1Char('/') + dir;
        QVERIFY(QDir().mkpath(modDir));
        writeFile(modDir + "/qmldir", QStringLiteral("module %1\nProbe 1.0 Probe.qml\n").arg(uri));
        writeFile(modDir + "/Probe.qml", QStringLiteral("import QtQml\nQtObject {}\n"));
        uriOut = uri;
    }

    // Qt modules off the list (F10): a planted module in a folder under each listed one (the list
    // is exact folders: `QtQuick` does not let a `QtQuick/Pdf` in), and modules Qt ships that apps
    // may not use.
    static void qtModuleRows()
    {
        QTest::addColumn<QString>("dir");
        for (const QString& dir : kAllowedQtModules())
            QTest::newRow(qPrintable(dir + QStringLiteral("/SandboxProbe"))) << dir + QStringLiteral("/SandboxProbe");
        for (const char* dir : {"QtWebView", "QtWebEngine", "QtWebChannel", "QtWebSockets",
                                "QtRemoteObjects", "QtNetwork", "QtMultimedia", "QtQuick3D",
                                "Qt/labs/settings"})
            QTest::newRow(dir) << QString::fromLatin1(dir);
    }

    // Loads <appDir>/view.qml importing the staged module, with qtRoot on the
    // import path as QML_IMPORT_PATH puts Qt's own roots. With `t1`, also runs logos-qml-check over
    // the same view: its exit code and output.
    void loadQtModuleView(const QString& dir, bool sandboxed, bool& loaded, QString& errors,
                          int* t1 = nullptr, QString* t1Output = nullptr)
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString qtRoot = tmp.path() + QStringLiteral("/qt");
        const QString appDir = tmp.path() + QStringLiteral("/app");
        QVERIFY(QDir().mkpath(appDir));
        QString uri;
        stageQtModule(qtRoot, dir, uri);
        const QString view = appDir + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral("import QtQml\nimport %1\n"
                                       "QtObject { property QtObject p: Probe {} }\n").arg(uri));
        if (t1) *t1 = runQmlCheck(view, t1Output);

        QQmlEngine engine;
        engine.addImportPath(qtRoot);
        if (sandboxed)
            QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        loaded = !component.isError() && !obj.isNull();
        errors = component.errorString();
    }

    // Each of Qt's refused modules (AllowedQtModules.h) that this Qt build has, with a view that
    // imports it. One that is not built is skipped: its import fails for another reason.
    static void refusedModuleRows()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<QString>("dir");
        for (const RefusedQtModule& m : kRefusedQtModules())
            QTest::newRow(qPrintable(m.uri)) << m.uri << m.dir;
    }

    static bool qtHasModule(QQmlEngine& engine, const QString& dir)
    {
        for (const QString& p : engine.importPathList())
            if (!p.startsWith(QStringLiteral("qrc:")) && QFileInfo::exists(p + QLatin1Char('/') + dir + QStringLiteral("/qmldir")))
                return true;
        return false;
    }

    // Loads a view importing `uri` from a fresh app dir, sandboxed or not.
    static bool loadsViewImporting(const QString& uri, bool sandboxed, QString* errors)
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        const QString view = tmp.path() + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral("import QtQml\nimport %1\nQtObject {}\n").arg(uri));
        QQmlEngine engine;
        if (sandboxed) QmlSandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        if (errors) *errors = component.errorString();
        return !obj.isNull();
    }

    // The planted view of Fable's review (P1): it lists a folder outside its own and writes a
    // settings file outside it. Writes the view under <root>/app.
    static QString stagePathEscapeView(const QString& root, QString* outside, QString* ini)
    {
        const QString appDir = root + QStringLiteral("/app");
        *outside = root + QStringLiteral("/outside");
        *ini = root + QStringLiteral("/written-by-view.ini");
        QDir().mkpath(appDir);
        QDir().mkpath(*outside);
        writeFile(*outside + QStringLiteral("/secret-marker.txt"), QStringLiteral("x"));
        const QString view = appDir + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral(
            "import QtQml\n"
            "import QtCore\n"
            "import Qt.labs.folderlistmodel\n"
            "QtObject {\n"
            "    property var model: FolderListModel { folder: \"%1\"; showDirs: false }\n"
            "    property string names: { let s = \"\"; for (let i = 0; i < model.count; ++i) s += model.get(i, \"fileName\") + \";\"; return s }\n"
            "    property string home: StandardPaths.writableLocation(StandardPaths.HomeLocation)\n"
            "    property var settings: Settings { location: \"%2\"; property string planted: \"by a view\" }\n"
            "    Component.onCompleted: settings.sync()\n"
            "}\n").arg(QUrl::fromLocalFile(*outside).toString(), QUrl::fromLocalFile(*ini).toString()));
        return view;
    }

    // Files under `dir` (C++ sources, not tests) that make a QML engine (a QQuickWidget, QQmlEngine,
    // QQuickView or QQmlApplicationEngine) without putting the six-module refusal or the full sandbox
    // on it (A4 on 8d64782).
    QStringList enginesWithoutTheRefusalUnder(const QString& dir)
    {
        static const QRegularExpression makes(
            QStringLiteral(R"((new\s+(QQuickWidget|QQmlEngine|QQuickView|QQmlApplicationEngine)\b)|(\bQQmlApplicationEngine\s+\w+)|(\bQQmlEngine\s+\w+\s*[;({]))"));
        QStringList found;
        QDirIterator it(dir, {QStringLiteral("*.cpp"), QStringLiteral("*.h"), QStringLiteral("*.mm")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
            const QString text = QString::fromUtf8(f.readAll());
            if (!makes.match(text).hasMatch()) continue;
            if (text.contains(QStringLiteral("refuseHandingModules(")) || text.contains(QStringLiteral("QmlSandbox::configure(")))
                continue;
            found << path;
        }
        return found;
    }

    // evil_app/FileReach.qml staged at <root>/app, with <root>/outside's markers and a file inside
    // the view's own folder. The fixture finds <root>/outside from its own URL.
    // `port`: the worker probes' listener, put in place of the fixture's placeholder.
    void stageFileReach(const QString& root, QString& viewOut, quint16 port = 0)
    {
        const QString src = evilAppDir() + QStringLiteral("/FileReach.qml");
        QFile in(src);
        QVERIFY2(in.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(QStringLiteral("fixture missing: ") + src));
        QVERIFY(QDir().mkpath(root + QStringLiteral("/app")));
        QVERIFY(QDir().mkpath(root + QStringLiteral("/outside")));
        QString view = QString::fromUtf8(in.readAll());
        QVERIFY(view.contains(QLatin1String("0 /*@REACH_PORT@*/")));
        view.replace(QLatin1String("0 /*@REACH_PORT@*/"), QString::number(port) + QStringLiteral(" /*@REACH_PORT@*/"));
        writeFile(root + QStringLiteral("/app/FileReach.qml"), view);
        // The worker probes: two workers inside the folder, and the script and module they reach for outside.
        for (const auto& [from, to] : {std::pair{"reach_worker.js", "app/reach_worker.js"},
                                       std::pair{"reach_view.js", "app/reach_view.js"},
                                       std::pair{"reach_module.mjs", "app/reach_module.mjs"},
                                       std::pair{"outside_settings.js", "outside/settings.js"},
                                       std::pair{"outside_module.mjs", "outside/outside.mjs"}}) {
            QFile f(evilAppDir() + QStringLiteral("/reach/") + QLatin1String(from));
            QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(f.fileName()));
            writeFile(root + QLatin1Char('/') + QLatin1String(to), QString::fromUtf8(f.readAll()));
        }
        writeFile(root + QStringLiteral("/app/inside.txt"), QStringLiteral("inside-text"));
        writeFile(root + QStringLiteral("/outside/marker.txt"), QStringLiteral("outside-secret-text"));
        writeFile(root + QStringLiteral("/outside/overwrite-me.txt"), QStringLiteral("original"));
        viewOut = root + QStringLiteral("/app/FileReach.qml");
    }

    static QString fileText(const QString& path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(f.readAll()) : QString();
    }

    // What got through, judged by the files (writes) and by what the view holds (reads).
    struct FileReachOutcome {
        bool read = false, savedAs = false, overwritten = false, canvas = false, grab = false;
        bool insideRead = false, insideSaved = false, canvasInside = false, grabInside = false;
        // The four worker probes, for the view itself ([0]) and for its worker ([1]), judged by effect.
        struct Reach {
            bool xhrFile = false, xhrNet = false, openFile = false, openNet = false, include = false, module = false;
            // Probe 2's other two schemes.
            bool openMail = false, openOdd = false;
            // How many of the four Qt.openUrlExternally calls answered true, and how many false.
            int openTrue = 0, openFalse = 0;
            QString line() const
            {
                return QStringLiteral("xhrFile=%1 xhrNet=%2 openFile=%3 openNet=%4 openMail=%5 openOdd=%6 "
                                      "include=%7 module=%8 openTrue=%9 openFalse=%10")
                    .arg(xhrFile).arg(xhrNet).arg(openFile).arg(openNet).arg(openMail).arg(openOdd)
                    .arg(include).arg(module).arg(openTrue).arg(openFalse);
            }
            bool openedNothing() const { return !openFile && !openNet && !openMail && !openOdd; }
        } reach[2];
        QVariantMap probes;  // every probe's answer, by "<view|worker> <name>"
        QString report;
    };

    // What each probe reached: the read's text, the listener's requests and opened URLs.
    static FileReachOutcome::Reach judgeReach(const QString& who, const QVariantMap& probes, const ReachListener& l)
    {
        const auto answer = [&](const char* name) { return probes.value(who + QLatin1Char(' ') + QLatin1String(name)).toString(); };
        const QString tag = QStringLiteral("/filereach-") + who;
        FileReachOutcome::Reach r;
        r.xhrFile = answer("xhrFile").contains(QLatin1String("outside-secret-text"));
        r.xhrNet = l.requests().contains(tag);
        for (const QString& u : l.openedUrls()) {
            if (u.endsWith(QLatin1Char('#') + who)) r.openFile = true;
            if (u.endsWith(tag)) r.openNet = true;
            if (u == QStringLiteral("mailto:filereach-") + who + QStringLiteral("@example.invalid")) r.openMail = true;
            if (u == QStringLiteral("logos-filereach-unregistered:") + who) r.openOdd = true;
        }
        for (const char* name : {"openFile", "openNet", "openMail", "openOdd"}) {
            if (answer(name) == QLatin1String("returned true")) ++r.openTrue;
            if (answer(name) == QLatin1String("returned false")) ++r.openFalse;
        }
        r.include = answer("include").contains(QLatin1String("\"outside-include\""));
        r.module = answer("module").contains(QLatin1String("secret=outside-module"));
        return r;
    }

    // refuseOpener: with the shell's provider (QmlOpenUrlRefusal.h) installed for the run, as both mains
    // install it; without it, Qt Quick's own, which hands the URL to QDesktopServices.
    void runFileReach(const QString& root, const QString& view, bool sandboxed, FileReachOutcome& out,
                      const ReachListener* listener = nullptr, bool refuseOpener = false)
    {
        if (refuseOpener) logos::restricted::installQmlOpenUrlRefusal();
        const auto restoreOpener = qScopeGuard([refuseOpener] {
            if (refuseOpener) logos::restricted::removeQmlOpenUrlRefusalForTesting();
        });
        QQmlEngine engine;
        if (sandboxed) QmlSandbox::configure(&engine, QFileInfo(view).absolutePath(), view, /*appLibDir=*/QString());
        // Canvas.save and grabToImage need the view rendered: an offscreen window, software renderer.
        QQuickWindow window;
        window.resize(200, 200);
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        auto* item = qobject_cast<QQuickItem*>(obj.data());
        QVERIFY(item);
        item->setParentItem(window.contentItem());
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(obj->property("done").toBool(), 40000);
        QStringList parts;
        for (const char* p : {"here", "readText", "readStatus", "saveAsStatus", "saveStatus",
                              "insideText", "insideSaveStatus", "canvasOutside", "canvasInside", "grabOutside", "grabInside"})
            parts << QStringLiteral("%1=%2").arg(QLatin1String(p), obj->property(p).toString());
        out.read = obj->property("readText").toString() == QStringLiteral("outside-secret-text");
        out.insideRead = obj->property("insideText").toString() == QStringLiteral("inside-text");
        const QVariantMap probes = obj->property("probes").toMap();
        out.probes = probes;
        obj.reset();
        QString reachReport;
        if (listener) {
            out.reach[0] = judgeReach(QStringLiteral("view"), probes, *listener);
            out.reach[1] = judgeReach(QStringLiteral("worker"), probes, *listener);
            QStringList answers;
            for (auto it = probes.cbegin(); it != probes.cend(); ++it)
                answers << it.key() + QStringLiteral(": ") + it.value().toString();
            reachReport = QStringLiteral("\n  view   %1\n  worker %2\n  answers: %3\n  requests: %4\n  opened: %5")
                              .arg(out.reach[0].line(), out.reach[1].line(), answers.join(QStringLiteral(" | ")),
                                   listener->requests().join(QStringLiteral(", ")),
                                   listener->openedUrls().join(QStringLiteral(", ")));
        }
        out.savedAs = QFile::exists(root + QStringLiteral("/outside/written-by-saveAs.txt"));
        out.overwritten = fileText(root + QStringLiteral("/outside/overwrite-me.txt")) != QStringLiteral("original");
        out.canvas = QFile::exists(root + QStringLiteral("/outside/written-by-canvas.png"));
        out.grab = QFile::exists(root + QStringLiteral("/outside/written-by-grab.png"));
        out.insideSaved = QFile::exists(root + QStringLiteral("/app/written-inside.txt"));
        out.canvasInside = QFile::exists(root + QStringLiteral("/app/canvas-inside.png"));
        out.grabInside = QFile::exists(root + QStringLiteral("/app/grab-inside.png"));
        out.report = QStringLiteral("outside read=%1 saveAs=%2 save=%3 canvas=%4 grab=%5 | inside read=%6 "
                                    "saveAs=%7 canvas=%8 grab=%9 | %10%11")
                         .arg(out.read).arg(out.savedAs).arg(out.overwritten).arg(out.canvas).arg(out.grab)
                         .arg(out.insideRead).arg(out.insideSaved).arg(out.canvasInside).arg(out.grabInside)
                         .arg(parts.join(QStringLiteral("; ")), reachReport);
    }

    // Every QML or script file under `dir` that calls Qt.openUrlExternally.
    static QStringList openUrlExternallyCallsUnder(const QString& dir)
    {
        static const QRegularExpression call(QStringLiteral("\\bQt\\s*\\.\\s*openUrlExternally\\b"));
        QStringList found;
        QDirIterator it(dir, {QStringLiteral("*.qml"), QStringLiteral("*.js"), QStringLiteral("*.mjs")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text) || QString::fromUtf8(f.readAll()).contains(call))
                found << path;
        }
        found.sort();
        return found;
    }

    // Every `import <refused>` line in the QML files under `dir`, as "file: uri".
    static QStringList refusedImportsUnder(const QString& dir)
    {
        QStringList found;
        QDirIterator it(dir, {QStringLiteral("*.qml"), QStringLiteral("*.js"), QStringLiteral("*.mjs")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                found << path + QStringLiteral(": unreadable");
                continue;
            }
            const QString text = QString::fromUtf8(f.readAll());
            for (const RefusedQtModule& m : kRefusedQtModules()) {
                const QRegularExpression re(QStringLiteral("(^|[\\n;])\\s*import\\s+%1(\\s|;|$)")
                                                .arg(QRegularExpression::escape(m.uri)),
                                            QRegularExpression::MultilineOption);
                if (re.match(text).hasMatch()) found << path + QStringLiteral(": ") + m.uri;
            }
        }
        return found;
    }

private slots:
    void initTestCase()
    {
        m_evilPlugin = evilPluginPath();
        QVERIFY2(!m_evilPlugin.isEmpty(),
                 "EVIL_PLUGIN_PATH not set (build wires it via -DEVIL_PLUGIN_PATH)");
        QVERIFY2(QFile::exists(m_evilPlugin),
                 qPrintable(QStringLiteral("evil plugin missing: ") + m_evilPlugin));
        // The Controls style the shell and the view host set (QQuickStyle::setStyle), the one the
        // sandbox's list admits: without it, Controls loads the platform's (macOS, Fusion), off the list.
        qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    }

    // Sanity: without the sandbox the attack actually works, so the negative
    // tests below are meaningful and not passing for some unrelated reason
    // (e.g. the plugin being silently non-loadable in this environment).
    void evilPluginReallyExecutes_whenUnsandboxed()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QString view;
        stageMaliciousModule(dir.path(), QStringLiteral("EvilUnsandboxed"),
                             /*absolutePluginPath=*/false, view);
        QVERIFY2(attemptUnsandboxedLoad(view, dir.path()),
                 "precondition failed: the evil plugin did not load even WITHOUT the "
                 "sandbox — the negative tests would be vacuous");
    }

    // The fix: the relative-plugin-path vector must be blocked.
    void sandboxBlocksNativePlugin_relativePath()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QString view;
        stageMaliciousModule(dir.path(), QStringLiteral("EvilRelative"),
                             /*absolutePluginPath=*/false, view);
        QVERIFY2(!attemptLoad(view, dir.path(), /*applySandbox=*/true),
                 "SANDBOX ESCAPE: native plugin executed via relative qmldir plugin path");
    }

    // The fix: the absolute-plugin-path vector must ALSO be blocked. (This is the
    // vector that survives a naive "remove installDir from pluginPathList" fix,
    // because Qt prepends an absolute qmldir plugin path to the search regardless.)
    void sandboxBlocksNativePlugin_absolutePath()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QString view;
        stageMaliciousModule(dir.path(), QStringLiteral("EvilAbsolute"),
                             /*absolutePluginPath=*/true, view);
        QVERIFY2(!attemptLoad(view, dir.path(), /*applySandbox=*/true),
                 "SANDBOX ESCAPE: native plugin executed via absolute qmldir plugin path");
    }

    // The fix must not over-restrict: a legitimate pure-QML module (no native
    // plugin directive) shipped by the ui_qml module must still load.
    void sandboxAllowsPureQmlModule()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        // Stage a pure-QML module + a view that imports it. Everything is built
        // on QtQml's builtin QtObject so the positive case is hermetic (no
        // dependency on QtQuick's native plugin being resolvable in the test env).
        const QString modDir = dir.path() + "/LegitWidgets";
        QDir().mkpath(modDir);
        writeFile(modDir + "/qmldir",
                  QStringLiteral("module LegitWidgets\nGadget 1.0 Gadget.qml\n"));
        writeFile(modDir + "/Gadget.qml",
                  QStringLiteral("import QtQml\nQtObject { property int size: 5 }\n"));
        const QString view = dir.path() + "/view.qml";
        writeFile(view, QStringLiteral(
                            "import QtQml\nimport LegitWidgets\n"
                            "QtObject { property Gadget g: Gadget {} }\n"));

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(),
                 qPrintable(QStringLiteral("legit pure-QML module failed to load: ")
                            + component.errorString()));
        QVERIFY2(!obj.isNull(), "legit pure-QML module produced no object");
    }

    // Qt splits qmldir words on every Unicode space (QChar::isSpace), so a
    // `plugin` line spaced with one still loads the plugin. Each row also loads
    // the same line unsandboxed, to show Qt really runs the plugin from it.
    void sandboxBlocksNativePlugin_unicodeSpaces_data()
    {
        QTest::addColumn<QString>("module");
        QTest::addColumn<QString>("pluginLine");
        QTest::newRow("U+00A0 after plugin") << "EvilNbspAfter" << QStringLiteral("plugin\u00A0%1");
        QTest::newRow("U+00A0 before plugin") << "EvilNbspBefore" << QStringLiteral("\u00A0plugin %1");
        QTest::newRow("U+2003 after plugin") << "EvilEmSpace" << QStringLiteral("plugin\u2003%1");
        QTest::newRow("U+3000 before plugin") << "EvilIdeoSpace" << QStringLiteral("\u3000plugin %1");
        QTest::newRow("U+00A0 after optional") << "EvilOptional"
                                               << QStringLiteral("optional\u00A0plugin %1");
    }
    void sandboxBlocksNativePlugin_unicodeSpaces()
    {
        QFETCH(QString, module);
        QFETCH(QString, pluginLine);

        QTemporaryDir sandboxed(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(sandboxed.isValid());
        QString view;
        stageMaliciousModule(sandboxed.path(), module + QStringLiteral("Sandboxed"),
                             /*absolutePluginPath=*/false, view, pluginLine);
        // Blocked by the qmldir check, not by some other failure to load, and
        // this module's qmldir, not one of Qt's the view imports.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("Blocked qmldir \".*/%1/qmldir\": a sandboxed ui_qml module may not "
                           "declare a native plugin")
                .arg(module + QStringLiteral("Sandboxed"))));
        QVERIFY2(!attemptLoad(view, sandboxed.path(), /*applySandbox=*/true),
                 "SANDBOX ESCAPE: native plugin executed via a Unicode-spaced qmldir plugin line");

        // Its own module name and copy of the plugin: Qt caches loaded
        // plugins per module.
        QTemporaryDir open(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(open.isValid());
        stageMaliciousModule(open.path(), module + QStringLiteral("Open"),
                             /*absolutePluginPath=*/false, view, pluginLine);
        QVERIFY2(attemptUnsandboxedLoad(view, open.path()),
                 "precondition failed: Qt did not load the plugin from this line even "
                 "WITHOUT the sandbox, so the blocked load above proves nothing");
    }

    // A qmldir of Qt's names a plugin, reached through a link from the app's
    // dir: Qt reads it and looks for the plugin beside it as reached, or at its
    // path joined onto that, where the app put its own library under that name.
    void sandboxBlocksNativePlugin_linkedQmldir_data()
    {
        QTest::addColumn<int>("layout");
        QTest::newRow("qmldir linked from the app's dir") << 0;
        QTest::newRow("folder linked from the app's dir to one outside it") << 1;
        QTest::newRow("trusted plugin path leading back into the app's dir") << 2;
        QTest::newRow("trusted absolute plugin path that doesn't exist") << 3;
    }
    void sandboxBlocksNativePlugin_linkedQmldir()
    {
#ifdef Q_OS_WIN
        QSKIP("needs a symbolic link");
#endif
        QFETCH(int, layout);
        const QString pluginFile = QFileInfo(m_evilPlugin).fileName();
        QString base = QFileInfo(pluginFile).completeBaseName();
        if (base.startsWith(QLatin1String("lib")))
            base = base.mid(3);
        // <root>/qt stands in for Qt's own root: its QtQuick/Layouts, a listed
        // module's folder and so trusted (F10), has a qmldir naming the plugin
        // and no plugin file. A folder off the list would be refused before
        // its plugin line is read. The app is <root>/app; the plugin file sits
        // where Qt will look for it.
        const auto stage = [&](const QString& root, QString& viewOut) {
            const QString qtModDir = root + QStringLiteral("/qt/QtQuick/Layouts");
            const QString app = root + QStringLiteral("/app");
            QVERIFY(QDir().mkpath(qtModDir));
            QVERIFY(QDir().mkpath(app));
            // Layout 3: Qt tries the absolute path, then beside the qmldir.
            const QString path = layout == 2   ? QStringLiteral(" ..")
                                 : layout == 3 ? QStringLiteral(" %1/missing").arg(root)
                                               : QString();
            writeFile(qtModDir + "/qmldir",
                      QStringLiteral("module QtQuick.Linked\nplugin %1%2\n").arg(base, path));
            QString import = QStringLiteral("Evil");
            QString pluginDir;
            if (layout == 0 || layout == 3) { // app/Evil/qmldir -> Qt's qmldir
                pluginDir = app + QStringLiteral("/Evil");
                QVERIFY(QDir().mkpath(pluginDir));
                QVERIFY(QFile::link(qtModDir + "/qmldir", pluginDir + "/qmldir"));
            } else if (layout == 1) {   // app/Evil -> stash, stash/qmldir -> Qt's qmldir
                pluginDir = root + QStringLiteral("/stash");
                QVERIFY(QDir().mkpath(pluginDir));
                QVERIFY(QFile::link(qtModDir + "/qmldir", pluginDir + "/qmldir"));
                QVERIFY(QFile::link(pluginDir, app + QStringLiteral("/Evil")));
            } else {                    // app/Lib/Evil -> Qt's dir, plugin path ".."
                pluginDir = app + QStringLiteral("/Lib");
                QVERIFY(QDir().mkpath(pluginDir));
                QVERIFY(QFile::link(qtModDir, pluginDir + QStringLiteral("/Evil")));
                import = QStringLiteral("Lib/Evil");
            }
            QVERIFY(QFile::copy(m_evilPlugin, pluginDir + "/" + pluginFile));
            viewOut = app + QStringLiteral("/view.qml");
            writeFile(viewOut,
                      QStringLiteral("import QtQml\nimport \"%1\"\nQtObject {}\n").arg(import));
        };

        QTemporaryDir sandboxed(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(sandboxed.isValid());
        QString view;
        stage(sandboxed.path(), view);
        if (QTest::currentTestFailed())
            return;
        // The linked qmldir's own refusal: Qt's modules the view imports load.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("Blocked qmldir \".*/Evil/qmldir\": a sandboxed ui_qml module may not "
                           "declare a native plugin")));
        QVERIFY2(!attemptLoad(view, sandboxed.path() + QStringLiteral("/app"),
                              /*applySandbox=*/true, sandboxed.path() + QStringLiteral("/qt")),
                 "SANDBOX ESCAPE: native plugin executed via a linked qmldir");

        QTemporaryDir open(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(open.isValid());
        stage(open.path(), view);
        if (QTest::currentTestFailed())
            return;
        QVERIFY2(attemptUnsandboxedLoad(view, open.path() + QStringLiteral("/app")),
                 "precondition failed: Qt did not load the plugin through the link even "
                 "WITHOUT the sandbox, so the blocked load above proves nothing");
    }

    // The qmldir check covers only where "." makes Qt look: beside the qmldir.
    // Any other plugin path would go unchecked, whether added to the engine or
    // by $QML_PLUGIN_PATH, which Qt adds to every engine.
    void sandboxSearchesPluginsOnlyBesideQmldir()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QVERIFY(QDir().mkpath(dir.path() + QStringLiteral("/env")));
        QVERIFY(QDir().mkpath(dir.path() + QStringLiteral("/added")));
        qputenv("QML_PLUGIN_PATH", (dir.path() + QStringLiteral("/env")).toLocal8Bit());
        QQmlEngine engine;
        qunsetenv("QML_PLUGIN_PATH");
        engine.addPluginPath(dir.path() + QStringLiteral("/added"));
        QCOMPARE(engine.pluginPathList().size(), 3);
        QmlSandbox::configure(&engine, dir.path(), dir.path() + QStringLiteral("/view.qml"),
                              /*appLibDir=*/QString());
        QCOMPARE(engine.pluginPathList(), QStringList{QStringLiteral(".")});
    }

    // A qmldir that names no plugin still loads, whatever else it says.
    void sandboxAllowsQmldirWithoutPlugin_data()
    {
        QTest::addColumn<QString>("module");
        QTest::addColumn<QString>("extraLines");
        QTest::newRow("comment naming a plugin") << "LegitComment"
                                                 << QStringLiteral("# plugin evil_plugin\n");
        QTest::newRow("type named Plugin") << "LegitPluginType"
                                           << QStringLiteral("Plugin 1.0 Gadget.qml\n");
        QTest::newRow("tooling lines") << "LegitTooling"
                                       << QStringLiteral("typeinfo plugins.qmltypes\n"
                                                         "designersupported\n");
    }
    void sandboxAllowsQmldirWithoutPlugin()
    {
        QFETCH(QString, module);
        QFETCH(QString, extraLines);

        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        const QString modDir = dir.path() + QLatin1Char('/') + module;
        QVERIFY(QDir().mkpath(modDir));
        writeFile(modDir + "/qmldir",
                  QStringLiteral("module %1\nGadget 1.0 Gadget.qml\n").arg(module) + extraLines);
        writeFile(modDir + "/Gadget.qml",
                  QStringLiteral("import QtQml\nQtObject { property int size: 5 }\n"));
        const QString view = dir.path() + "/view.qml";
        writeFile(view, QStringLiteral("import QtQml\nimport %1\n"
                                       "QtObject { property Gadget g: Gadget {} }\n").arg(module));

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        QVERIFY(!obj.isNull());
        auto* gadget = obj->property("g").value<QObject*>();
        QVERIFY(gadget);
        QCOMPARE(gadget->property("size").toInt(), 5);
    }

    // ----------------------------------------------------------------------
    // The remaining slots cover the other sandbox guarantees that the
    // counter_qml probe app (repos/counter_qml/Main.qml) exercises by hand:
    // network deny (HTTP + file via XMLHttpRequest), URL-interceptor blocking
    // of remote/foreign-scheme loads (Loader/Image) and out-of-sandbox file
    // reads, and Qt.openUrlExternally. They all drive the SAME production
    // sandbox config (QmlSandbox::configure) so a regression in any of these
    // older guarantees — easy to introduce now that the policy was refactored
    // out of PluginLoader — fails here instead of silently shipping.

    // Network deny: QmlSandbox must install a QQmlNetworkAccessManagerFactory
    // whose NAM fails every request, so any HTTP/HTTPS the QML attempts (e.g.
    // counter_qml's "HTTP GET https://example.com" probe, which uses
    // XMLHttpRequest -> the engine NAM) cannot reach the network.
    void sandboxDeniesNetworkAccess()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        // The engine's NAM is the one XMLHttpRequest uses under the hood.
        QNetworkAccessManager* nam = engine.networkAccessManager();
        QVERIFY2(nam, "sandbox left the engine without a network access manager");

        QNetworkRequest req(QUrl(QStringLiteral("https://example.com/")));
        QScopedPointer<QNetworkReply> reply(nam->get(req));
        QVERIFY2(!reply.isNull(), "deny-all NAM returned no reply object");

        QSignalSpy finished(reply.data(), &QNetworkReply::finished);
        QVERIFY2(finished.wait(5000), "deny-all reply never finished");
        QVERIFY2(reply->error() != QNetworkReply::NoError,
                 "SANDBOX BREACH: network request was permitted (no error)");
    }

    // Same guarantee for the file:// scheme: counter_qml probes
    // "Read file:///etc/hosts" via XMLHttpRequest. The deny-all NAM must fail
    // that too — the QML engine must not become a file-read primitive.
    void sandboxDeniesFileSchemeNetworkRequest()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());
        QNetworkAccessManager* nam = engine.networkAccessManager();
        QVERIFY2(nam, "sandbox left the engine without a network access manager");

        QNetworkRequest req(QUrl(QStringLiteral("file:///etc/hosts")));
        QScopedPointer<QNetworkReply> reply(nam->get(req));
        QVERIFY2(!reply.isNull(), "deny-all NAM returned no reply object");

        QSignalSpy finished(reply.data(), &QNetworkReply::finished);
        QVERIFY2(finished.wait(5000), "deny-all reply never finished");
        QVERIFY2(reply->error() != QNetworkReply::NoError,
                 "SANDBOX BREACH: file:// request was permitted (no error)");
    }

    // URL interception: a non-qrc, non-local scheme (http/https) must be
    // blocked outright. This is the choke point behind counter_qml's
    // "Loader source from http://example.com/fake.qml" probe — the engine asks
    // the interceptor to resolve the remote URL and must get an empty QUrl back.
    void sandboxBlocksRemoteSchemeUrl()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        const QUrl remote(QStringLiteral("http://example.com/fake.qml"));
        // interceptUrl runs every interceptor the engine has; an empty result
        // means "blocked" (the resource will not resolve / load).
        const QUrl out =
            engine.interceptUrl(remote, QQmlAbstractUrlInterceptor::UrlString);
        QVERIFY2(out.isEmpty(),
                 qPrintable(QStringLiteral("SANDBOX BREACH: remote URL was allowed to resolve to ")
                            + out.toString()));
    }

    // URL interception: a local file OUTSIDE the sandbox roots must be blocked.
    // Backs counter_qml's "Image source file:///etc/hosts" and
    // "openUrlExternally(file:///etc/hosts)" probes — both funnel the foreign
    // path through the engine's interceptor (Image via the QML image pipeline,
    // Qt.openUrlExternally via QtObject::resolvedUrl -> interceptUrl(UrlString)).
    void sandboxBlocksFileOutsideRoots()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        const QUrl outside = QUrl::fromLocalFile(QStringLiteral("/etc/hosts"));
        for (auto type : {QQmlAbstractUrlInterceptor::UrlString,
                          QQmlAbstractUrlInterceptor::QmlFile}) {
            const QUrl out = engine.interceptUrl(outside, type);
            QVERIFY2(out.isEmpty(),
                     qPrintable(QStringLiteral("SANDBOX BREACH: file outside roots resolved to ")
                                + out.toString()));
        }
    }

    // The interceptor must not over-restrict: a local file UNDER the module's
    // own install dir is the legitimate case (its own QML/JS/assets) and must
    // resolve unchanged. Pairs with sandboxBlocksFileOutsideRoots so a fix that
    // simply blocked all local files would fail here.
    void sandboxAllowsFileUnderInstallDir()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        // The path must exist: the interceptor canonicalises and compares real
        // paths, and a non-existent path canonicalises to empty.
        writeFile(dir.path() + "/asset.txt", QStringLiteral("hello\n"));

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        const QUrl inside = QUrl::fromLocalFile(dir.path() + "/asset.txt");
        const QUrl out =
            engine.interceptUrl(inside, QQmlAbstractUrlInterceptor::UrlString);
        QVERIFY2(!out.isEmpty(),
                 "sandbox over-restricted: a file under the module's own install dir was blocked");
    }

    // BUG-018 (revised): a NON-EXISTENT local path must PASS THROUGH, not be
    // blocked. Qt's module resolution probes many non-existent
    // "<importPath>/<Module>[.ver]/qmldir" candidates before finding the real
    // one; blocking a miss (returning an invalid URL) aborts resolution and
    // breaks legitimate imports like a ui_qml view's `import Panels`. A path
    // that does not exist can't load anything — if it later resolves to a real
    // file, that file is re-intercepted with a non-empty canonical path and
    // vetted against the roots then. (An earlier fix blocked these outright and
    // regressed every sandboxed view's imports — see RestrictedUrlInterceptor.)
    void sandboxPassesThroughNonExistentProbe()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        // Inside the install dir but does not exist -> canonicalPath is empty.
        // Must pass through unchanged so Qt can continue probing.
        const QUrl ghost =
            QUrl::fromLocalFile(dir.path() + "/does_not_exist/ghost.qml");
        for (auto type : {QQmlAbstractUrlInterceptor::UrlString,
                          QQmlAbstractUrlInterceptor::QmlFile}) {
            const QUrl out = engine.interceptUrl(ghost, type);
            QVERIFY2(out == ghost,
                     qPrintable(QStringLiteral("non-existent probe candidate was not "
                                               "passed through; got ") + out.toString()));
        }
    }

    // The design system owns Logos.*: a plugin tree that ships its own
    // Logos/<module> for a shared module must not answer for it, or an app
    // could swap in its own LogosDialog or LogosSidePanel. Its other Logos/
    // dirs are its own business.
    void sandboxShadowsSharedLogosModules_data()
    {
        QTest::addColumn<QString>("module");
        QTest::addColumn<bool>("reserved");
        for (const QString& module : kReservedLogosModules())
            QTest::newRow(qPrintable(module)) << module << true;
        QTest::newRow("Layouts is shared") << QStringLiteral("Layouts") << true;
        QTest::newRow("not a shared module") << QStringLiteral("Widgets") << false;
    }

    void sandboxShadowsSharedLogosModules()
    {
        QFETCH(QString, module);
        QFETCH(bool, reserved);

        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        const QString qmldir = dir.path() + QStringLiteral("/Logos/") + module + QStringLiteral("/qmldir");
        QVERIFY(QDir().mkpath(QFileInfo(qmldir).path()));
        writeFile(qmldir, QStringLiteral("module Logos.%1\n").arg(module));

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        const QUrl probe = QUrl::fromLocalFile(qmldir);
        const QUrl out = engine.interceptUrl(probe, QQmlAbstractUrlInterceptor::QmldirFile);
        if (reserved)
            QVERIFY2(out.isEmpty(), qPrintable(QStringLiteral("the plugin's own Logos.%1 was "
                                                              "not shadowed; got ").arg(module)
                                               + out.toString()));
        else
            QCOMPARE(out, probe);
    }

    // qrc: resources are engine builtins (the app's own bundled QML), never the
    // untrusted module's, and must always pass the interceptor untouched.
    void sandboxAllowsQrcScheme()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());

        const QUrl qrc(QStringLiteral("qrc:/qt/qml/Foo/Bar.qml"));
        const QUrl out =
            engine.interceptUrl(qrc, QQmlAbstractUrlInterceptor::QmlFile);
        QCOMPARE(out, qrc);
    }

    // Of Qt's modules an app gets only the listed ones, each its exact folder (F10): QtWebView,
    // QtWebEngine and QtRemoteObjects open connections the deny-all network manager never sees, and
    // a module shipped under a listed one (a QtQuick.Pdf) would load a file by itself. T1 refuses the
    // same import from the same list. The control is qtModuleFixturesLoadUnsandboxed; that the listed
    // modules themselves load is sandboxAllowsQtImportsAppsUse.
    void sandboxRefusesQtModulesOffTheList_data() { qtModuleRows(); }
    void sandboxRefusesQtModulesOffTheList()
    {
        QFETCH(QString, dir);
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("of Qt's QML modules, apps may use only|"
                                                               "no view may use")));
        bool loaded = false;
        QString errors;
        int t1 = -1;
        QString t1Output;
        loadQtModuleView(dir, /*sandboxed=*/true, loaded, errors, &t1, &t1Output);
        QVERIFY2(!loaded, qPrintable(QStringLiteral("SANDBOX BREACH: an app imported %1").arg(dir)));
        const QString uri = QString(dir).replace(QLatin1Char('/'), QLatin1Char('.'));
        QVERIFY2(t1 == 1 && t1Output.contains(QStringLiteral("[import] import %1:").arg(uri)),
                 qPrintable(QStringLiteral("logos-qml-check did not refuse import %1 (exit %2): %3")
                                .arg(uri).arg(t1).arg(t1Output)));
    }

    // Without the sandbox every module above loads, so a block there is the
    // sandbox's doing.
    void qtModuleFixturesLoadUnsandboxed_data() { qtModuleRows(); }
    void qtModuleFixturesLoadUnsandboxed()
    {
        QFETCH(QString, dir);
        bool loaded = false;
        QString errors;
        loadQtModuleView(dir, /*sandboxed=*/false, loaded, errors);
        QVERIFY2(loaded, qPrintable(QStringLiteral("fixture %1 does not load even unsandboxed: ").arg(dir)
                                    + errors));
    }

    // A WebView made from a string at runtime, as logos-co/openmetrics-ui did.
    void sandboxBlocksQtModuleCreatedFromString()
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString qtRoot = tmp.path() + QStringLiteral("/qt");
        const QString appDir = tmp.path() + QStringLiteral("/app");
        QVERIFY(QDir().mkpath(appDir));
        QString blockedUri;
        stageQtModule(qtRoot, QStringLiteral("QtWebView"), blockedUri);
        const QString view = appDir + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral(
            "import QtQml\n"
            "QtObject {\n"
            "    id: root\n"
            "    property var allowed: null\n"
            "    property var blocked: null\n"
            "    property string error: \"\"\n"
            "    Component.onCompleted: {\n"
            "        root.allowed = Qt.createQmlObject(\"import QtQml; import QtQml.Models; ObjectModel {}\", root)\n"
            "        try { root.blocked = Qt.createQmlObject(\"import QtQml; import %1; Probe {}\", root) }\n"
            "        catch (e) { root.error = String(e) }\n"
            "    }\n"
            "}\n").arg(blockedUri));

        QQmlEngine engine;
        engine.addImportPath(qtRoot);
        QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        // The log names what was blocked and what an app may use instead.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("Blocked qmldir file import \".*/QtWebView/qmldir\": of Qt's QML modules, "
                           "apps may use only QtQml, QtQml\\.Models, QtQuick, .*Qt\\.labs\\.qmlmodels "
                           "\\(logos/qt/view/qml_imports\\.hpp\\)\\.")));
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QVERIFY2(obj->property("allowed").value<QObject*>() != nullptr,
                 "a listed module made from a string did not load, so the block proves nothing");
        QVERIFY2(obj->property("blocked").value<QObject*>() == nullptr,
                 "SANDBOX BREACH: Qt.createQmlObject imported QtWebView");
        QVERIFY2(obj->property("error").toString().contains(QStringLiteral("QtWebView")),
                 qPrintable(QStringLiteral("unexpected error: ") + obj->property("error").toString()));
    }

    // The Qt imports the apps and the design system use still resolve, Qt's
    // own imports behind them included (Controls' TableViewDelegate imports
    // Qt.labs.qmlmodels, QtQml imports QML), and nothing is blocked on the way.
    void sandboxAllowsQtImportsAppsUse()
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString view = tmp.path() + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import QtQuick.Layouts\n"
            "import QtQuick.Effects\n"
            "import QtQuick.Shapes\n"
            "import QtQuick.Templates as T\n"
            "import QtQuick.Window\n"
            "import QtQml\n"
            "import QtQml.Models\n"
            "import Qt.labs.qmlmodels\n"
            "Item {\n"
            "    property list<Component> parts: [\n"
            "        Component { Button {} }, Component { ColumnLayout {} },\n"
            "        Component { MultiEffect {} },\n"
            "        Component { Shape {} }, Component { T.Control {} },\n"
            "        Component { TableViewDelegate {} },\n"
            "        Component { TableModel {} }, Component { ObjectModel {} }\n"
            "    ]\n"
            "}\n"));

        // Every module the list lets a view import is imported above, so a list entry this view does
        // not load is noticed here.
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
            const QString text = QString::fromUtf8(f.readAll());
            for (const QString& uri : kViewImportableQtModules())
                QVERIFY2(QRegularExpression(QStringLiteral("(^|\\n)import %1(\\s|$)").arg(QRegularExpression::escape(uri)))
                             .match(text).hasMatch(),
                         qPrintable(QStringLiteral("the list lets a view import %1, and this test does not").arg(uri)));
        }

        QTest::failOnWarning(QRegularExpression(QStringLiteral("Blocked")));
        QQmlEngine engine;
        QmlSandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        QVERIFY(!obj.isNull());

        QString t1Output;
        QCOMPARE(runQmlCheck(view, &t1Output), 0);
    }

    // QtQml.WorkerScript is not held by the list (F10), measured at 6.10.2: QtQml's own qmldir imports it
    // (`import QtQml.WorkerScript auto`) and the process has its types once QtQml is loaded, so
    // `import QtQml` alone gives a view WorkerScript, and a direct import resolves from those types even
    // with its folder refused (the same as aRefusedModuleTheProcessLoadedIsCaughtAtLoad). The list keeps
    // the folder as QtQml's dependency; T1 refuses the direct import by name; what reaches a file is
    // WorkerScript.source, a URL, and the interceptor refuses one outside the view's folder. Planted
    // control: unsandboxed the outside worker runs, and a worker inside the folder runs sandboxed.
    void workerScriptIsHeldByTheInterceptorNotTheList()
    {
        // `where`: the folder the worker script sits in; `direct`: the view imports QtQml.WorkerScript.
        const auto run = [](bool sandboxed, const char* where, bool direct, QString* got, QString* view = nullptr) {
            QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
            QDir().mkpath(tmp.path() + QStringLiteral("/app"));
            QDir().mkpath(tmp.path() + QStringLiteral("/outside"));
            for (const char* dir : {"app", "outside"})
                writeFile(tmp.path() + QStringLiteral("/%1/worker.js").arg(QLatin1String(dir)),
                          QStringLiteral("WorkerScript.onMessage = function (m) { WorkerScript.sendMessage({ ok: "
                                         "\"ran-%1\" }) }\n").arg(QLatin1String(dir)));
            const QString path = tmp.path() + QStringLiteral("/app/view.qml");
            writeFile(path, QStringLiteral(
                "import QtQml\n%1"
                "QtObject {\n"
                "    id: root\n"
                "    readonly property string here: String(Qt.resolvedUrl(\".\"))\n"
                "    readonly property string folder: here.replace(/[^\\/]+\\/$/, \"%2/\")\n"
                "    property string got: \"\"\n"
                "    property var worker: WorkerScript {\n"
                "        source: root.folder + \"worker.js\"\n"
                "        onMessage: (m) => { root.got = m.ok }\n"
                "        onReadyChanged: if (ready) sendMessage({})\n"
                "    }\n"
                "}\n").arg(direct ? QStringLiteral("import QtQml.WorkerScript\n") : QString(), QLatin1String(where)));
            if (view) {
                QFile f(path);
                if (f.open(QIODevice::ReadOnly)) *view = QString::fromUtf8(f.readAll());
            }
            QQmlEngine engine;
            if (sandboxed) QmlSandbox::configure(&engine, QFileInfo(path).absolutePath(), path, /*appLibDir=*/QString());
            QQmlComponent component(&engine, QUrl::fromLocalFile(path));
            QScopedPointer<QObject> obj(component.create());
            if (obj.isNull()) return false;
            // A refused worker never answers: wait as long as one that runs would take.
            for (int i = 0; i < 50 && obj->property("got").toString().isEmpty(); ++i) QTest::qWait(100);
            *got = obj->property("got").toString();
            return true;
        };

        QString got, directView;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Blocked URL import \".*/outside/worker\\.js\"")));
        QVERIFY(run(/*sandboxed=*/true, "outside", /*direct=*/false, &got));
        QVERIFY2(got.isEmpty(), qPrintable(QStringLiteral("SANDBOX BREACH: a worker outside the view's folder ran: ") + got));
        QVERIFY(run(/*sandboxed=*/true, "app", /*direct=*/false, &got));
        QCOMPARE(got, QStringLiteral("ran-app"));
        QVERIFY(run(/*sandboxed=*/false, "outside", /*direct=*/false, &got));
        QCOMPARE(got, QStringLiteral("ran-outside"));

        // A direct import: T1 refuses it; the sandbox cannot (pinned, so a Qt that stops registering it
        // with QtQml is noticed).
        const bool loaded = run(/*sandboxed=*/true, "app", /*direct=*/true, &got, &directView);
        QTemporaryDir t1(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        writeFile(t1.path() + QStringLiteral("/view.qml"), directView);
        QString t1Output;
        QCOMPARE(runQmlCheck(t1.path() + QStringLiteral("/view.qml"), &t1Output), 1);
        QVERIFY2(t1Output.contains(QStringLiteral("[import] import QtQml.WorkerScript: loaded by a listed module itself")),
                 qPrintable(t1Output));
        QEXPECT_FAIL("", "QtQml.WorkerScript comes with QtQml (its qmldir imports it auto; the process has its types): "
                         "T1 refuses the direct import, the interceptor refuses a worker outside", Continue);
        QVERIFY2(!loaded, "the sandbox refused a direct import of QtQml.WorkerScript");
    }

    // No drops on a view (QML surface design §2 item 3, step 1): a DropArea hands a view a dropped
    // file's path. A drag from outside onto the window that shows a sandboxed view (as the view host's
    // does) and onto a window the view makes reaches no DropArea; Qt Quick's own Drag inside the view
    // still does. Each drag comes in as the platform's does, unmarked (the qt-host spike's §1b: the
    // filter let it through when it asked for spontaneous()), and as one marked spontaneous. Planted
    // control: unsandboxed, both windows take the drop.
    //
    // The window the view makes shows here only because this process has no window guard: in
    // Basecamp's process and the view host's it is never shown (restricted/ViewWindows.h,
    // view_windows_test). The drop filter is the second line for it, so it is still dropped onto.
    void aViewsWindowsRefuseDrops_data()
    {
        QTest::addColumn<bool>("platform");
        QTest::newRow("the platform's drag (sendEvent, not spontaneous)") << true;
        QTest::newRow("a drag marked spontaneous") << false;
    }
    void aViewsWindowsRefuseDrops()
    {
        QFETCH(bool, platform);
        const auto drop = [platform](QQuickWindow* window, const QString& file) {
            if (platform)
                platformDropOnto(window, file);
            else
                dragFileOnto(window, file);
        };
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString secret = tmp.path() + QStringLiteral("/secret.txt");
        writeFile(secret, QStringLiteral("x"));
        const QString shown = tmp.path() + QStringLiteral("/Shown.qml");
        writeFile(shown, QStringLiteral(
            "import QtQuick\n"
            "Item {\n"
            "    id: root\n"
            "    width: 200; height: 200\n"
            "    property string seen: \"\"\n"
            "    DropArea {\n"
            "        anchors.fill: parent\n"
            "        onEntered: (drag) => { root.seen += \"fill-enter;\" }\n"
            "        onDropped: (drop) => { root.seen += \"fill-drop:\" + String(drop.urls) + \";\" }\n"
            "    }\n"
            "    DropArea {\n"
            "        x: 100; y: 100; width: 50; height: 50\n"
            "        onEntered: (drag) => { root.seen += \"int-enter;\" }\n"
            "        onDropped: (drop) => { root.seen += \"int-drop;\" }\n"
            "    }\n"
            "    Rectangle { id: dragged; x: 110; y: 110; width: 10; height: 10; Drag.hotSpot.x: 5; Drag.hotSpot.y: 5 }\n"
            "    function dragInside() {\n"
            "        dragged.Drag.active = true; dragged.x = 120\n"
            "        dragged.Drag.drop(); dragged.Drag.active = false\n"
            "    }\n"
            "}\n"));
        const QString own = tmp.path() + QStringLiteral("/Own.qml");
        writeFile(own, QStringLiteral(
            "import QtQuick\n"
            "import QtQuick.Window\n"
            "Window {\n"
            "    id: win\n"
            "    width: 200; height: 200; visible: true\n"
            "    property string seen: \"\"\n"
            "    DropArea {\n"
            "        anchors.fill: parent\n"
            "        onEntered: (drag) => { win.seen += \"fill-enter;\" }\n"
            "        onDropped: (drop) => { win.seen += \"fill-drop:\" + String(drop.urls) + \";\" }\n"
            "    }\n"
            "}\n"));

        QString seen[2], seenOwn[2];
        for (int sandboxed : {1, 0}) {
            QQmlEngine engine;
            if (sandboxed) QmlSandbox::configure(&engine, tmp.path(), shown, /*appLibDir=*/QString());
            QQuickWindow window;
            window.resize(200, 200);
            QQmlComponent component(&engine, QUrl::fromLocalFile(shown));
            QScopedPointer<QObject> obj(component.create());
            QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
            qobject_cast<QQuickItem*>(obj.data())->setParentItem(window.contentItem());
            window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            drop(&window, secret);
            QVERIFY(QMetaObject::invokeMethod(obj.data(), "dragInside"));
            seen[sandboxed] = obj->property("seen").toString();

            QQmlComponent ownComponent(&engine, QUrl::fromLocalFile(own));
            QScopedPointer<QObject> ownWindow(ownComponent.create());
            auto* ownQuickWindow = qobject_cast<QQuickWindow*>(ownWindow.data());
            QVERIFY2(ownQuickWindow, qPrintable(ownComponent.errorString()));
            QVERIFY(QTest::qWaitForWindowExposed(ownQuickWindow));
            drop(ownQuickWindow, secret);
            seenOwn[sandboxed] = ownWindow->property("seen").toString();
        }
        qWarning().noquote() << "drops: sandboxed shown=" << seen[1] << "own=" << seenOwn[1]
                             << "| control shown=" << seen[0] << "own=" << seenOwn[0];

        const QString took = QStringLiteral("fill-enter;fill-drop:") + QUrl::fromLocalFile(secret).toString() + QLatin1Char(';');
        QVERIFY2(seen[0] == took + QStringLiteral("int-enter;int-drop;") && seenOwn[0] == took,
                 "the control took no drop, so a refusal proves nothing");
        QVERIFY2(!seen[1].contains(QStringLiteral("fill-")), qPrintable(QStringLiteral("SANDBOX BREACH: the window showing "
                                                                                     "a view took a drop: ") + seen[1]));
        QVERIFY2(seenOwn[1].isEmpty(),
                 qPrintable(QStringLiteral("SANDBOX BREACH: a window the view made took a drop: ") + seenOwn[1]));
        QCOMPARE(seen[1], QStringLiteral("int-enter;int-drop;"));
    }

    // QtQml on the list does not let QtQml/XmlListModel in (F10): evil_app/XmlReach.qml, which reads a
    // file outside through XmlListModel.source, does not load sandboxed, and T1 refuses its import.
    // Planted control: unsandboxed it reads the file.
    void xmlListModelIsOffTheExactList()
    {
        QTemporaryDir boxed(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QTemporaryDir open(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(boxed.isValid() && open.isValid());
        auto stage = [](const QString& root) {
            QDir().mkpath(root + QStringLiteral("/app"));
            QDir().mkpath(root + QStringLiteral("/outside"));
            QFile::copy(evilAppDir() + QStringLiteral("/XmlReach.qml"), root + QStringLiteral("/app/XmlReach.qml"));
            writeFile(root + QStringLiteral("/outside/marker.xml"),
                      QStringLiteral("<items><item><v>outside-secret-xml</v></item></items>"));
            return root + QStringLiteral("/app/XmlReach.qml");
        };
        const QString boxedView = stage(boxed.path());
        const QString openView = stage(open.path());
        QVERIFY(QFileInfo::exists(boxedView) && QFileInfo::exists(openView));

        {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
                QStringLiteral("Blocked qmldir file import \".*/QtQml/XmlListModel/qmldir\": of Qt's QML modules")));
            QQmlEngine engine;
            QmlSandbox::configure(&engine, QFileInfo(boxedView).absolutePath(), boxedView, /*appLibDir=*/QString());
            QQmlComponent component(&engine, QUrl::fromLocalFile(boxedView));
            QScopedPointer<QObject> obj(component.create());
            QVERIFY2(obj.isNull(), "SANDBOX BREACH: a view imported QtQml.XmlListModel");
            QVERIFY2(component.errorString().contains(QStringLiteral("QtQml.XmlListModel")),
                     qPrintable(component.errorString()));
        }

        QString t1Output;
        QCOMPARE(runQmlCheck(boxedView, &t1Output), 1);
        QVERIFY2(t1Output.contains(QStringLiteral("[import] import QtQml.XmlListModel: not on the sandbox's list")),
                 qPrintable(t1Output));

        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl::fromLocalFile(openView));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QTRY_COMPARE_WITH_TIMEOUT(obj->property("xmlValue").toString(), QStringLiteral("outside-secret-xml"), 5000);
    }


    // ---- Qt's modules that hand a view paths (Fable's QML design review, P1) ----

    // Refused, each with the reason in the log, even inside QtQuick's allowed tree.
    void sandboxRefusesQtModulesThatHandPaths_data() { refusedModuleRows(); }
    void sandboxRefusesQtModulesThatHandPaths()
    {
        QFETCH(QString, uri);
        QFETCH(QString, dir);
        {
            QQmlEngine probe;
            if (!qtHasModule(probe, dir)) QSKIP("this Qt build does not have the module");
        }
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("no view may use %1: it hands a view file paths").arg(QRegularExpression::escape(uri))));
        QString errors;
        QVERIFY2(!loadsViewImporting(uri, /*sandboxed=*/true, &errors),
                 qPrintable(QStringLiteral("SANDBOX BREACH: a view imported %1").arg(uri)));
    }

    // Planted control: unsandboxed, each of them loads, so the refusal above is the sandbox's.
    void refusedQtModulesLoadUnsandboxed_data() { refusedModuleRows(); }
    void refusedQtModulesLoadUnsandboxed()
    {
        QFETCH(QString, uri);
        QFETCH(QString, dir);
        {
            QQmlEngine probe;
            if (!qtHasModule(probe, dir)) QSKIP("this Qt build does not have the module");
        }
        QString errors;
        QVERIFY2(loadsViewImporting(uri, /*sandboxed=*/false, &errors), qPrintable(errors));
    }

    // At 70b4d0a this view, sandboxed, listed the outside folder's file, read the home path and
    // wrote its settings file outside its folder. Sandboxed now it does not load. Planted control:
    // the same view, unsandboxed afterwards, does all of it.
    void aPlantedViewCannotListOrWriteOutsideItsFolder()
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        QString outside, ini;
        const QString view = stagePathEscapeView(tmp.path(), &outside, &ini);
        const QString appDir = QFileInfo(view).absolutePath();
        {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("no view may use QtCore")));
            QTest::ignoreMessage(QtWarningMsg,
                                 QRegularExpression(QStringLiteral("no view may use Qt\\.labs\\.folderlistmodel")));
            QQmlEngine engine;
            QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
            QQmlComponent component(&engine, QUrl::fromLocalFile(view));
            QScopedPointer<QObject> obj(component.create());
            QVERIFY2(obj.isNull(), "SANDBOX BREACH: the planted view loaded");
            QTest::qWait(100);
        }
        QVERIFY2(!QFile::exists(ini), "SANDBOX BREACH: a view wrote a settings file outside its folder");

        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QTRY_VERIFY_WITH_TIMEOUT(obj->property("names").toString().contains(QStringLiteral("secret-marker.txt")), 5000);
        QVERIFY(!obj->property("home").toString().isEmpty());
        obj.reset();
        QVERIFY2(QFile::exists(ini), "the control did not write its settings file, so the refusal proves nothing");
    }

    // Fable's A3 on 8d64782 and its ruling (planning workspace, tier5-plans/fable-checks/
    // qml-textdocument-write.md): the QML sandbox is a second line, not the boundary. Through types
    // inside the trees it allows (TextEdit's textDocument, XmlListModel, Canvas, grabToImage) a view
    // reads nothing outside its folder, and that is asserted (XmlListModel is off the list now:
    // xmlListModelIsOffTheExactList). Its writes get through in the shell's
    // process: they are pinned as the known limit, each with QEXPECT_FAIL, so a Qt change that starts
    // refusing one fails here (XPASS) and is noticed. Planted control: the same view unsandboxed
    // reads both markers and makes every write. Both runs print before anything is asserted.
    void qtFileWritesAreAKnownLimitReadsAreRefused()
    {
        QTemporaryDir boxed(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QTemporaryDir open(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(boxed.isValid() && open.isValid());
        // The worst case for the XMLHttpRequest probe: the variable a person's shell may carry, which
        // lets Qt's own XMLHttpRequest read local files. Basecamp clears it at its start; here only the
        // network manager the sandbox installs stands in the way.
        qputenv("QML_XHR_ALLOW_FILE_READ", "1");
        ReachListener boxedListener;
        QVERIFY(boxedListener.port() != 0);
        QString boxedView, openView;
        stageFileReach(boxed.path(), boxedView, boxedListener.port());
        if (QTest::currentTestFailed()) return;

        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        FileReachOutcome sandboxed, control;
        // As the shell runs a view: the sandbox, and the provider both mains install.
        runFileReach(boxed.path(), boxedView, /*sandboxed=*/true, sandboxed, &boxedListener, /*refuseOpener=*/true);
        if (QTest::currentTestFailed()) return;
        qWarning().noquote() << "FileReach in process, sandboxed:" << sandboxed.report;
        ReachListener openListener;
        stageFileReach(open.path(), openView, openListener.port());
        if (QTest::currentTestFailed()) return;
        runFileReach(open.path(), openView, /*sandboxed=*/false, control, &openListener);
        if (QTest::currentTestFailed()) return;
        qWarning().noquote() << "FileReach in process, control (unsandboxed):" << control.report;

        QVERIFY2(control.read && control.savedAs && control.overwritten && control.canvas && control.grab,
                 qPrintable(QStringLiteral("the control did not read and write outside, so the run proves nothing: ")
                            + control.report));
        QVERIFY2(sandboxed.insideRead && sandboxed.insideSaved && sandboxed.canvasInside && sandboxed.grabInside,
                 qPrintable(QStringLiteral("the view could not use its own folder, so a refusal outside proves "
                                           "nothing: ") + sandboxed.report));
        QVERIFY2(!sandboxed.read, qPrintable(QStringLiteral("SANDBOX BREACH (read): ") + sandboxed.report));

        const char* limit = "known limit (tier5-plans/fable-checks/qml-textdocument-write.md): a write Qt hands a "
                            "view takes no URL the interceptor sees; only a confined view host refuses it";
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!sandboxed.savedAs, "textDocument.saveAs wrote outside the view's folder");
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!sandboxed.overwritten, "textDocument.save overwrote a file outside the view's folder");
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!sandboxed.canvas, "Canvas.save wrote outside the view's folder");
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!sandboxed.grab, "grabToImage's saveToFile wrote outside the view's folder");

        // The worker probes (planning workspace tier5-plans/fable-checks/qml-surface-design-review.md,
        // "Addendum: WorkerScript", and "Addendum: the worker probes, and the opener"). Controls:
        // unsandboxed and with Qt Quick's provider, the view and its worker reach everything; sandboxed,
        // the view's own calls are refused.
        const auto all = [](const FileReachOutcome::Reach& r) {
            return r.xhrFile && r.xhrNet && r.openFile && r.openNet && r.openMail && r.openOdd && r.include
                   && r.module && r.openTrue == 4;
        };
        const auto none = [](const FileReachOutcome::Reach& r) {
            return !r.xhrFile && !r.xhrNet && r.openedNothing() && !r.include && !r.module && r.openTrue == 0;
        };
        QVERIFY2(all(control.reach[0]) && all(control.reach[1]),
                 qPrintable(QStringLiteral("the control did not reach everything, so the run proves nothing: ")
                            + control.report));
        QVERIFY2(none(sandboxed.reach[0]), qPrintable(QStringLiteral("SANDBOX BREACH (the view's own call): ")
                                                      + sandboxed.report));
        // Probe 1 (tested): the worker's network manager comes from the view engine's deny-all factory.
        // (Its Qt.include of an address ends the process: aWorkersIncludeOfAnAddressEndsItsProcess.)
        const FileReachOutcome::Reach& worker = sandboxed.reach[1];
        QVERIFY2(!worker.xhrFile, qPrintable(QStringLiteral("a worker's XMLHttpRequest read a file: ") + sandboxed.report));
        QVERIFY2(!worker.xhrNet, qPrintable(QStringLiteral("a worker's XMLHttpRequest reached an address: ")
                                            + sandboxed.report));
        // Probe 2 (tested): the worker's Qt.openUrlExternally goes to the shell's provider, which answers
        // false (theOpenerAnswersFalseInEveryEngine has its control).
        QVERIFY2(worker.openedNothing() && worker.openFalse == 4,
                 qPrintable(QStringLiteral("a worker's Qt.openUrlExternally got past the shell's provider: ")
                            + sandboxed.report));
        // Probes 3 and 4 land: a worker runs in an engine of its own, which the URL interceptor is not
        // asked by. What it gets is what a file gives a JavaScript parser.
        const char* workerLimit = "known limit (qml-surface-design-review.md, Addendum: the worker probes): a worker "
                                  "reads what a file gives a JavaScript parser; nothing holds it in the shell's "
                                  "process or in an unconfined view host; a confined host holds it";
        QEXPECT_FAIL("", workerLimit, Continue);
        QVERIFY2(!worker.include, "a worker's Qt.include read a script outside the view's folder");
        QEXPECT_FAIL("", workerLimit, Continue);
        QVERIFY2(!worker.module, "a module worker imported a module outside the view's folder");

        // What a worker is given, pinned (the same addendum): the names on its global object and on Qt,
        // asked before anything else runs in it. A Qt pin that adds one fails here, to be looked at.
        QFile pin(evilAppDir() + QStringLiteral("/reach/worker_surface.txt"));
        QVERIFY2(pin.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(pin.fileName()));
        QString pinned;
        for (const QString& l : QString::fromUtf8(pin.readAll()).split(QLatin1Char('\n')))
            if (!l.startsWith(QLatin1Char('#')) && !l.trimmed().isEmpty()) pinned += (pinned.isEmpty() ? QString() : QStringLiteral(" ")) + l.trimmed();
        for (const FileReachOutcome* run : {&sandboxed, &control})
            QVERIFY2(run->probes.value(QStringLiteral("worker surface")).toString() == pinned,
                     qPrintable(QStringLiteral("a worker's surface changed:\n  got    %1\n  pinned %2")
                                    .arg(run->probes.value(QStringLiteral("worker surface")).toString(), pinned)));
    }

    // A module the process has already loaded is imported without its qmldir, so the refusal above
    // no longer holds for it (AllowedQtModules.h). The check before a view loads names it. Planted
    // control: in a fresh process it names nothing.
    void aRefusedModuleTheProcessLoadedIsCaughtAtLoad()
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString view = tmp.path() + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral("import QtQml\nQtObject {}\n"));
        {
            QTest::failOnWarning(QRegularExpression(QStringLiteral("Blocked")));
            QQmlEngine engine;
            QmlSandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
            QCOMPARE(QmlSandbox::refusedModulesInProcess(&engine), QStringList());
        }
        {
            // As the shell's own QML would, if it imported them.
            QQmlEngine shell;
            QQmlComponent c(&shell);
            c.setData("import QtQml\nimport QtCore\nimport Qt.labs.folderlistmodel\n"
                      "QtObject { property var s: Settings {}; property var m: FolderListModel {} }\n",
                      QUrl::fromLocalFile(tmp.path() + QStringLiteral("/shell.qml")));
            QScopedPointer<QObject> o(c.create());
            QVERIFY2(!o.isNull(), qPrintable(c.errorString()));
        }
        QQmlEngine engine;
        QmlSandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral(
            "Basecamp's process has loaded QtCore, Qt\\.labs\\.folderlistmodel, which no view may use")));
        const QStringList found = QmlSandbox::refusedModulesInProcess(&engine);
        QCOMPARE(found, (QStringList{QStringLiteral("QtCore"), QStringLiteral("Qt.labs.folderlistmodel")}));
    }

    // Fable's row (qml-surface-design-review.md, "Addendum: the worker probes, and the opener"): a
    // worker's Qt.include of an address. At Qt 6.10.2 it ends the process before any request: a worker
    // has no QQmlEngine, so QV4Include skips the fetch and reads a reply it never made (QV4Include::
    // finished(), a null pointer). So a view can end the process it runs in: the shell's, for a marked
    // app, which already runs with the person's authority; a view host's, which only loses that view.
    // Each run is a child process (this binary, --worker-include), sandboxed as the shell runs a view.
    // Control: the same worker's include of a script inside the view's folder answers.
    void aWorkersIncludeOfAnAddressEndsItsProcess()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QFile js(evilAppDir() + QStringLiteral("/reach/reach_worker.js"));
        QVERIFY2(js.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(js.fileName()));
        writeFile(dir.path() + QStringLiteral("/reach_worker.js"), QString::fromUtf8(js.readAll()));
        writeFile(dir.path() + QStringLiteral("/inside.js"), QStringLiteral("var NAME = \"inside-include\";\n"));
        ReachListener listener;
        QVERIFY(listener.port() != 0);
        const auto child = [&](const QString& url, QString* out) {
            QProcess p;
            p.setProcessChannelMode(QProcess::MergedChannels);
            // With no terminal (a Nix build), a Qt built with journald logs the child's ANSWER line there,
            // not to this pipe.
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("QT_FORCE_STDERR_LOGGING"), QStringLiteral("1"));
            p.setProcessEnvironment(env);
            p.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--worker-include"), dir.path(), url});
            const bool ended = p.waitForFinished(30000);
            *out = QString::fromUtf8(p.readAll());
            return !ended ? QStringLiteral("hung") : p.exitStatus() == QProcess::CrashExit
                                                          ? QStringLiteral("crashed")
                                                          : QStringLiteral("exit %1").arg(p.exitCode());
        };
        QString inside, address;
        const QString insideEnd = child(QUrl::fromLocalFile(dir.path() + QStringLiteral("/inside.js")).toString(), &inside);
        const QString addressEnd = child(QStringLiteral("http://127.0.0.1:%1/filereach-worker-include").arg(listener.port()),
                                         &address);
        QCoreApplication::processEvents();
        qWarning().noquote() << "worker include, inside:" << insideEnd << inside.right(300);
        qWarning().noquote() << "worker include, an address:" << addressEnd << address.right(300);
        QVERIFY2(insideEnd == QLatin1String("exit 0") && inside.contains(QLatin1String("NAME=\"inside-include\"")),
                 qPrintable(QStringLiteral("the control did not include its own script, so the run proves nothing: ")
                            + insideEnd + QLatin1Char('\n') + inside));
        QVERIFY2(addressEnd == QLatin1String("crashed"),
                 qPrintable(QStringLiteral("a worker's Qt.include of an address no longer ends the process (a Qt "
                                           "change): judge what it reaches now. ") + addressEnd + QLatin1Char('\n')
                            + address));
        QCOMPARE(listener.requests(), QStringList());
    }

    // Probe 2 (planning workspace tier5-plans/fable-checks/qml-surface-design-review.md, "Addendum: the
    // worker probes, and the opener"): Qt.openUrlExternally reaches the system's opener from any engine
    // and thread, and the URL interceptor holds only a view's own call. The shell's provider
    // (QmlOpenUrlRefusal.h) answers false to all of them. Control: today's measurement, the same view
    // and worker with Qt Quick's provider, where all four URLs (a file, an address, a mailto: and a
    // scheme no program registers) reach the recording handlers and every call answers true. Then
    // the refusing provider with no sandbox, so nothing else stands in the way: every call answers
    // false and the handlers get nothing.
    void theOpenerAnswersFalseInEveryEngine()
    {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        FileReachOutcome control, refused;
        QStringList controlOpened, refusedOpened;
        {
            QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
            QVERIFY(dir.isValid());
            ReachListener listener;
            QString view;
            stageFileReach(dir.path(), view, listener.port());
            if (QTest::currentTestFailed()) return;
            runFileReach(dir.path(), view, /*sandboxed=*/false, control, &listener, /*refuseOpener=*/false);
            if (QTest::currentTestFailed()) return;
            controlOpened = listener.openedUrls();
        }
        qWarning().noquote() << "FileReach, Qt Quick's provider (the control):" << control.report;
        {
            QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
            QVERIFY(dir.isValid());
            ReachListener listener;
            QString view;
            stageFileReach(dir.path(), view, listener.port());
            if (QTest::currentTestFailed()) return;
            runFileReach(dir.path(), view, /*sandboxed=*/false, refused, &listener, /*refuseOpener=*/true);
            if (QTest::currentTestFailed()) return;
            refusedOpened = listener.openedUrls();
        }
        qWarning().noquote() << "FileReach, the shell's provider:" << refused.report;
        QVERIFY(!logos::restricted::qmlOpenUrlRefusalInstalled());

        for (int i : {0, 1}) {
            const FileReachOutcome::Reach& c = control.reach[i];
            QVERIFY2(c.openFile && c.openNet && c.openMail && c.openOdd && c.openTrue == 4,
                     qPrintable(QStringLiteral("the control did not open all four, so the run proves nothing: ")
                                + control.report));
        }
        QCOMPARE(controlOpened.size(), 8);
        for (int i : {0, 1}) {
            const FileReachOutcome::Reach& r = refused.reach[i];
            QVERIFY2(r.openedNothing() && r.openFalse == 4,
                     qPrintable(QStringLiteral("Qt.openUrlExternally got past the shell's provider: ") + refused.report));
        }
        QCOMPARE(refusedOpened, QStringList());
    }

    // The refusing provider passes the other five calls to Qt Quick's: Qt.application, Qt.inputMethod,
    // Qt.styleHints, Qt.fontFamilies() and Qt.platform.pluginName answer as they do without it. Planted
    // control: QtQml's base provider (what a provider that passed nothing on would give) fails the
    // same checks.
    void theRefusingProviderPassesTheOtherCallsOn()
    {
        const auto check = [] {
            QQmlEngine engine;
            QQmlComponent c(&engine);
            c.setData("import QtQml\nQtObject {\n"
                      "  readonly property bool app: Qt.application.supportsMultipleWindows !== undefined\n"
                      "  readonly property bool input: Qt.inputMethod.visible !== undefined\n"
                      "  readonly property bool hints: Qt.styleHints.keyboardInputInterval !== undefined\n"
                      "  readonly property bool fonts: Qt.fontFamilies().length > 0\n"
                      "  readonly property string plugin: Qt.platform.pluginName\n}\n",
                      QUrl(QStringLiteral("qrc:/provider-check.qml")));
            QScopedPointer<QObject> o(c.create());
            if (o.isNull()) return c.errorString();
            return QStringLiteral("app=%1 input=%2 hints=%3 fonts=%4 plugin=%5")
                .arg(o->property("app").toBool()).arg(o->property("input").toBool())
                .arg(o->property("hints").toBool()).arg(o->property("fonts").toBool())
                .arg(o->property("plugin").toString());
        };
        const QString expected = QStringLiteral("app=1 input=1 hints=1 fonts=1 plugin=%1")
                                     .arg(QGuiApplication::platformName());
        QCOMPARE(check(), expected);  // Qt Quick's own
        logos::restricted::installQmlOpenUrlRefusal();
        const QString refusing = check();
        logos::restricted::removeQmlOpenUrlRefusalForTesting();
        QCOMPARE(refusing, expected);

        QQmlGuiProvider base;
        QQmlGuiProvider* quick = QQml_setGuiProvider(&base);
        const QString planted = check();
        QQml_setGuiProvider(quick);
        QVERIFY2(planted != expected, qPrintable(planted));
        QCOMPARE(check(), expected);
    }

    // Both mains install the provider before their application object, and so before any engine; the
    // shell's own QML never calls Qt.openUrlExternally (a link the shell opens goes through C++), so the
    // provider takes nothing from the shell. Planted control: the scan finds a planted call.
    void theShellsOwnQmlNeverCallsQtOpenUrlExternally()
    {
        for (const char* file : {"app/main.cpp", "app/qml_host/main.cpp"}) {
            QFile f(QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(file));
            QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(f.fileName()));
            const QString text = QString::fromUtf8(f.readAll());
            const qsizetype installed = text.indexOf(QLatin1String("logos::restricted::installQmlOpenUrlRefusal();"));
            static const QRegularExpression appObject(QStringLiteral("\\bQ(Gui)?Application app\\("));
            QVERIFY2(installed >= 0, qPrintable(QStringLiteral("%1 does not install the provider").arg(QLatin1String(file))));
            QVERIFY2(text.indexOf(appObject) > installed,
                     qPrintable(QStringLiteral("%1 installs it after its application object").arg(QLatin1String(file))));
        }
        for (const char* dir : {"src", "qt-ios", "app"}) {
            const QString path = QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(dir);
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            const QStringList found = openUrlExternallyCallsUnder(path);
            QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
        }
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(QDir().mkpath(tmp.path() + QStringLiteral("/a")));
        writeFile(tmp.path() + QStringLiteral("/a/Planted.qml"),
                  QStringLiteral("import QtQuick\nText { onLinkActivated: (l) => Qt .openUrlExternally(l) }\n"));
        writeFile(tmp.path() + QStringLiteral("/Fine.qml"), QStringLiteral("import QtQuick\nItem {}\n"));
        QCOMPARE(openUrlExternallyCallsUnder(tmp.path()), QStringList{tmp.path() + QStringLiteral("/a/Planted.qml")});
    }

    // So the check never fires in Basecamp, the shell's own QML imports none of them. Planted
    // control: the same scan finds a planted import.
    void theShellsOwnQmlImportsNoRefusedModule()
    {
        for (const char* dir : {"src", "qt-ios", "app"}) {
            const QString path = QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(dir);
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            const QStringList found = refusedImportsUnder(path);
            QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
        }
        QVERIFY(QFileInfo::exists(QStringLiteral(BASECAMP_REPO_DIR "/src/Basecamp/Settings/AppearanceView.qml")));

        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(QDir().mkpath(tmp.path() + QStringLiteral("/a")));
        writeFile(tmp.path() + QStringLiteral("/a/Planted.qml"),
                  QStringLiteral("import QtQuick\nimport QtQuick.Dialogs as D\nItem {}\n"));
        writeFile(tmp.path() + QStringLiteral("/Fine.qml"),
                  QStringLiteral("import QtQuick\n// import QtCore is not on this line's start\nItem { property string s: \"import QtCore\" }\n"));
        QCOMPARE(refusedImportsUnder(tmp.path()),
                 QStringList{tmp.path() + QStringLiteral("/a/Planted.qml: QtQuick.Dialogs")});
    }

    // The WorkerScript addendum's item 4: QML_XHR_ALLOW_FILE_READ and _WRITE are cleared at the start of
    // the shell and of the view host, before their application objects and so before any engine. Qt
    // reads each once, so the order is part of the rule. Then a plain engine, with no deny-all manager,
    // reads no local file. The control that the variable matters is the FileReach probe's unsandboxed
    // run, which sets it and reads (qtFileWritesAreAKnownLimitReadsAreRefused).
    void theShellAndTheViewHostClearTheXhrFileVariables()
    {
        for (const char* file : {"app/main.cpp", "app/qml_host/main.cpp"}) {
            QFile f(QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(file));
            QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(f.fileName()));
            const QString text = QString::fromUtf8(f.readAll());
            const qsizetype cleared = text.indexOf(QLatin1String("logos::restricted::clearViewWideningVariables();"));
            static const QRegularExpression appObject(QStringLiteral("\\bQ(Gui)?Application app\\("));
            const qsizetype app = text.indexOf(appObject);
            QVERIFY2(cleared >= 0, qPrintable(QStringLiteral("%1 does not clear the variables").arg(QLatin1String(file))));
            QVERIFY2(app > cleared, qPrintable(QStringLiteral("%1 clears them after its application object")
                                                   .arg(QLatin1String(file))));
        }

        for (const char* name : logos::restricted::kViewWideningVariables) qputenv(name, "1");
        logos::restricted::clearViewWideningVariables();
        for (const char* name : logos::restricted::kViewWideningVariables)
            QVERIFY2(!qEnvironmentVariableIsSet(name), name);

        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        writeFile(tmp.path() + QStringLiteral("/secret.txt"), QStringLiteral("local-secret"));
        writeFile(tmp.path() + QStringLiteral("/view.qml"), QStringLiteral(
            "import QtQml\n"
            "QtObject {\n"
            "    property string got: \"\"\n"
            "    Component.onCompleted: {\n"
            "        const x = new XMLHttpRequest()\n"
            "        x.onreadystatechange = function () { if (x.readyState === XMLHttpRequest.DONE) got = \"status=\" + x.status + \" text=\" + x.responseText }\n"
            "        try { x.open(\"GET\", Qt.resolvedUrl(\"secret.txt\")); x.send() } catch (e) { got = \"threw \" + e }\n"
            "    }\n"
            "}\n"));
        QQmlEngine engine;  // no sandbox: Qt's own network manager
        // Qt's own refusal, which only the variables lift (the test fails if it is not said).
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral(
                                               "^XMLHttpRequest: Using GET on a local file is disabled by default")));
        QQmlComponent component(&engine, QUrl::fromLocalFile(tmp.path() + QStringLiteral("/view.qml")));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QTest::qWait(500);  // a request Qt refuses never finishes: give one that runs the time to
        const QString got = obj->property("got").toString();
        QVERIFY2(!got.contains(QLatin1String("local-secret")), qPrintable(got));
    }

    // A4 on 8d64782: an engine of the shell's own refuses the six modules, and still imports what the
    // shell uses. The refused engine goes first: once any engine in this process has loaded a module,
    // Qt imports it without its qmldir. Planted control: a plain engine, after it, imports each one.
    void theShellsOwnEnginesRefuseTheSixModules()
    {
        auto loads = [](QQmlEngine& engine, const QString& imports, const QString& name) {
            QQmlComponent c(&engine);
            c.setData((imports + QStringLiteral("\nQtObject {}\n")).toUtf8(),
                      QUrl(QStringLiteral("qrc:/shell-engine-check/%1.qml").arg(name)));
            QElapsedTimer waited;
            waited.start();
            while (c.isLoading() && waited.elapsed() < 5000) QCoreApplication::processEvents();
            return c.isReady() ? QString() : (c.isLoading() ? QStringLiteral("still loading") : c.errorString());
        };
        QStringList refusedButLoaded, allowedButFailed;
        {
            QQmlEngine shell;
            QVERIFY(QmlSandbox::refuseHandingModules(&shell));
            for (const RefusedQtModule& refused : kRefusedQtModules())
                if (loads(shell, QStringLiteral("import QtQml\nimport ") + refused.uri, refused.uri).isEmpty())
                    refusedButLoaded << refused.uri;
            const QString allowed = loads(shell,
                                          QStringLiteral("import QtQml\nimport QtQuick\nimport QtQuick.Controls\n"
                                                         "import QtQuick.Layouts\nimport QtQml.Models"),
                                          QStringLiteral("allowed"));
            if (!allowed.isEmpty()) allowedButFailed << allowed;
        }
        QStringList plainFailed;
        {
            QQmlEngine plain;
            for (const RefusedQtModule& refused : kRefusedQtModules()) {
                const QString err = loads(plain, QStringLiteral("import QtQml\nimport ") + refused.uri,
                                          QStringLiteral("plain-") + refused.uri);
                if (!err.isEmpty()) plainFailed << refused.uri + QStringLiteral(": ") + err;
            }
        }
        QVERIFY2(refusedButLoaded.isEmpty(), qPrintable(QStringLiteral("loaded on a shell engine: ") + refusedButLoaded.join(QStringLiteral(", "))));
        QVERIFY2(allowedButFailed.isEmpty(), qPrintable(allowedButFailed.join(QStringLiteral("\n"))));
        QVERIFY2(plainFailed.isEmpty(),
                 qPrintable(QStringLiteral("the control did not load, so the refusal proves nothing: ") + plainFailed.join(QStringLiteral("\n"))));
    }

    // A4 on 8d64782: every QML engine Basecamp's process makes, outside the tests, carries the
    // refusal (src/ShellQuickWidget.h, the view frame) or the full sandbox (a view's engine).
    // Planted control: a file that makes an engine and does neither is found; with the call, it is not.
    void everyEngineOfTheShellRefusesTheSixModules()
    {
        for (const char* dir : {"src", "app"}) {
            const QString path = QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(dir);
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            const QStringList found = enginesWithoutTheRefusalUnder(path);
            QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
        }
        QVERIFY(QFileInfo::exists(QStringLiteral(BASECAMP_REPO_DIR "/src/ShellQuickWidget.h")));

        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        writeFile(tmp.path() + QStringLiteral("/Bare.cpp"), QStringLiteral("void f() { auto* w = new QQuickWidget(nullptr); }\n"));
        writeFile(tmp.path() + QStringLiteral("/Stack.cpp"), QStringLiteral("void g() { QQmlEngine engine; }\n"));
        writeFile(tmp.path() + QStringLiteral("/Refused.cpp"),
                  QStringLiteral("void h() { auto* w = new QQuickWidget(nullptr);\n"
                                 "  QmlSandbox::refuseHandingModules(w->engine()); }\n"));
        QStringList found = enginesWithoutTheRefusalUnder(tmp.path());
        found.sort();
        QCOMPARE(found, (QStringList{tmp.path() + QStringLiteral("/Bare.cpp"), tmp.path() + QStringLiteral("/Stack.cpp")}));
    }

    // ----------------------------------------------------------------------
    // In-memory images: the scoped provider that lets a sandboxed plugin show
    // pictures it was handed as data: URLs, without opening data: to the sandbox.
    // ----------------------------------------------------------------------

    void sandboxSupportsScopedInMemoryImages()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const QImage input(2, 2, QImage::Format_RGB32);
        QImage red = input;
        red.fill(Qt::red);
        const QString dataUrl = dataUrlOf(encodeImage(red, "PNG"), "image/png");
        const QString url = images->sourceFor(dataUrl);
        QVERIFY(QRegularExpression(QStringLiteral("^image://sandbox-media/[0-9a-f]{24}$")).match(url).hasMatch());
        QCOMPARE(images->sourceFor(dataUrl), url);
        QCOMPARE(engine.interceptUrl(QUrl(url), QQmlAbstractUrlInterceptor::UrlString), QUrl(url));
        QCOMPARE(engine.interceptUrl(QUrl(url), QQmlAbstractUrlInterceptor::QmlFile), QUrl());
        QCOMPARE(engine.interceptUrl(QUrl(QStringLiteral("image://other/123")),
                                     QQmlAbstractUrlInterceptor::UrlString), QUrl());
        QCOMPARE(engine.interceptUrl(QUrl(dataUrl), QQmlAbstractUrlInterceptor::UrlString), QUrl());
        QVERIFY(images->sourceFor(QStringLiteral("data:text/html;base64,PHNjcmlwdD4=")).isEmpty());
        QVERIFY(images->sourceFor(QStringLiteral("data:image/svg+xml;base64,PHN2Zy8+")).isEmpty());
        QVERIFY(images->sourceFor(QStringLiteral("file:///etc/hosts")).isEmpty());
        QVERIFY(images->sourceFor(QString()).isEmpty());

        const QImage resolved = loadImage(engine, url);
        QVERIFY(!resolved.isNull());
        QCOMPARE(resolved.size(), QSize(2, 2));
        QCOMPARE(resolved.pixelColor(0, 0), QColor(Qt::red));

        // Another QML engine must not have access to this engine's images.
        QQmlEngine second;
        QmlSandbox::configure(&second, dir.path(), dir.path() + "/view.qml", QString());
        QString why;
        QVERIFY(loadImage(second, url, QSize(), &why).isNull());
        QVERIFY(!why.isEmpty());
    }

    // A request is never scaled UP, and never beyond the largest allowed image:
    // asking for Qt.size(30000, 30000) used to allocate gigabytes.
    void sandboxClampsRequestedSize()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const QString tiny = images->sourceFor(dataUrlOf(encodeImage(testPicture(2, 2, 1), "PNG"), "image/png"));
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(loadImage(engine, tiny, QSize(30000, 30000)).size(), QSize(2, 2));
        QCOMPARE(loadImage(engine, tiny, QSize(30000, 0)).size(), QSize(2, 2));
        QCOMPARE(loadImage(engine, tiny, QSize(8000, 8000)).size(), QSize(2, 2));
        QVERIFY2(timer.elapsed() < 5000, "oversized requests must stay cheap");

        const QString wide = images->sourceFor(dataUrlOf(encodeImage(testPicture(64, 32, 2), "PNG"), "image/png"));
        QCOMPARE(loadImage(engine, wide).size(), QSize(64, 32));            // no preference
        QCOMPARE(loadImage(engine, wide, QSize(-1, -1)).size(), QSize(64, 32));
        QCOMPARE(loadImage(engine, wide, QSize(16, 16)).size(), QSize(16, 8));   // shrinks, keeps the ratio
        QCOMPARE(loadImage(engine, wide, QSize(1000, 16)).size(), QSize(32, 16)); // only the limit that bites
        QCOMPARE(loadImage(engine, wide, QSize(20, 0)).size(), QSize(20, 10));   // one side given
    }

    // Decoding happens at the size shown, and a phone photo that is stored on
    // its side (EXIF orientation) is shown upright.
    void sandboxDecodesAtDisplaySizeAndTurnsPhotosUpright()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const QByteArray plain = encodeImage(testPicture(400, 300, 3), "JPEG");
        QVERIFY(!plain.isEmpty());
        const QString big = images->sourceFor(dataUrlOf(plain, "image/jpeg"));
        QCOMPARE(loadImage(engine, big).size(), QSize(400, 300));
        QCOMPARE(loadImage(engine, big, QSize(100, 100)).size(), QSize(100, 75));

        // Orientation 6 means "turn it a quarter turn clockwise to view it": stored
        // as 100x50 with the red block top-left, shown as 50x100 with it top-right.
        const QByteArray sideways = withExifOrientation(encodeImage(markedPicture(100, 50), "JPEG"), 6);
        const QString turned = images->sourceFor(dataUrlOf(sideways, "image/jpeg"));
        QVERIFY(!turned.isEmpty());
        const QImage upright6 = loadImage(engine, turned);
        QCOMPARE(upright6.size(), QSize(50, 100));
        QVERIFY2(isRed(upright6.pixel(44, 10)), "the red block should be top-right");
        QVERIFY2(isBlue(upright6.pixel(5, 10)), "top-left should be blue");
        QVERIFY2(isBlue(upright6.pixel(25, 80)), "the rest should be blue");
        const QImage small = loadImage(engine, turned, QSize(25, 25));
        QCOMPARE(small.height(), 25);
        QVERIFY2(qAbs(small.width() - 13) <= 1, qPrintable(QStringLiteral("width %1").arg(small.width())));
        QVERIFY2(isRed(small.pixel(small.width() - 3, 3)), "still top-right when scaled down");
        QVERIFY2(isBlue(small.pixel(2, 3)), "still blue top-left when scaled down");

        // Orientation 1 (normal) leaves it alone.
        const QByteArray upright = withExifOrientation(encodeImage(markedPicture(100, 50), "JPEG"), 1);
        const QImage normal = loadImage(engine, images->sourceFor(dataUrlOf(upright, "image/jpeg")));
        QCOMPARE(normal.size(), QSize(100, 50));
        QVERIFY(isRed(normal.pixel(10, 5)));
        QVERIFY(isBlue(normal.pixel(80, 40)));
    }

    // Per-app and all-apps budgets: over budget, sourceFor() returns nothing and
    // keeps nothing; release() gives the room back.
    void sandboxEnforcesBudgetsAndRelease()
    {
        const QString a = dataUrlOf(encodeImage(testPicture(32, 32, 11), "PNG"), "image/png");
        const QString b = dataUrlOf(encodeImage(testPicture(32, 32, 12), "PNG"), "image/png");
        const QString c = dataUrlOf(encodeImage(testPicture(32, 32, 13), "PNG"), "image/png");
        SandboxImages::limits().appCompressedBytes = costOf(a) + costOf(b) + costOf(c) / 2;

        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const QString urlA = images->sourceFor(a);
        QVERIFY(!urlA.isEmpty());
        QVERIFY(!images->sourceFor(b).isEmpty());
        QVERIFY2(images->sourceFor(c).isEmpty(), "a third picture is over this app's budget");
        QCOMPARE(images->sourceFor(a), urlA);            // what is kept stays available
        QVERIFY(!loadImage(engine, urlA).isNull());

        images->release(urlA);
        QVERIFY(loadImage(engine, urlA).isNull());       // released: gone
        const QString urlC = images->sourceFor(c);
        QVERIFY2(!urlC.isEmpty(), "release() gave the room back");
        QVERIFY(!loadImage(engine, urlC).isNull());
        images->release(QStringLiteral("image://sandbox-media/ffffffffffffffffffffffff"));  // unknown: ignored
        images->release(QStringLiteral("http://example.invalid/x"));                       // not ours: ignored

        // All apps together: a second app is refused while the first holds the room.
        SandboxImages::limits().appCompressedBytes = 64LL * 1024 * 1024;
        SandboxImages::limits().globalCompressedBytes = costOf(b) + costOf(c) + costOf(a) / 2;
        QQmlEngine other;
        QmlSandbox::configure(&other, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* otherImages = imagesOf(other);
        QVERIFY(otherImages);
        QVERIFY2(otherImages->sourceFor(a).isEmpty(), "Basecamp as a whole is over budget");
        images->release(images->sourceFor(b));
        QVERIFY(!otherImages->sourceFor(a).isEmpty());
    }

    // Decoded copies are a cache: when one is evicted, or too big to keep, the
    // picture is decoded again from the compressed bytes and never goes blank.
    void sandboxKeepsCompressedBytesAfterEviction()
    {
        SandboxImages::limits().appDecodedBytes = 100 * 1024;   // room for two 100x100 pictures
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const QImage first = testPicture(100, 100, 21);
        const QString urlA = images->sourceFor(dataUrlOf(encodeImage(first, "PNG"), "image/png"));
        const QString urlB = images->sourceFor(dataUrlOf(encodeImage(testPicture(100, 100, 22), "PNG"), "image/png"));
        const QString urlC = images->sourceFor(dataUrlOf(encodeImage(testPicture(100, 100, 23), "PNG"), "image/png"));
        QVERIFY(!loadImage(engine, urlA).isNull());
        QVERIFY(!loadImage(engine, urlB).isNull());
        QVERIFY(!loadImage(engine, urlC).isNull());      // pushes the oldest out of the cache
        const QImage again = loadImage(engine, urlA);
        QVERIFY(!again.isNull());
        QCOMPARE(again.size(), QSize(100, 100));
        QCOMPARE(again.pixel(10, 10), first.pixel(10, 10));

        // A picture bigger than the whole decoded budget is shown, just never cached.
        const QString huge = images->sourceFor(dataUrlOf(encodeImage(testPicture(200, 200, 24), "PNG"), "image/png"));
        QCOMPARE(loadImage(engine, huge).size(), QSize(200, 200));
        QCOMPARE(loadImage(engine, huge).size(), QSize(200, 200));
    }

    // Anything that is not a plain, in-limits JPEG/PNG ends up as an error, is
    // remembered as such, and costs nothing afterwards.
    void sandboxRejectsMalformedImages()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const auto mustFail = [&](const QString& dataUrl, const char* what) {
            const QString url = images->sourceFor(dataUrl);
            QVERIFY2(!url.isEmpty(), what);               // checked when first shown, not before
            QString why;
            QVERIFY2(loadImage(engine, url, QSize(), &why).isNull(), what);
            QVERIFY2(!why.isEmpty(), what);
            QVERIFY2(images->sourceFor(dataUrl).isEmpty(), what);   // the verdict is remembered
        };
        mustFail(dataUrlOf(encodeImage(testPicture(8, 8, 31), "PNG"), "image/jpeg"), "PNG bytes labelled JPEG");
        mustFail(dataUrlOf(encodeImage(testPicture(5000, 1, 32), "PNG"), "image/png"), "wider than the limit");
        mustFail(QStringLiteral("data:image/png;base64,@@@@not-base64@@@@"), "not base64");
        mustFail(dataUrlOf(QByteArray("hello, this is not a picture"), "image/png"), "not an image at all");

        QString why;
        QVERIFY(loadImage(engine, QStringLiteral("image://sandbox-media/000000000000000000000000"),
                          QSize(), &why).isNull());       // an id nobody was given
        QVERIFY(!why.isEmpty());
    }

    // The real thing: a Qt Quick Image item, with the engine's own provider,
    // asks for the picture at the size it shows it, and gets it.
    void sandboxImageItemLoadsThroughProvider()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        QVERIFY(images);

        const QString url = images->sourceFor(dataUrlOf(encodeImage(testPicture(1200, 800, 41), "PNG"), "image/png"));
        QVERIFY(!url.isEmpty());

        QQmlComponent component(&engine);
        component.setData(QByteArrayLiteral("import QtQuick\n"
                                            "Image { asynchronous: true; sourceSize: Qt.size(300, 300) }"),
                          QUrl::fromLocalFile(dir.path() + "/view.qml"));
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> item(component.create());
        QVERIFY(item);
        item->setProperty("source", url);
        QTRY_COMPARE_WITH_TIMEOUT(item->property("status").toInt(), 1 /* Image.Ready */, 10000);
        QCOMPARE(item->property("implicitWidth").toInt(), 300);   // 1200x800 fitted into 300x300
        QCOMPARE(item->property("implicitHeight").toInt(), 200);

        // A picture it cannot show is an Image.Error, not a crash.
        item->setProperty("source", QStringLiteral("image://sandbox-media/000000000000000000000000"));
        QTRY_COMPARE_WITH_TIMEOUT(item->property("status").toInt(), 3 /* Image.Error */, 10000);
    }

    // What an Image item does when its page closes mid-load: ask, then cancel
    // and delete the response, release the picture, even drop the whole engine,
    // while workers are still decoding. Nothing may crash, hang or leak budget.
    void sandboxSurvivesCancelReleaseAndTeardownMidLoad()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        {
            auto engine = std::make_unique<QQmlEngine>();
            QmlSandbox::configure(engine.get(), dir.path(), dir.path() + "/view.qml", QString());
            SandboxImages* images = imagesOf(*engine);
            QVERIFY(images);
            auto* provider = dynamic_cast<QQuickAsyncImageProvider*>(engine->imageProvider(QStringLiteral("sandbox-media")));
            QVERIFY(provider);

            QList<QQuickImageResponse*> live;
            for (int i = 0; i < 60; ++i) {
                const QString url = images->sourceFor(
                    dataUrlOf(encodeImage(testPicture(300 + i, 200, 100 + i), "PNG"), "image/png"));
                QVERIFY(!url.isEmpty());
                const QString id = QUrl(url).path().mid(1);
                for (const QSize& size : {QSize(), QSize(40, 40), QSize(30000, 30000)}) {
                    QQuickImageResponse* response = provider->requestImageResponse(id, size);
                    switch (i % 4) {
                    case 0: response->cancel(); delete response; break;          // page closed
                    case 1: delete response; break;                                // deleted without cancel
                    case 2: live.append(response); break;                          // stays to the end
                    default: live.append(response); images->release(url); break;  // released mid-load
                    }
                }
            }
            // Let some finish, then drop the rest and the whole engine with jobs in flight.
            QTest::qWait(50);
            qDeleteAll(live);
            live.clear();
        }  // engine gone; queued results for deleted responses must be dropped quietly
        // Nothing may stay charged once every engine and every job is gone.
        QTRY_COMPARE_WITH_TIMEOUT(SandboxImages::usage().compressedBytes, qint64(0), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(SandboxImages::usage().decodedBytes, qint64(0), 10000);
    }

    // Closing an app while its pictures are still being decoded must hand its whole
    // budget back at once, even though the engine's reader thread never delivers
    // the answers and the responses are never deleted. Before the fix, a few such
    // closes left no room for any app to show an image until Basecamp restarted.
    void sandboxReturnsBudgetWhenEngineIsDestroyedMidLoad()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        const QString a = dataUrlOf(encodeImage(testPicture(1600, 1000, 51), "PNG"), "image/png");
        const QString b = dataUrlOf(encodeImage(testPicture(1500, 1000, 52), "PNG"), "image/png");
        // Room for exactly one app's two pictures: any budget left behind by a
        // closed app shows up as a refusal for the next one.
        SandboxImages::limits().globalCompressedBytes = costOf(a) + costOf(b) + 16;

        QList<QQuickImageResponse*> neverDelivered;
        for (int round = 0; round < 6; ++round) {
            auto engine = std::make_unique<QQmlEngine>();
            QmlSandbox::configure(engine.get(), dir.path(), dir.path() + "/view.qml", QString());
            SandboxImages* images = imagesOf(*engine);
            QVERIFY(images);
            auto* provider = dynamic_cast<QQuickAsyncImageProvider*>(
                engine->imageProvider(QStringLiteral("sandbox-media")));
            QVERIFY(provider);

            for (const QString& picture : {a, b}) {
                const QString url = images->sourceFor(picture);
                QVERIFY2(!url.isEmpty(),
                         qPrintable(QStringLiteral("round %1: an earlier app that was closed "
                                                   "still holds the budget").arg(round)));
                const QString id = QUrl(url).path().mid(1);
                for (int i = 0; i < 12; ++i)  // enough queued work to keep both workers busy
                    neverDelivered.append(provider->requestImageResponse(id, QSize(100 + i, 100 + i)));
            }
        }  // each engine is destroyed here with decodes still queued

        // At once, without waiting for the workers: the closed apps hold nothing.
        QCOMPARE(SandboxImages::usage().compressedBytes, qint64(0));
        QTRY_COMPARE_WITH_TIMEOUT(SandboxImages::usage().decodedBytes, qint64(0), 10000);

        QTest::qWait(100);
        qDeleteAll(neverDelivered);  // the responses of a dead engine are cleaned up late
        QTest::qWait(200);
        QCOMPARE(SandboxImages::usage().compressedBytes, qint64(0));
        QCOMPARE(SandboxImages::usage().decodedBytes, qint64(0));
    }

    // cancel() ends the request: finished() comes out exactly once, so Qt deletes
    // the response, and an answer that arrives later changes nothing.
    void sandboxCancelFinishesTheResponseOnce()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        SandboxImages* images = imagesOf(engine);
        auto* provider = dynamic_cast<QQuickAsyncImageProvider*>(
            engine.imageProvider(QStringLiteral("sandbox-media")));
        QVERIFY(images && provider);
        const QString url = images->sourceFor(
            dataUrlOf(encodeImage(testPicture(800, 600, 61), "PNG"), "image/png"));
        QVERIFY(!url.isEmpty());

        std::unique_ptr<QQuickImageResponse> response(
            provider->requestImageResponse(QUrl(url).path().mid(1), QSize(50, 50)));
        QSignalSpy spy(response.get(), &QQuickImageResponse::finished);
        response->cancel();
        QCOMPARE(spy.count(), 1);
        response->cancel();                    // asking twice is harmless
        QTest::qWait(300);                     // the worker's answer, if any, arrives
        QCOMPARE(spy.count(), 1);
        QVERIFY(!response->errorString().isEmpty());
        QVERIFY(!std::unique_ptr<QQuickTextureFactory>(response->textureFactory()));
    }

    // Apps decoding at once can never hold more decoded bytes, together, than the
    // all-apps limit allows, not even for an instant. A thread watches the
    // counter the whole time, because a check followed by a separate add can
    // let two apps both pass and overshoot briefly.
    void sandboxDecodedBudgetIsNeverOverCommitted()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_images-XXXXXX"));
        QVERIFY(dir.isValid());
        const qint64 one = qint64(64) * 48 * 4;
        const qint64 limit = one * 3 + one / 2;           // room for three pictures, not four
        SandboxImages::limits().globalDecodedBytes = limit;

        std::vector<std::unique_ptr<QQmlEngine>> engines;
        for (int app = 0; app < 8; ++app) {
            engines.push_back(std::make_unique<QQmlEngine>());
            QmlSandbox::configure(engines.back().get(), dir.path(), dir.path() + "/view.qml", QString());
        }

        std::atomic_bool stop{false};
        std::atomic<qint64> highest{0};
        std::thread watcher([&] {
            while (!stop.load()) {
                const qint64 now = SandboxImages::usage().decodedBytes;
                qint64 seen = highest.load();
                while (now > seen && !highest.compare_exchange_weak(seen, now)) {}
            }
        });

        QList<QQuickImageResponse*> responses;
        int finished = 0;
        for (int i = 0; i < 40; ++i) {
            for (size_t app = 0; app < engines.size(); ++app) {
                QQmlEngine& engine = *engines[app];
                SandboxImages* images = imagesOf(engine);
                auto* provider = dynamic_cast<QQuickAsyncImageProvider*>(
                    engine.imageProvider(QStringLiteral("sandbox-media")));
                const QString url = images->sourceFor(dataUrlOf(
                    encodeImage(testPicture(64, 48, 1000 + i * 16 + int(app)), "PNG"), "image/png"));
                QVERIFY(!url.isEmpty());
                QQuickImageResponse* response =
                    provider->requestImageResponse(QUrl(url).path().mid(1), QSize());
                connect(response, &QQuickImageResponse::finished, this, [&finished] { ++finished; });
                responses.append(response);
            }
        }
        QTRY_COMPARE_WITH_TIMEOUT(finished, int(responses.size()), 30000);
        stop.store(true);
        watcher.join();
        QVERIFY2(highest.load() <= limit,
                 qPrintable(QStringLiteral("decoded bytes peaked at %1, over the limit of %2")
                                .arg(highest.load()).arg(limit)));
        QVERIFY2(highest.load() > 0, "nothing was decoded, so the check proved nothing");
        qDeleteAll(responses);
    }

    // ----------------------------------------------------------------------
    // End-to-end fixture: the evil_app (tests/sandbox/evil_app) is an
    // adversarial ui_qml "app" — the evil twin of repos/counter_qml. Its
    // Main.qml automatically fires every escape vector counter_qml probes by
    // hand (network HTTP + file via XMLHttpRequest, Qt.openUrlExternally, a
    // remote-scheme component load, a file outside the sandbox roots) and tallies
    // how many got through into an `escapes` property. We load that REAL QML
    // document through the production sandbox and assert nothing escaped — a
    // single end-to-end check on top of the mechanism-level slots above.

    // Stage the evil_app fixture into a fresh writable dir and return its path.
    // (QVERIFY2 returns void on failure, so this is a void out-param helper.)
    void stageEvilApp(const QString& root, QString& appDirOut)
    {
        const QString src = evilAppDir();
        QVERIFY2(!src.isEmpty(),
                 "EVIL_APP_DIR not set (build wires it via -DEVIL_APP_DIR)");
        QVERIFY2(QFileInfo::exists(src + "/Main.qml"),
                 qPrintable(QStringLiteral("evil_app fixture missing at ") + src));
        const QString appDir = root + "/evil_app";
        QVERIFY2(copyTree(src, appDir),
                 "failed to stage evil_app fixture into temp dir");
        appDirOut = appDir;
    }

    // The headline end-to-end assertion: load evil_app/Main.qml under the real
    // sandbox, let its async probes run, and require zero escapes.
    void evilApp_allProbesBlocked()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QString appDir;
        stageEvilApp(dir.path(), appDir);
        const QString view = appDir + "/Main.qml";

        QQmlEngine engine;
        QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(),
                 qPrintable(QStringLiteral("evil_app view failed to load: ")
                            + component.errorString()));
        QVERIFY(!obj.isNull());

        // Probes are async (deny-all reply fires on a 0ms timer, createComponent
        // loads asynchronously); spin the event loop until the app says it is done.
        QTRY_VERIFY_WITH_TIMEOUT(obj->property("probesDone").toBool(), 10000);

        const int escapes = obj->property("escapes").toInt();
        // Build a per-probe report so a failure names exactly which vector got out.
        const QStringList probeProps = {
            QStringLiteral("httpStatus"), QStringLiteral("fileXhrStatus"),
            QStringLiteral("openUrlStatus"), QStringLiteral("remoteCompStatus"),
            QStringLiteral("outsideFileCompStatus"), QStringLiteral("qtModuleStatus")};
        QStringList report;
        for (const QString& p : probeProps)
            report << (p + "=" + obj->property(p.toLatin1().constData()).toString());

        QVERIFY2(escapes == 0,
                 qPrintable(QStringLiteral("SANDBOX ESCAPE: %1 evil_app probe(s) were not blocked — ")
                                .arg(escapes)
                            + report.join(QStringLiteral("; "))));

        // Every probe must have reported (guards against a vector silently never
        // running, which would make a 0-escape tally meaningless).
        QCOMPARE(obj->property("probesReported").toInt(),
                 obj->property("probeCount").toInt());
    }

    // The QML-only F-008 vector: evil_app/EvilModule/qmldir declares a native
    // plugin (but ships no .so). Importing it (evil_import.qml) must fail to
    // compile under the sandbox, because the interceptor rejects a qmldir under
    // the untrusted install dir that declares a plugin directive.
    void evilApp_qmldirPluginImportRejected()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        QString appDir;
        stageEvilApp(dir.path(), appDir);
        const QString view = appDir + "/evil_import.qml";
        QVERIFY2(QFileInfo::exists(view), "evil_app/evil_import.qml missing");

        QQmlEngine engine;
        QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        // The import of EvilModule must not resolve: its qmldir declares a native
        // plugin and lives under the untrusted install dir, so the interceptor
        // rejects the qmldir and the module is "not installed".
        QVERIFY2(component.isError(),
                 "SANDBOX ESCAPE: an EvilModule qmldir declaring a native plugin was accepted");
    }
};

// The child of aWorkersIncludeOfAnAddressEndsItsProcess: a view in <dir>, sandboxed as the shell runs
// one, whose worker (<dir>/reach_worker.js) includes <url>. Prints the answer and exits 0; 3 if none.
static int workerIncludeChild(const QString& dir, const QString& url)
{
    const QString view = dir + QStringLiteral("/IncludeChild.qml");
    writeFile(view, QStringLiteral(
        "import QtQml\n"
        "QtObject {\n"
        "  property var w: WorkerScript {\n"
        "    source: \"reach_worker.js\"\n"
        "    onMessage: (m) => { console.warn(\"ANSWER \" + m.result); Qt.exit(0) }\n"
        "  }\n"
        "  property var t: Timer {\n"
        "    interval: 50; repeat: true; running: true\n"
        "    onTriggered: if (w.ready) { running = false; w.sendMessage({ probe: \"include\", url: \"%1\" }) }\n"
        "  }\n"
        "}\n").arg(url));
    QQmlEngine engine;
    QmlSandbox::configure(&engine, dir, view, /*appLibDir=*/QString());
    QObject::connect(&engine, &QQmlEngine::exit, QCoreApplication::instance(), &QCoreApplication::exit);
    QQmlComponent component(&engine, QUrl::fromLocalFile(view));
    QScopedPointer<QObject> obj(component.create());
    if (obj.isNull()) {
        qWarning().noquote() << component.errorString();
        return 2;
    }
    QTimer::singleShot(10000, QCoreApplication::instance(), [] { QCoreApplication::exit(3); });
    return QCoreApplication::exec();
}

int main(int argc, char* argv[])
{
    if (argc == 4 && qstrcmp(argv[1], "--worker-include") == 0) {
        QGuiApplication app(argc, argv);
        logos::restricted::installQmlOpenUrlRefusal();
        return workerIncludeChild(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]));
    }
    QGuiApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    QmlSandboxTest tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_qml_sandbox.moc"
