// An app's install folder and the QML resource checks (logos-qt-host's lcn::qt::sandbox::refuseViewFolders),
// on real files [Fable's review of the port, §3]. The checks refuse native code anywhere in the folder but the
// backend the host names (`exemptBackend`), and the shell names none (InProcessQmlSurface, the view host's
// main). That holds for every route that gives an app an install folder today:
// - a built-in app: its folder in the bundle (flake.nix, mkEmbeddedUiApp) holds its QML, images, ui/*.cbor,
//   ui/<backend>.lcnbd and artifacts.cbor, and its backend's library goes to lib/logos-core/;
// - an app staged by hand into the user's plugins folder (docs/running-logos-core-nim.md, step 3): the same
//   layout, no library;
// - the node's list of installed packages carries no install folder (the Package Manager's records).
// The Package Manager itself installs a package's whole variant into one folder, its backend's library
// included. A route that opens an app from there must name that library as `exemptBackend`: the second row
// shows the folder refused without it and passing with it.
#include <lcn/qt/QmlSandbox.h>

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QtTest>

class InstalledAppFoldersTest : public QObject {
    Q_OBJECT

private slots:
    // package_manager_ui, built in, with a backend: its folder as the bundle has it passes.
    void aBuiltInAppsFolderPasses()
    {
        const QString dir = qEnvironmentVariable("BASECAMP_TEST_BUILTIN_APP");
        QVERIFY2(QFileInfo(dir).isDir(), "BASECAMP_TEST_BUILTIN_APP: set by nix/unit-tests.nix");
        QVERIFY(QFileInfo::exists(dir + QStringLiteral("/ui/basecamp-app.cbor")));
        QCOMPARE(lcn::qt::sandbox::refuseViewFolders(dir, dir + QStringLiteral("/Main.qml"), QString(), false,
                                                     QStringLiteral("built-in")),
                 QString());
    }

    // The same app's package, its variant laid out as the Package Manager installs it (resources/, data/ and
    // its backend's library in lib/, in one folder): refused as the shell asks today, passing once the
    // backend is named.
    void aPackagesVariantNeedsItsBackendNamed()
    {
        const QString pkg = qEnvironmentVariable("BASECAMP_TEST_UI_PACKAGE");
        QVERIFY2(QFileInfo(pkg).isDir(), "BASECAMP_TEST_UI_PACKAGE: set by nix/unit-tests.nix");
        const QDir variants(pkg + QStringLiteral("/staged/variants"));
        const QStringList ids = variants.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        QVERIFY2(!ids.isEmpty(), qPrintable(variants.path()));
        const QString a = variants.filePath(ids.first());
        QString backend;
        for (QDirIterator it(a + QStringLiteral("/lib"), QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
            const QString f = it.next();
            if (QFileInfo(f).fileName().contains(QLatin1String("_backend"))) backend = QDir(a).relativeFilePath(f);
        }
        QVERIFY2(!backend.isEmpty(), qPrintable(QStringLiteral("no backend library under ") + a + "/lib"));
        const QString entry = a + QStringLiteral("/resources/Main.qml");
        QVERIFY2(QFileInfo::exists(entry), qPrintable(entry));

        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("^Refused the view of \"installed\": .*")
                                                + QRegularExpression::escape(QFileInfo(backend).fileName())));
        const QString refused
            = lcn::qt::sandbox::refuseViewFolders(a, entry, QString(), false, QStringLiteral("installed"));
        qWarning().noquote() << "without exemptBackend:" << refused;
        QVERIFY(!refused.isEmpty());
        QCOMPARE(lcn::qt::sandbox::refuseViewFolders(a, entry, backend, false, QStringLiteral("installed")),
                 QString());
    }
};

QTEST_GUILESS_MAIN(InstalledAppFoldersTest)
#include "installed_app_folders_test.moc"
