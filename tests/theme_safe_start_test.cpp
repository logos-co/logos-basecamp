// libdeps: Logos::DesignSystem
//
// A start in Dark that keeps the saved theme (ThemeSafeStart): asked for, or
// after a start with the theme that didn't get going. What Settings says about
// it is tst_AppearanceView.qml's.
#include "ThemeSafeStart.h"

#include <ThemeManager.h>
#include <ThemeStore.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

class ThemeSafeStartTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        const QString themes = m_dir.filePath(QStringLiteral("themes"));
        QVERIFY(QDir().mkpath(themes + "/test.safe"));
        QFile file(themes + "/test.safe/theme.json");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{\"formatVersion\": 1, \"id\": \"test.safe\", \"name\": \"Safe\", \"author\": \"tests\","
                   " \"mode\": \"dark\", \"palette\": {\"background\": \"#202830\"}}");
        file.close();
        m_themes = std::make_unique<Logos::ThemeManager>(themes);
        m_marker = m_dir.filePath(QStringLiteral("theme-starting"));
        QFile::remove(m_marker);
    }

    void cleanup()
    {
        qunsetenv("LOGOS_NEW_INSTANCE");
        m_themes->select(QStringLiteral("dark"));
        m_themes.reset();
    }

    void aStartInDarkLeavesNoMarker()
    {
        m_themes->select(QStringLiteral("dark"));
        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QVERIFY(!QFileInfo::exists(m_marker));
        QVERIFY(start.setAside().isNull());
    }

    void aStartWithAThemeLeavesAMarkerUntilItFinishes()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QVERIFY(QFileInfo::exists(m_marker));
        QCOMPARE(store()->current(), QStringLiteral("test.safe"));
        QVERIFY(start.setAside().isNull());
        start.finish();
        QVERIFY(!QFileInfo::exists(m_marker));
    }

    // The marker of a start that didn't finish: Dark, the saved theme kept.
    void anUnfinishedStartShowsDarkAndKeepsTheSavedTheme()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        { const ThemeSafeStart crashed(m_themes.get(), m_marker, false); }
        QVERIFY(QFileInfo::exists(m_marker));

        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QCOMPARE(store()->current(), QStringLiteral("dark"));
        QCOMPARE(store()->saved(), QStringLiteral("test.safe"));
        QCOMPARE(start.setAside().toMap(),
                 (QVariantMap{ { "id", "test.safe" }, { "reason", "unfinished" } }));
        QVERIFY2(!QFileInfo::exists(m_marker), "this start isn't with the theme");

        // Settings' "Use … again".
        QVERIFY(m_themes->preview(QStringLiteral("test.safe")));
        QCOMPARE(store()->current(), QStringLiteral("test.safe"));
    }

    void askedShowsDarkAndKeepsTheSavedTheme()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        const ThemeSafeStart start(m_themes.get(), m_marker, true);
        QCOMPARE(store()->current(), QStringLiteral("dark"));
        QCOMPARE(store()->saved(), QStringLiteral("test.safe"));
        QCOMPARE(start.setAside().toMap(),
                 (QVariantMap{ { "id", "test.safe" }, { "reason", "asked" } }));
        QVERIFY(!QFileInfo::exists(m_marker));
    }

    // Under Dark there is nothing to set aside, asked or not.
    void nothingIsSetAsideUnderDark()
    {
        m_themes->select(QStringLiteral("dark"));
        QFile marker(m_marker);
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        const ThemeSafeStart start(m_themes.get(), m_marker, true);
        QVERIFY(start.setAside().isNull());
        QVERIFY(!QFileInfo::exists(m_marker));
    }

    // A second instance on the user directory (--new-instance) keeps no
    // marker: the first one's is neither read nor removed. Asked, it is Dark.
    void aSecondInstanceLeavesTheFirstsMarkerAlone()
    {
        const QString themes = m_dir.filePath(QStringLiteral("themes"));
        QCOMPARE(ThemeSafeStart::markerFor(themes), m_marker);
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        const ThemeSafeStart first(m_themes.get(), ThemeSafeStart::markerFor(themes), false);
        QVERIFY(QFileInfo::exists(m_marker));

        qputenv("LOGOS_NEW_INSTANCE", "1");
        const QString none = ThemeSafeStart::markerFor(themes);
        QVERIFY(none.isEmpty());
        QTest::failOnWarning(QRegularExpression(QStringLiteral("ThemeSafeStart")));
        const ThemeSafeStart second(m_themes.get(), none, false);
        QCOMPARE(store()->current(), QStringLiteral("test.safe"));
        QVERIFY(second.setAside().isNull());
        second.finish();
        QVERIFY2(QFileInfo::exists(m_marker), "the first instance's");

        const ThemeSafeStart asked(m_themes.get(), none, true);
        QCOMPARE(store()->current(), QStringLiteral("dark"));
        QCOMPARE(asked.setAside().toMap().value("reason").toString(), QStringLiteral("asked"));
        QVERIFY(QFileInfo::exists(m_marker));
        first.finish();
    }

    // A folder at the marker's path isn't a marker: starts go on with the
    // theme, and the folder is left as it is.
    void aFolderAtTheMarkerIsLeftAlone()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        QVERIFY(QDir().mkpath(m_marker + "/inside"));
        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QCOMPARE(store()->current(), QStringLiteral("test.safe"));
        QVERIFY(start.setAside().isNull());
        start.finish();
        QVERIFY(QFileInfo(m_marker + "/inside").isDir());
        QVERIFY(QDir(m_marker).removeRecursively());
    }

#ifdef Q_OS_UNIX
    // Something planted at the marker's path is never opened: a FIFO would
    // hold the start for good.
    void aFifoAtTheMarkerDoesNotHoldTheStart()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        QCOMPARE(::mkfifo(QFile::encodeName(m_marker).constData(), 0600), 0);
        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QCOMPARE(store()->current(), QStringLiteral("dark"));
        QVERIFY(!QFileInfo(m_marker).exists());
    }

    // A link there is replaced, not written through.
    void aLinkAtTheMarkerIsNotWrittenThrough()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        const QString outside = m_dir.filePath(QStringLiteral("outside"));
        QVERIFY(QFile::link(outside, m_marker));
        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QVERIFY(!QFileInfo::exists(outside));
        QVERIFY(QFileInfo(m_marker).isFile());
        QVERIFY(!QFileInfo(m_marker).isSymLink());
        start.finish();
        QVERIFY(!QFileInfo::exists(m_marker));
    }

    // A link to a folder is no marker either: the link goes, the folder
    // stays, and the start leaves its own marker.
    void aLinkToAFolderAtTheMarkerIsReplaced()
    {
        QVERIFY(m_themes->select(QStringLiteral("test.safe")));
        const QString folder = m_dir.filePath(QStringLiteral("folder"));
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(QFile::link(folder, m_marker));
        const ThemeSafeStart start(m_themes.get(), m_marker, false);
        QCOMPARE(store()->current(), QStringLiteral("test.safe"));
        QVERIFY(QFileInfo(folder).isDir());
        QVERIFY(QFileInfo(m_marker).isFile());
        QVERIFY(!QFileInfo(m_marker).isSymLink());
        start.finish();
        QVERIFY(!QFileInfo::exists(m_marker));
        QVERIFY(QFileInfo(folder).isDir());
    }
#endif

private:
    static Logos::ThemeStore* store() { return Logos::ThemeStore::instance(); }

    QTemporaryDir m_dir;
    std::unique_ptr<Logos::ThemeManager> m_themes;
    QString m_marker;
};

QTEST_MAIN(ThemeSafeStartTest)
#include "theme_safe_start_test.moc"
