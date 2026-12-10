// srcdeps: views/ViewHostEnvironment.cpp
//
// What the shell passes a view host from its own environment (ViewHostEnvironment.h; Fable's code
// review of core's entry, "The variables the shell still passes"): Qt's path variables with only the
// entries the confined host reads, the others named; fontconfig's within the store or /etc/fonts; the
// person's locale, without paths.

#include "views/ViewHostEnvironment.h"

#include <QDir>
#include <QFile>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>

using logos::views::viewHostPassedEnvironment;
using logos::views::viewHostReadableFor;
using logos::views::ViewHostReadable;

class TestViewHostEnvironment : public QObject {
    Q_OBJECT

    // A bundle laid out as the portable one: bin/<host>, lib/qt/plugins, lib/qt/qml; and a folder
    // outside it.
    struct Layout {
        QTemporaryDir root;
        QString bin, host, plugins, qml, outside, outsideLib;
        Layout() {
            const QString r = QDir(root.path()).canonicalPath();
            bin = r + QStringLiteral("/bundle/bin");
            host = bin + QStringLiteral("/basecamp-qml-host");
            plugins = r + QStringLiteral("/bundle/lib/qt/plugins");
            qml = r + QStringLiteral("/bundle/lib/qt/qml");
            outside = r + QStringLiteral("/dev-build/plugins");
            outsideLib = r + QStringLiteral("/bundle-lib-look-alike/lib");
            for (const QString& d : {bin, plugins, qml, outside, outsideLib}) QDir().mkpath(d);
            QFile f(host);
            if (f.open(QIODevice::WriteOnly)) f.write("#!/bin/sh\n");
        }
    };

private slots:
    void theBundlesOwnFoldersAreReadable()
    {
        Layout l;
        QVERIFY(l.root.isValid());
        const ViewHostReadable r = viewHostReadableFor(l.host);
        QVERIFY(r.qtRoots.contains(l.bin));
        QVERIFY(r.qtRoots.contains(QFileInfo(l.bin + QStringLiteral("/../lib")).canonicalFilePath()));
        QVERIFY(!r.qtRoots.contains(QFileInfo(l.outsideLib).canonicalFilePath()));
    }

    void onlyTheEntriesTheHostReadsArePassed()
    {
        Layout l;
        const ViewHostReadable r = viewHostReadableFor(l.host);
        QProcessEnvironment from;
        const QChar sep = QDir::listSeparator();
        from.insert(QStringLiteral("QT_PLUGIN_PATH"), l.outside + sep + l.plugins);
        from.insert(QStringLiteral("QML2_IMPORT_PATH"), l.qml + sep + QStringLiteral("relative/qml") + sep + sep);
        from.insert(QStringLiteral("QML_IMPORT_PATH"), l.outside);
        // A path through `..` that leaves the bundle is judged where it ends.
        from.insert(QStringLiteral("LD_LIBRARY_PATH"), l.bin + QStringLiteral("/../../bundle-lib-look-alike/lib"));
        from.insert(QStringLiteral("QT_LOGGING_RULES"), QStringLiteral("qt.qpa.*=true"));
        from.insert(QStringLiteral("HOME"), QStringLiteral("/home/someone"));
        from.insert(QStringLiteral("QT_QPA_PLATFORM_PLUGIN_PATH"), l.plugins);

        QStringList dropped;
        const QProcessEnvironment out = viewHostPassedEnvironment(from, r, &dropped);
        QCOMPARE(out.value(QStringLiteral("QT_PLUGIN_PATH")), l.plugins);
        QCOMPARE(out.value(QStringLiteral("QML2_IMPORT_PATH")), l.qml);
        QVERIFY2(!out.contains(QStringLiteral("QML_IMPORT_PATH")), "a variable with no entry left is not passed");
        QVERIFY(!out.contains(QStringLiteral("LD_LIBRARY_PATH")));
        QCOMPARE(out.value(QStringLiteral("QT_LOGGING_RULES")), QStringLiteral("qt.qpa.*=true"));
        QVERIFY2(!out.contains(QStringLiteral("HOME")), "only the listed variables pass");
        QVERIFY(!out.contains(QStringLiteral("QT_QPA_PLATFORM_PLUGIN_PATH")));

        QCOMPARE(dropped.size(), 4);
        QVERIFY(dropped.contains(QStringLiteral("QT_PLUGIN_PATH: ") + l.outside));
        QVERIFY(dropped.contains(QStringLiteral("QML2_IMPORT_PATH: relative/qml")));
        QVERIFY(dropped.contains(QStringLiteral("QML_IMPORT_PATH: ") + l.outside));
        QVERIFY(dropped.contains(QStringLiteral("LD_LIBRARY_PATH: ") + l.bin
                                 + QStringLiteral("/../../bundle-lib-look-alike/lib")));
    }

    void anEntryThatIsNotThereIsNotPassed()
    {
        Layout l;
        QProcessEnvironment from;
        from.insert(QStringLiteral("QT_PLUGIN_PATH"), l.plugins + QStringLiteral("/gone"));
        QStringList dropped;
        const QProcessEnvironment out = viewHostPassedEnvironment(from, viewHostReadableFor(l.host), &dropped);
        QVERIFY(!out.contains(QStringLiteral("QT_PLUGIN_PATH")));
        QCOMPARE(dropped, QStringList{QStringLiteral("QT_PLUGIN_PATH: ") + l.plugins + QStringLiteral("/gone")});
    }

    void theLocalePassesWithoutPaths()
    {
        Layout l;
        QProcessEnvironment from;
        from.insert(QStringLiteral("LANG"), QStringLiteral("pt_BR.UTF-8"));
        from.insert(QStringLiteral("LANGUAGE"), QStringLiteral("pt_BR:en"));
        from.insert(QStringLiteral("LC_TIME"), QStringLiteral("en_GB.UTF-8"));
        // glibc reads a name with a '/' as a path to locale data.
        from.insert(QStringLiteral("LC_CTYPE"), QStringLiteral("/home/someone/locale/xx_XX"));
        from.insert(QStringLiteral("LC_PAPER"), QStringLiteral("de_DE.UTF-8"));
        from.insert(QStringLiteral("LOCPATH"), QStringLiteral("/home/someone/locale"));
        QStringList dropped;
        const QProcessEnvironment out = viewHostPassedEnvironment(from, viewHostReadableFor(l.host), &dropped);
        QCOMPARE(out.value(QStringLiteral("LANG")), QStringLiteral("pt_BR.UTF-8"));
        QCOMPARE(out.value(QStringLiteral("LANGUAGE")), QStringLiteral("pt_BR:en"));
        QCOMPARE(out.value(QStringLiteral("LC_TIME")), QStringLiteral("en_GB.UTF-8"));
        QVERIFY(!out.contains(QStringLiteral("LC_CTYPE")));
        QVERIFY2(!out.contains(QStringLiteral("LC_PAPER")), "only the categories Qt reads");
        QVERIFY2(!out.contains(QStringLiteral("LOCPATH")), "a path to locale data is not passed");
        QCOMPARE(dropped, QStringList{QStringLiteral("LC_CTYPE: /home/someone/locale/xx_XX")});
    }

    void fontconfigsOwnFilesWithinTheirRoots()
    {
        Layout l;
        ViewHostReadable r = viewHostReadableFor(l.host);
        // As if the system's font configuration were this folder (a test cannot rely on /etc/fonts).
        const QString fonts = QFileInfo(l.root.path()).canonicalFilePath() + QStringLiteral("/etc-fonts");
        QDir().mkpath(fonts);
        QFile conf(fonts + QStringLiteral("/fonts.conf"));
        QVERIFY(conf.open(QIODevice::WriteOnly));
        conf.close();
        r.fontConfigRoots = {fonts};

        QProcessEnvironment from;
        from.insert(QStringLiteral("FONTCONFIG_FILE"), fonts + QStringLiteral("/fonts.conf"));
        from.insert(QStringLiteral("FONTCONFIG_PATH"), l.outside + QDir::listSeparator() + fonts);
        QStringList dropped;
        QProcessEnvironment out = viewHostPassedEnvironment(from, r, &dropped);
        QCOMPARE(out.value(QStringLiteral("FONTCONFIG_FILE")), fonts + QStringLiteral("/fonts.conf"));
        QCOMPARE(out.value(QStringLiteral("FONTCONFIG_PATH")), fonts);
        QCOMPARE(dropped, QStringList{QStringLiteral("FONTCONFIG_PATH: ") + l.outside});

        // The bundle's Qt folders are not fontconfig's.
        from.insert(QStringLiteral("FONTCONFIG_FILE"), l.plugins);
        dropped.clear();
        out = viewHostPassedEnvironment(from, r, &dropped);
        QVERIFY(!out.contains(QStringLiteral("FONTCONFIG_FILE")));
    }
};

QTEST_MAIN(TestViewHostEnvironment)
#include "view_host_environment_test.moc"
