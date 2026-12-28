// srcdeps: OfflineCatalogueController.cpp lcn/OfflineCatalogue.cpp lcn/UninstallOrder.cpp lcn/WorkerThreads.cpp utils/CatalogueKey.cpp utils/PublisherKeyring.cpp utils/InstallTrust.cpp utils/BuiltInApps.cpp utils/InstalledPlacement.cpp
// libdeps: basecamp_installer_trust
//
// The settings' "Offline catalogue" [G1479]: it waits for an install that runs, nothing is written before the person's yes, and a window
// that went to another session meanwhile writes into neither. And only the settings' button leads to it.

#include "OfflineCatalogueController.h"
#include "offline_catalogue_fixture.h"

#include <QDirIterator>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QtTest>

using namespace catalogue_fixture;

class OfflineCatalogueControllerTest : public QObject {
    Q_OBJECT

    struct Window {
        Session session;
        QString connected = session.dir;
        bool changing = false;
        OfflineCatalogueController controller{{[this] { return connected.isEmpty() ? nullptr : session.catalogue(); },
                                               [this] { return connected; }, [this] { return changing; }, {}}};
        QSignalSpy offered{&controller, &OfflineCatalogueController::offered};
        QSignalSpy refused{&controller, &OfflineCatalogueController::refused};
        QSignalSpy changed{&controller, &OfflineCatalogueController::changed};
        QString step() const { return controller.state()[QStringLiteral("step")].toString(); }
        QString said() const { return controller.state()[QStringLiteral("said")].toString(); }
        QString kind() const { return controller.state()[QStringLiteral("kind")].toString(); }
        QString good() { return session.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}); }
    };

private slots:
    void yes()
    {
        Window w;
        w.controller.look();
        QTRY_COMPARE(w.kind(), QStringLiteral("empty"));
        const auto before = w.session.all();
        w.controller.add(w.good());
        QVERIFY(w.controller.busy());
        QTRY_COMPARE(w.offered.count(), 1);
        QCOMPARE(w.step(), QStringLiteral("asking"));
        QCOMPARE(w.session.all(), before);
        w.controller.answer(true);
        QTRY_COMPARE(w.changed.count(), 1);
        QVERIFY(!w.controller.busy());
        QVERIFY2(w.said().contains(QStringLiteral("was added")), qPrintable(w.said()));
        QTRY_COMPARE(w.kind(), QStringLiteral("inUse"));

        w.controller.add(w.session.root + QStringLiteral("/cat"));
        QTRY_VERIFY(!w.controller.busy());
        QVERIFY2(w.said().contains(QStringLiteral("Nothing has changed")), qPrintable(w.said()));
        QCOMPARE(w.offered.count(), 1);

        w.controller.remove();
        QTRY_COMPARE(w.changed.count(), 2);
        QVERIFY2(w.said().contains(QStringLiteral("trust anchor remove --kid ") + kOurs), qPrintable(w.said()));
        QTRY_COMPARE(w.kind(), QStringLiteral("empty"));
        QCOMPARE(w.refused.count(), 0);
    }

    void no()
    {
        Window w;
        const auto before = w.session.all();
        w.controller.add(w.good());
        QTRY_COMPARE(w.offered.count(), 1);
        w.controller.answer(false);
        QTRY_VERIFY(!w.controller.busy());
        QTRY_VERIFY(w.session.copyIsGone());
        QCOMPARE(w.session.all(), before);
        w.controller.answer(true);   // a second answer is none
        QTest::qWait(50);
        QCOMPARE(w.session.all(), before);
        QCOMPARE(w.changed.count(), 0);
    }

    void anInstallThatRuns()
    {
        Window w;
        w.changing = true;
        w.controller.add(w.good());
        QCOMPARE(w.step(), QStringLiteral("waiting"));
        QVERIFY(w.controller.busy());   // so no further install is let in
        QTest::qWait(700);
        QVERIFY(w.session.calls.isEmpty());
        w.changing = false;
        QTRY_COMPARE(w.offered.count(), 1);
    }

    void anotherSessionAtTheAnswer()
    {
        Window w;
        const auto before = w.session.all();
        w.controller.add(w.good());
        QTRY_COMPARE(w.offered.count(), 1);
        w.connected = QStringLiteral("/another/session");
        w.controller.answer(true);
        QCOMPARE(w.refused.count(), 1);
        QVERIFY(w.refused.at(0).at(1).toString().contains(QStringLiteral("another session")));
        QVERIFY(!w.controller.busy());
        QTest::qWait(50);
        QCOMPARE(w.session.all(), before);
    }

    void aRefusalIsSaid()
    {
        Window w;
        w.controller.add(w.session.root);
        QTRY_COMPARE(w.refused.count(), 1);
        QVERIFY(w.refused.at(0).at(1).toString().contains(QStringLiteral("no offline catalogue in this folder")));
        QVERIFY(!w.controller.busy());
        QCOMPARE(w.offered.count(), 0);

        w.connected.clear();
        w.controller.add(w.good());
        QCOMPARE(w.refused.count(), 2);
        w.controller.look();
        QCOMPARE(w.kind(), QStringLiteral("nowhere"));
    }

    // No intent, link, start or app: the one caller is the button of the settings page.
    void onlyTheButtonLeadsHere()
    {
        const QString src = QStringLiteral(BASECAMP_SRC_DIR "/..");
        QStringList callers;
        for (const char* dir : {"/app", "/shell", "/launcher", "/src"}) {
            QDirIterator it(src + QString::fromLatin1(dir), {QStringLiteral("*.cpp"), QStringLiteral("*.h"), QStringLiteral("*.qml"), QStringLiteral("*.mm")},
                            QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString file = it.next();
                if (QString::fromUtf8(read(file)).contains(QRegularExpression(QStringLiteral("chooseOfflineCatalogue|removeOfflineCatalogue|m_offlineCatalogue->add"))))
                    callers << QFileInfo(file).fileName();
            }
        }
        callers.sort();
        QCOMPARE(callers, QStringList({QStringLiteral("ContentViews.qml"), QStringLiteral("MainUIBackend.cpp"), QStringLiteral("MainUIBackend.h")}));
        const QString backend = QString::fromUtf8(read(src + QStringLiteral("/app/MainUIBackend.cpp")));
        QCOMPARE(backend.count(QStringLiteral("chooseOfflineCatalogue")), 1);   // its own definition
        QCOMPARE(backend.count(QStringLiteral("m_offlineCatalogue->add")), 1);  // the folder that the person chose
        // An install and another session wait until it is through.
        QCOMPARE(backend.count(QStringLiteral("nodeChangeRefusal(); !no.isEmpty()")), 3);
        QVERIFY(backend.contains(QRegularExpression(QStringLiteral("kPackageConfirmIntents\\.contains\\(intent\\)\\) \\{[^}]*m_offlineCatalogue->busy\\(\\)"))));
    }
};

QTEST_GUILESS_MAIN(OfflineCatalogueControllerTest)
#include "offline_catalogue_controller_test.moc"
