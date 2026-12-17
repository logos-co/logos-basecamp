// The port's half of the QML sandbox's test (q1 item 5 plan §9.8). The sandbox is logos-qt-host's guard
// library (LcnQt::guard), and its own test (guard/tests/sandbox/tst_qml_sandbox.cpp there) holds every
// row that tests the library. The rows here need Basecamp: they read its own QML and C++ sources (the
// shell's engines refuse the six modules, its QML never calls Qt.openUrlExternally nor imports a refused
// module, both mains clear the XHR file variables), and they hold logos-qml-check (T1), built from the
// view runtime, to the sandbox's list on the same views (F10).
//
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

#include "BasecampEmbedder.h"
#include <lcn/qt/AllowedQtModules.h>
#include <lcn/qt/QmlOpenUrlRefusal.h>
#include <lcn/qt/QmlSandbox.h>
#include <lcn/qt/RefusedModulesInterceptor.h>
#include <lcn/qt/SharedLogosModules.h>
#include <lcn/qt/SandboxImages.h>
#include <lcn/qt/ViewEnvironment.h>

using namespace ::lcn::qt::sandbox;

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
                ::lcn::qt::sandbox::configure(&engine, installDir, viewPath, /*appLibDir=*/QString());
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
            ::lcn::qt::sandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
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
        if (sandboxed) ::lcn::qt::sandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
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
            if (text.contains(QStringLiteral("refuseHandingModules(")) || text.contains(QStringLiteral("::lcn::qt::sandbox::configure(")))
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
        if (refuseOpener) ::lcn::qt::installQmlOpenUrlRefusal();
        const auto restoreOpener = qScopeGuard([refuseOpener] {
            if (refuseOpener) ::lcn::qt::removeQmlOpenUrlRefusalForTesting();
        });
        QQmlEngine engine;
        if (sandboxed) ::lcn::qt::sandbox::configure(&engine, QFileInfo(view).absolutePath(), view, /*appLibDir=*/QString());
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

    // ----------------------------------------------------------------------
    // The remaining slots cover the other sandbox guarantees that the
    // counter_qml probe app (repos/counter_qml/Main.qml) exercises by hand:
    // network deny (HTTP + file via XMLHttpRequest), URL-interceptor blocking
    // of remote/foreign-scheme loads (Loader/Image) and out-of-sandbox file
    // reads, and Qt.openUrlExternally. They all drive the SAME production
    // sandbox config (lcn::qt::sandbox::configure) so a regression in any of these
    // older guarantees — easy to introduce now that the policy was refactored
    // out of PluginLoader — fails here instead of silently shipping.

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
        ::lcn::qt::sandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        QVERIFY(!obj.isNull());

        QString t1Output;
        QCOMPARE(runQmlCheck(view, &t1Output), 0);
    }

    // QtQml.WorkerScript is not held by the list (F10), measured at 6.10.2 and 6.12.1: QtQml's own qmldir imports it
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
            if (sandboxed) ::lcn::qt::sandbox::configure(&engine, QFileInfo(path).absolutePath(), path, /*appLibDir=*/QString());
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
            ::lcn::qt::sandbox::configure(&engine, QFileInfo(boxedView).absolutePath(), boxedView, /*appLibDir=*/QString());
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

    // Both mains install the provider before their application object, and so before any engine; the
    // shell's own QML never calls Qt.openUrlExternally (a link the shell opens goes through C++), so the
    // provider takes nothing from the shell. Planted control: the scan finds a planted call.
    void theShellsOwnQmlNeverCallsQtOpenUrlExternally()
    {
        for (const char* file : {"app/main.cpp", "app/qml_host/main.cpp"}) {
            QFile f(QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(file));
            QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(f.fileName()));
            const QString text = QString::fromUtf8(f.readAll());
            const qsizetype installed = text.indexOf(QLatin1String("::lcn::qt::installQmlOpenUrlRefusal();"));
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
            const qsizetype cleared = text.indexOf(QLatin1String("::lcn::qt::clearViewWideningVariables();"));
            static const QRegularExpression appObject(QStringLiteral("\\bQ(Gui)?Application app\\("));
            const qsizetype app = text.indexOf(appObject);
            QVERIFY2(cleared >= 0, qPrintable(QStringLiteral("%1 does not clear the variables").arg(QLatin1String(file))));
            QVERIFY2(app > cleared, qPrintable(QStringLiteral("%1 clears them after its application object")
                                                   .arg(QLatin1String(file))));
        }

        for (const char* name : ::lcn::qt::kViewWideningVariables) qputenv(name, "1");
        ::lcn::qt::clearViewWideningVariables();
        for (const char* name : ::lcn::qt::kViewWideningVariables)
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
            QVERIFY(::lcn::qt::sandbox::refuseHandingModules(&shell));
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
                                 "  ::lcn::qt::sandbox::refuseHandingModules(w->engine()); }\n"));
        QStringList found = enginesWithoutTheRefusalUnder(tmp.path());
        found.sort();
        QCOMPARE(found, (QStringList{tmp.path() + QStringLiteral("/Bare.cpp"), tmp.path() + QStringLiteral("/Stack.cpp")}));
    }

    // ----------------------------------------------------------------------
    // In-memory images: the scoped provider that lets a sandboxed plugin show
    // pictures it was handed as data: URLs, without opening data: to the sandbox.
    // ----------------------------------------------------------------------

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

};

int main(int argc, char* argv[])
{
    // As Basecamp's mains do: its names first (BasecampEmbedder.h); the lines below are read as Basecamp's.
    ::lcn::qt::setEmbedderNames(basecampEmbedderNames());
    QGuiApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    QmlSandboxTest tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_qml_sandbox.moc"
