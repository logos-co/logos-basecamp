// A view host that breaks its protocol after its view has opened, in the older start (app/main.cpp).
//
// The host runs the app's own QML, so what it sends is the app's to choose. A control line over the
// limit, or an ERROR line, ends the host; the shell then takes the view down once and tells the person
// why. The surface is the shell's to delete (surface_ownership_test), and here it is the real one, with
// a script in the view host's place.
//
// Since [G1321] viewHostProbe() is 0, so the older start opens no view host at all: this holds the code
// that is still built, for as long as it is.
#include "PluginLoader.h"
#include "UIPluginManager.h"
#include "views/HostControlFrames.h"
#include "views/ViewHostConfinement.h"
#include "views/WaylandProcessQmlSurface.h"

#include <QFile>
#include <QPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

using logos::views::WaylandProcessQmlSurface;

namespace logos::views {
int viewHostProbe() { return kViewHostAbiFloor; }
bool viewHostCanRun() { return true; }
}  // namespace logos::views

class ViewHostFailureTest : public QObject {
    Q_OBJECT

private slots:
    void anOpenViewWhoseHostBreaksOffEndsOnce_data() {
        QTest::addColumn<QString>("sends");  // the script's own line, written to the control connection
        QTest::addColumn<QString>("told");
        QTest::addRow("a line over the limit")
            << QStringLiteral("printf '%*s' %1 x").arg(logos::views::frames::kMaxLine + 1)
            << QStringLiteral("the view host sent a control line over %1 bytes").arg(logos::views::frames::kMaxLine);
        QTest::addRow("an error") << QStringLiteral("printf 'ERROR:it broke\\n'") << QStringLiteral("it broke");
    }

    void anOpenViewWhoseHostBreaksOffEndsOnce() {
        QFETCH(QString, sends);
        QFETCH(QString, told);
        const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
        QVERIFY(!bash.isEmpty());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&dir](const char* name, const QString& text) {
            QFile f(dir.filePath(QString::fromLatin1(name)));
            return f.open(QIODevice::WriteOnly) && f.write(text.toUtf8()) == text.toUtf8().size()
                && f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        // It says it is ready once the test has told the surface to take an unconfined host, and breaks
        // off after the shell's first line to the open view.
        QVERIFY(write("host", QStringLiteral(
            "#!%1\n"
            "for a in \"$@\"; do case $a in --control-fd=*) fd=${a#*=};; esac; done\n"
            "until [ -e \"${0%/*}/go\" ]; do read -r -t 0.05 -u $fd line; done\n"
            "printf 'UNCONFINED-CONTROL\\nREADY\\n' >&$fd\n"
            "read -r -u $fd line\n"
            "%2 >&$fd\n"
            "while read -r -u $fd line; do :; done\n").arg(bash, sends)));
        QVERIFY(write("Main.qml", QStringLiteral("import QtQuick\nItem {}\n")));
        qputenv("BASECAMP_QML_HOST_BIN", dir.filePath(QStringLiteral("host")).toUtf8());
        qputenv("LOGOS_USER_DIR", dir.filePath(QStringLiteral("user")).toUtf8());

        const QString app = QStringLiteral("breaking_app");
        UIPluginManager manager(nullptr);
        QSignalSpy ready(&manager, &UIPluginManager::appReady);
        QSignalSpy notice(&manager, &UIPluginManager::pluginLoadFailedNotice);
        const QVariantList installed{QVariantMap{{QStringLiteral("name"), app},
                                                 {QStringLiteral("view"), QStringLiteral("Main.qml")},
                                                 {QStringLiteral("installDir"), dir.path()},
                                                 {QStringLiteral("installType"), QStringLiteral("user")}}};
        QVERIFY(QMetaObject::invokeMethod(&manager, "onUiPluginsFetched", Q_ARG(QVariantList, installed)));
        manager.loadUiModule(app);
        QPointer<WaylandProcessQmlSurface> surface;
        QTRY_VERIFY2(surface = manager.findChild<WaylandProcessQmlSurface*>(),
                     notice.isEmpty() ? "no surface" : qPrintable(notice.first().at(1).toString()));
        surface->acceptUnconfinedControlForTesting();
        QVERIFY(write("go", {}));

        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(notice.count(), 1, 10000);
        QCOMPARE(notice.first().at(1).toString(),
                 QStringLiteral("breaking_app's view failed: %1. It was closed; open it again.").arg(told));
        QVERIFY(!manager.surfaceFor(app));
        QTRY_VERIFY(!surface);
        manager.shutdown();
        QCOMPARE(notice.count(), 1);
    }
};

QTEST_MAIN(ViewHostFailureTest)
#include "view_host_failure_test.moc"
