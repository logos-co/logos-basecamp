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

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QQuickTextureFactory>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <memory>
#include <atomic>
#include <vector>
#include <thread>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QStyleHints>

#include "restricted/AllowedQtModules.h"
#include "restricted/QmlSandbox.h"
#include "restricted/SharedLogosModules.h"
#include "restricted/SandboxImages.h"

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

class QmlSandboxTest : public QObject
{
    Q_OBJECT

public slots:
    // Stands in for the OS: records what QDesktopServices::openUrl is asked to open.
    void recordOpen(const QUrl& url) { m_opened << url; }

private:
    QList<QUrl> m_opened;
    QString m_evilPlugin;

    // Records every file/http/https URL handed to QDesktopServices while alive.
    struct OsOpenRecorder {
        explicit OsOpenRecorder(QmlSandboxTest* t)
        {
            t->m_opened.clear();
            for (const char* scheme : {"file", "http", "https"})
                QDesktopServices::setUrlHandler(QString::fromLatin1(scheme), t, "recordOpen");
        }
        ~OsOpenRecorder()
        {
            for (const char* scheme : {"file", "http", "https"})
                QDesktopServices::unsetUrlHandler(QString::fromLatin1(scheme));
        }
    };

    // An app folder holding a file it could hand to the OS, a .pragma library
    // that calls Qt.openUrlExternally, and a WorkerScript that tries the same.
    static void stageOpenUrlApp(const QString& dir, const QString& opened)
    {
        writeFile(dir + "/payload.bat", QStringLiteral("echo hello\n"));
        writeFile(dir + "/lib.js", QStringLiteral(
            ".pragma library\n"
            "function open(url) { return Qt.openUrlExternally(url) }\n"));
        writeFile(dir + "/worker.mjs", QStringLiteral(
            "WorkerScript.onMessage = function(m) {\n"
            "    let r;\n"
            "    try { r = String(Qt.openUrlExternally(m.url)) } catch (e) { r = 'threw' }\n"
            "    WorkerScript.sendMessage({ result: r })\n"
            "}\n"));
        writeFile(dir + "/view.qml", QStringLiteral(
            "import QtQuick\n"
            "import \"lib.js\" as Lib\n"
            "Item {\n"
            "    property bool opened: %1\n"
            "}\n").arg(opened));
    }

    void reachedNothing()
    {
        QStringList reached;
        for (const QUrl& u : m_opened)
            reached << u.toString();
        QVERIFY2(m_opened.isEmpty(),
                 qPrintable(QStringLiteral("SANDBOX ESCAPE: the OS was asked to open ")
                            + reached.join(QStringLiteral(", "))));
    }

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

    // Every allowlisted Qt module dir (a module under it), and modules Qt ships
    // that apps may not use.
    static void qtModuleRows()
    {
        QTest::addColumn<QString>("dir");
        QTest::addColumn<bool>("allowed");
        for (const QString& dir : kAllowedQtModules())
            QTest::newRow(qPrintable(dir)) << dir + QStringLiteral("/SandboxProbe") << true;
        for (const char* dir : {"QtWebView", "QtWebEngine", "QtWebChannel", "QtWebSockets",
                                "QtRemoteObjects", "QtNetwork", "QtMultimedia", "QtQuick3D",
                                "Qt/labs/settings"})
            QTest::newRow(dir) << QString::fromLatin1(dir) << false;
    }

    // Loads <appDir>/view.qml importing the staged module, with qtRoot on the
    // import path as QML_IMPORT_PATH puts Qt's own roots.
    void loadQtModuleView(const QString& dir, bool sandboxed, bool& loaded, QString& errors)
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

        QQmlEngine engine;
        engine.addImportPath(qtRoot);
        if (sandboxed)
            QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        loaded = !component.isError() && !obj.isNull();
        errors = component.errorString();
    }

private slots:
    void initTestCase()
    {
        m_evilPlugin = evilPluginPath();
        QVERIFY2(!m_evilPlugin.isEmpty(),
                 "EVIL_PLUGIN_PATH not set (build wires it via -DEVIL_PLUGIN_PATH)");
        QVERIFY2(QFile::exists(m_evilPlugin),
                 qPrintable(QStringLiteral("evil plugin missing: ") + m_evilPlugin));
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
        // Blocked by the qmldir check, not by some other failure to load.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("Blocked qmldir .* may not declare a native plugin")));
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
        // <root>/qt stands in for Qt's own root: its allowlisted QtQuick/Linked
        // has a qmldir naming the plugin and no plugin file. The app is
        // <root>/app; the plugin file sits where Qt will look for it.
        const auto stage = [&](const QString& root, QString& viewOut) {
            const QString qtModDir = root + QStringLiteral("/qt/QtQuick/Linked");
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
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("Blocked qmldir .* may not declare a native plugin")));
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
        for (const QString& module : kSharedLogosModules())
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

    // Of Qt's modules an app gets only the allowlisted ones: QtWebView,
    // QtWebEngine and QtRemoteObjects open connections the deny-all network
    // manager never sees, and an app's view runs in Basecamp's process.
    void sandboxAllowsOnlyListedQtModules_data() { qtModuleRows(); }
    void sandboxAllowsOnlyListedQtModules()
    {
        QFETCH(QString, dir);
        QFETCH(bool, allowed);
        if (!allowed)
            QTest::ignoreMessage(QtWarningMsg,
                                 QRegularExpression(QStringLiteral("of Qt's QML modules, apps may use only")));
        bool loaded = false;
        QString errors;
        loadQtModuleView(dir, /*sandboxed=*/true, loaded, errors);
        if (allowed)
            QVERIFY2(loaded, qPrintable(QStringLiteral("allowlisted %1 was blocked: ").arg(dir) + errors));
        else
            QVERIFY2(!loaded, qPrintable(QStringLiteral("SANDBOX BREACH: an app imported %1").arg(dir)));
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
        QString blockedUri, allowedUri;
        stageQtModule(qtRoot, QStringLiteral("QtWebView"), blockedUri);
        stageQtModule(qtRoot, QStringLiteral("QtQuick/SandboxProbe"), allowedUri);
        const QString view = appDir + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral(
            "import QtQml\n"
            "QtObject {\n"
            "    id: root\n"
            "    property var allowed: null\n"
            "    property var blocked: null\n"
            "    property string error: \"\"\n"
            "    Component.onCompleted: {\n"
            "        root.allowed = Qt.createQmlObject(\"import QtQml; import %1; Probe {}\", root)\n"
            "        try { root.blocked = Qt.createQmlObject(\"import QtQml; import %2; Probe {}\", root) }\n"
            "        catch (e) { root.error = String(e) }\n"
            "    }\n"
            "}\n").arg(allowedUri, blockedUri));

        QQmlEngine engine;
        engine.addImportPath(qtRoot);
        QmlSandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        // The log names what was blocked and what an app may use instead.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("Blocked qmldir file import \".*/QtWebView/qmldir\": of Qt's QML modules, "
                           "apps may use only QtQuick, QtQml, QtCore, QML, Qt\\.labs\\.folderlistmodel, "
                           "Qt\\.labs\\.qmlmodels\\.")));
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QVERIFY2(obj->property("allowed").value<QObject*>() != nullptr,
                 "an allowlisted module made from a string did not load, so the block proves nothing");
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
            "import QtQuick.Dialogs\n"
            "import QtQuick.Effects\n"
            "import QtQuick.Shapes\n"
            "import QtQuick.Templates as T\n"
            "import QtQuick.Window\n"
            "import QtQml\n"
            "import QtQml.Models\n"
            "import QtCore\n"
            "import Qt.labs.folderlistmodel\n"
            "import Qt.labs.qmlmodels\n"
            "Item {\n"
            "    property list<Component> parts: [\n"
            "        Component { Button {} }, Component { ColumnLayout {} },\n"
            "        Component { FileDialog {} }, Component { MultiEffect {} },\n"
            "        Component { Shape {} }, Component { T.Control {} },\n"
            "        Component { TableViewDelegate {} }, Component { FolderListModel {} },\n"
            "        Component { TableModel {} }, Component { ObjectModel {} }\n"
            "    ]\n"
            "}\n"));

        QTest::failOnWarning(QRegularExpression(QStringLiteral("Blocked")));
        QQmlEngine engine;
        QmlSandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        QVERIFY(!obj.isNull());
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
        QCOMPARE(engine.interceptUrl(QUrl(url + QStringLiteral("%0A")), QQmlAbstractUrlInterceptor::UrlString), QUrl());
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

    // A theme's icons (the design system's image://logos-icons/<key>), and
    // nothing else under that name; the theme's picture stays the shell's.
    void sandboxAllowsThemeIconsOnly()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_sandbox_icons-XXXXXX"));
        QVERIFY(dir.isValid());
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml", QString());
        const QString key = QStringLiteral("0123456789abcdef0123456789abcdef");
        const QUrl icon(QStringLiteral("image://logos-icons/") + key);
        QCOMPARE(engine.interceptUrl(icon, QQmlAbstractUrlInterceptor::UrlString), icon);
        QCOMPARE(engine.interceptUrl(icon, QQmlAbstractUrlInterceptor::QmlFile), QUrl());
        QCOMPARE(engine.interceptUrl(icon, QQmlAbstractUrlInterceptor::JavaScriptFile), QUrl());
        const QStringList refused = {
            QStringLiteral("image://logos-icons/") + key.toUpper(),
            QStringLiteral("image://logos-icons/") + key + QLatin1Char('0'),
            QStringLiteral("image://logos-icons/") + key.left(31),
            QStringLiteral("image://logos-icons/a/") + key,
            QStringLiteral("image://logos-icons/") + key + QStringLiteral("?x=1"),
            QStringLiteral("image://logos-icons/") + key + QStringLiteral("#f"),
            // Decoded, a newline at the end: a plain `$` matches before it.
            QStringLiteral("image://logos-icons/") + key + QStringLiteral("%0A"),
            QStringLiteral("image://user@logos-icons/") + key,
            QStringLiteral("image://logos-icons:80/") + key,
            QStringLiteral("image://logos-theme/dark/") + key.left(16),
        };
        for (const QString& url : refused)
            QVERIFY2(engine.interceptUrl(QUrl(url), QQmlAbstractUrlInterceptor::UrlString).isEmpty(),
                     qPrintable(url));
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
    // #399: Qt.openUrlExternally hands its URL to the OS (ShellExecute, open,
    // xdg-open). A file the app ships passes the URL interceptor, so the
    // refusal has to come from the call itself, whichever way it is reached.
    // The outside-file and web rows are blocked by the interceptor as well.
    void openUrlExternally_neverReachesTheOs_data()
    {
        QTest::addColumn<QString>("opened");
        QTest::newRow("own file") << QStringLiteral("Qt.openUrlExternally(Qt.resolvedUrl(\"payload.bat\"))");
        QTest::newRow("file outside the app") << QStringLiteral("Qt.openUrlExternally(\"file:///etc/hosts\")");
        QTest::newRow("web link") << QStringLiteral("Qt.openUrlExternally(\"https://example.com\")");
        QTest::newRow("library JS, own file") << QStringLiteral("Lib.open(Qt.resolvedUrl(\"payload.bat\"))");
        QTest::newRow("library JS, file outside the app") << QStringLiteral("Lib.open(\"file:///etc/hosts\")");
        QTest::newRow("library JS, web link") << QStringLiteral("Lib.open(\"https://example.com\")");
    }

    void openUrlExternally_neverReachesTheOs()
    {
        QFETCH(QString, opened);
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        stageOpenUrlApp(dir.path(), opened);

        OsOpenRecorder recorder(this);
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(dir.path() + "/view.qml"));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(obj, qPrintable(component.errorString()));

        reachedNothing();
        QCOMPARE(obj->property("opened").toBool(), false);
    }

    // A WorkerScript's engine has no URL interceptor: before the guard, every
    // one of these reached the OS.
    void openUrlExternally_neverReachesTheOsFromAWorker()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        stageOpenUrlApp(dir.path(), QStringLiteral("false"));
        writeFile(dir.path() + "/view.qml", QStringLiteral(
            "import QtQuick\n"
            "Item {\n"
            "    property var results: []\n"
            "    WorkerScript {\n"
            "        id: worker\n"
            "        source: \"worker.mjs\"\n"
            "        onMessage: (m) => results = results.concat([m.result])\n"
            "        onReadyChanged: if (ready) {\n"
            "            worker.sendMessage({ url: Qt.resolvedUrl(\"payload.bat\").toString() })\n"
            "            worker.sendMessage({ url: \"file:///etc/hosts\" })\n"
            "            worker.sendMessage({ url: \"https://example.com\" })\n"
            "        }\n"
            "    }\n"
            "}\n"));

        OsOpenRecorder recorder(this);
        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(dir.path() + "/view.qml"));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(obj, qPrintable(component.errorString()));
        QTRY_COMPARE_WITH_TIMEOUT(obj->property("results").toList().size(), 3, 10000);

        reachedNothing();
        // Each call ran and was refused (a throw would also reach nothing).
        QCOMPARE(obj->property("results").toStringList(),
                 QStringList({QStringLiteral("false"), QStringLiteral("false"),
                              QStringLiteral("false")}));
    }

    // The guard passes the rest of the Qt object through to QtQuick's provider.
    void openUrlExternally_refusalLeavesTheRestWorking()
    {
        QTemporaryDir dir(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(dir.isValid());
        writeFile(dir.path() + "/view.qml", QStringLiteral(
            "import QtQuick\n"
            "Item {\n"
            "    property int doubleClickInterval: Qt.styleHints.mouseDoubleClickInterval\n"
            "    property bool inputMethodShows: typeof Qt.inputMethod.show === \"function\"\n"
            "    property string platformPlugin: Qt.platform.pluginName\n"
            "}\n"));

        QQmlEngine engine;
        QmlSandbox::configure(&engine, dir.path(), dir.path() + "/view.qml",
                              /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(dir.path() + "/view.qml"));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(obj, qPrintable(component.errorString()));

        QCOMPARE(obj->property("doubleClickInterval").toInt(),
                 QGuiApplication::styleHints()->mouseDoubleClickInterval());
        QVERIFY(obj->property("doubleClickInterval").toInt() > 0);
        QVERIFY(obj->property("inputMethodShows").toBool());
        QCOMPARE(obj->property("platformPlugin").toString(), QGuiApplication::platformName());
    }
};

QTEST_MAIN(QmlSandboxTest)
#include "tst_qml_sandbox.moc"
