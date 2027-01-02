// The one door for the shell's dialogs [G1483], app/dialogs/SheetGate.h: no sheet on the screen while the window is hidden, one word to
// the person each time, a refusal where nobody can be told, and no dialog in the sources that goes past it.

#include "dialogs/ConsentPromptDialog.h"
#include "dialogs/HidingDialog.h"
#include "dialogs/QuitFailedDialog.h"
#include "dialogs/SheetGate.h"
#include "lcn/ConsentPromptService.h"
#include "lcn/AppsComeBack.h"
#include "lcn/HiddenWindow.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

#include <fstream>
#include <iostream>
#include <memory>
#include <vector>

using logos::dialogs::HidingDialog;
using logos::dialogs::QuitFailedDialog;
using logos::dialogs::SheetGate;
using namespace logos::lcn;

namespace {

lcn_trusted_qt_host_v1_t trustingHost() {
    lcn_trusted_qt_host_v1_t t{};
    t.version = LCN_TRUSTED_QT_HOST_VERSION;
    t.size = sizeof t;
    t.trust_dialog = [](void*, void* dialog) { return dialog; };
    return t;
}

QStringList onTheScreen(const QWidget& window) {
    QStringList names;
    for (const QWidget* w : QApplication::topLevelWidgets())
        if (w != &window && w->isVisible()) names << w->objectName();
    names.sort();
    return names;
}

}  // namespace

class SheetGateTest : public QObject {
    Q_OBJECT

private:
    lcn_trusted_qt_host_v1_t m_host = trustingHost();
    std::unique_ptr<QWidget> m_window;
    std::unique_ptr<SheetGate> m_gate;
    bool m_icon = true, m_away = false;

    QDialog* sheet(const QString& name) {
        auto* d = new QDialog(m_window.get());
        d->setObjectName(name);
        d->setWindowModality(Qt::WindowModal);
        connect(d, &QDialog::finished, d, &QObject::deleteLater);
        return d;
    }
    QDialog* named(const QString& name) const { return m_window->findChild<QDialog*>(name); }
    void theX() { m_window->hide(); m_gate->windowHidden(); }
    void back() { m_window->show(); m_gate->windowShown(); }

    std::unique_ptr<ConsentPromptService> secrets() {
        auto s = std::make_unique<ConsentPromptService>(*m_gate, m_window.get(), &m_host);
        s->setLocalRuntimeId("rt");
        s->setCallerAppResolver([](const ConsentCallerIdentity& c) {
            return ConsentCallerApp{QString::fromStdString(c.instanceId), QString::fromStdString(c.moduleName)};
        });
        return s;
    }
    static std::uint64_t ask(ConsentPromptService& s, const std::string& app, QStringList* answers) {
        return s.submitPrompt({"rt", app, app}, {"unlock", "Unlock it", {}, {}}, [app, answers](ConsentPromptOutcome&& out) {
            *answers << QString::fromStdString(app + ": " + out.failureCode + ": " + out.failureDetail);
        });
    }

private slots:
    void init() {
        m_icon = true;
        m_away = false;
        m_window = std::make_unique<QWidget>();
        m_window->setObjectName(QStringLiteral("window"));
        m_gate = std::make_unique<SheetGate>(m_window.get());
        m_gate->setIconProbe([this] { return m_icon; });
        m_gate->setAwayProbe([this] { return m_away; });
        back();
        QTest::qWait(0);
    }
    void cleanup() {
        m_gate.reset();
        m_window.reset();
    }

    // Each kind of question, and the shell's own sheet.
    void nothingStandsAloneOnTheScreen() {
        QStringList answers;   // before the service, which ends what waits when it goes
        auto service = secrets();
        service->setForegroundState(QStringLiteral("wallet"), true);
        theX();
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] { QFAIL("refused, although there is an icon"); });
        m_gate->open(sheet(QStringLiteral("notice")));
        auto* files = sheet(QStringLiteral("files"));
        files->setWindowModality(Qt::NonModal);
        m_gate->open(files);
        QVERIFY(ask(*service, "wallet", &answers) != 0);
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QCOMPARE(m_gate->waiting(), 3);

        back();   // one after another, in their order, the secret last
        for (const char* name : {"confirm", "notice"}) {
            QTRY_COMPARE(onTheScreen(*m_window), QStringList{QString::fromLatin1(name)});
            named(QString::fromLatin1(name))->reject();
        }
        QTRY_COMPARE(onTheScreen(*m_window), (QStringList{QStringLiteral("consentPromptDialog"), QStringLiteral("files")}));
        named(QStringLiteral("consentPromptDialog"))->reject();
        QCOMPARE(answers, QStringList{QStringLiteral("wallet: declined: user declined")});
    }

    void aSheetMadeAndNotDrawnYetHoldsTheWindow() {
        QVERIFY(!m_gate->isBusy());
        auto* made = sheet(QStringLiteral("confirm"));
        m_gate->openForApp(made, [] {});
        QVERIFY(m_gate->isBusy());
        made->reject();
        QVERIFY(!m_gate->isBusy());
    }

    void onceForEachTimeThatItIsHidden() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell);
        QList<bool> marks;
        connect(m_gate.get(), &SheetGate::appWaits, this, [&](bool waits) { marks << waits; });
        theX();
        for (int i = 0; i < 5; ++i) {
            auto* asked = sheet(QStringLiteral("confirm"));
            m_gate->openForApp(asked, [] {});
            asked->reject();   // withdrawn: `finished` comes for a sheet that never was on the screen too
            QCOMPARE(m_gate->waiting(), 0);
            QTest::qWait(1);
        }
        QCOMPARE(tells.count(), 1);
        QCOMPARE(marks, (QList<bool>{true, false, true, false, true, false, true, false, true, false}));
        back();
        theX();
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] {});
        QCOMPARE(tells.count(), 2);
    }

    // The icon brings the window back, and Basecamp is in front a moment later.
    void theWindowThatComesBackSaysNothingAgain() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell);
        theX();
        m_gate->openForApp(sheet(QStringLiteral("first")), [] {});
        QCOMPARE(tells.count(), 1);
        m_away = true;
        back();
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QCOMPARE(tells.count(), 1);
        m_away = false;
        m_gate->look();
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("first")});
        named(QStringLiteral("first"))->reject();
        QTest::qWait(1);
        m_away = true;   // the next time that they do not see it
        m_gate->openForApp(sheet(QStringLiteral("second")), [] {});
        QTRY_COMPARE(tells.count(), 2);
    }

    void theShellsOwnSheetIsNoApp() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell), marks(m_gate.get(), &SheetGate::appWaits);
        theX();
        m_gate->open(sheet(QStringLiteral("notice")));
        QCOMPARE(m_gate->waiting(), 1);
        QCOMPARE(tells.count() + marks.count(), 0);
    }

    void aCrashOfTheWindowSaysItNoSecondTime() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell), marks(m_gate.get(), &SheetGate::appWaits);
        m_window->hide();
        m_gate->windowHidden(true);
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] {});
        QCOMPARE(tells.count(), 0);
        QCOMPARE(marks.count(), 1);
    }

    void theWordOfTheCrash() {
        QTemporaryDir dir;
        const std::filesystem::path session = dir.path().toStdU16String();
        QVERIFY(!wasHidden(session) && !wasTold(session));
        std::ofstream(session / kHiddenFile).close();
        QVERIFY(wasHidden(session) && !wasTold(session));
        std::ofstream(session / kHiddenFile) << kToldWord;
        QVERIFY(wasHidden(session) && wasTold(session));
        forgetHidden(session);
        QVERIFY(!wasHidden(session) && !wasTold(session));
    }

    void theAppsComeBackOnce() {
        QTemporaryDir dir;
        const std::filesystem::path session = dir.path().toStdU16String();
        bool takesAFile = true;
        const auto write = [&](const std::filesystem::path& file, const std::vector<std::uint8_t>& bytes) {
            if (!takesAFile) return false;
            std::ofstream out(file, std::ios::binary);
            return out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())).good();
        };
        // A window that starts at `now` seconds under the logosd `whose`, and finds views of apps.
        const auto come = [&](std::int64_t now, std::uint64_t whose = 7) { return AppsComeBack(session, whose, now * 1000, write).may(now * 1000); };
        const auto aWindowWithoutApps = [&](std::uint64_t whose = 7) { AppsComeBack(session, whose, 1, write); };

        QVERIFY(come(1000));    // logosd has started them, as after a power cut: no window has crashed on them
        QVERIFY(come(1001));    // the first crash
        QVERIFY(!come(1002));   // the second
        QVERIFY(!come(1120));   // and the one before does not count as a time that they came
        QVERIFY(come(1121) && !come(1122));
        QVERIFY(come(900) && !come(901));   // the clock was set back

        QVERIFY(come(902, 8) && come(903, 8) && !come(904, 8));   // Basecamp was started again
        aWindowWithoutApps(9);   // the person opens one in it
        QVERIFY(come(906, 9) && !come(907, 9));
        aWindowWithoutApps(9);
        QVERIFY(!come(908, 9) && come(1026, 9));

        {   // In one window several come, and some of them later.
            QVERIFY(come(3000, 11));
            AppsComeBack second(session, 11, 3001'000, write);
            QVERIFY(second.may(3001'000) && second.may(3002'000) && second.may(3500'000));
            AppsComeBack third(session, 11, 3003'000, write);
            QVERIFY(!third.may(3003'000) && !third.may(3120'000));   // also one that is slower than the window
            QVERIFY(third.may(3121'000) && third.may(3400'000));
            QVERIFY(!come(3122, 11) && come(3241, 11));
        }
        {   // Started by command in a window that stands for long: it has not come back.
            aWindowWithoutApps(12);
            QVERIFY(AppsComeBack(session, 12, 4000'000, write).may(4600'000) && come(4601, 12) && !come(4602, 12));
        }

        QVERIFY(!AppsComeBack({}, 7, 1, write).may(1));
        takesAFile = false;   // what cannot be written down may not be
        QVERIFY(!come(2000, 10) && !come(5000, 9));
    }

    void withoutAnIconAnAppIsRefused() {
        QStringList answers;   // before the service, which ends what waits when it goes
        auto service = secrets();
        int refused = 0;
        theX();
        const auto asks = [&](const QString& name) {
            auto* s = sheet(name);
            m_gate->openForApp(s, [&refused, s] { ++refused; s->reject(); });
        };
        asks(QStringLiteral("first"));
        QVERIFY(ask(*service, "wallet", &answers) != 0);
        m_gate->open(sheet(QStringLiteral("notice")));
        m_icon = false;   // the panel goes
        m_gate->look();
        QCOMPARE(refused, 1);
        const QString closed = QStringLiteral("wallet: unavailable: ") + QString::fromLatin1(kOpenTheWindow);
        QCOMPARE(answers, QStringList{closed});
        asks(QStringLiteral("second"));
        QCOMPARE(refused, 2);
        QCOMPARE(ask(*service, "wallet", &answers), std::uint64_t(0));
        QCOMPARE(answers, (QStringList{closed, closed}));
        QCOMPARE(m_gate->waiting(), 1);   // the shell's own waits all the same

        m_icon = true;    // and comes again
        QVERIFY(ask(*service, "wallet", &answers) != 0);
        asks(QStringLiteral("third"));
        QCOMPARE(refused, 2);
        QCOMPARE(onTheScreen(*m_window), QStringList());
    }

    void aPanelThatGoesIsSeenWithoutAWord() {
        bool refused = false;
        theX();
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [&] { refused = true; });
        m_icon = false;
        QTRY_VERIFY_WITH_TIMEOUT(refused, 8000);
    }

    // The first X: what comes while its sheet is open waits, and its "Close the window" hides the window.
    void aQuestionUnderTheFirstX() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell);
        auto* first = sheet(QStringLiteral("hidingDialog"));
        connect(first, &QDialog::rejected, this, [this] { theX(); });
        m_gate->openBeforeHiding(first);
        QVERIFY(m_gate->isBusy());
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] {});
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("hidingDialog")});
        QCOMPARE(tells.count(), 0);
        first->reject();
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QCOMPARE(m_gate->waiting(), 1);
        QCOMPARE(tells.count(), 1);
    }

    // Minimised, or hidden with the whole program (macOS): as after the X where there is an icon, and as ever where there is none.
    void theSystemsOwnHide() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell);
        m_away = true;
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] { QFAIL("refused, although the window is there"); });
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QCOMPARE(tells.count(), 1);
        m_away = false;
        m_gate->look();
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("confirm")});
        named(QStringLiteral("confirm"))->reject();
        m_away = true;
        m_icon = false;
        m_gate->openForApp(sheet(QStringLiteral("second")), [] { QFAIL("refused, although the window is there"); });
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("second")});
    }

    // The theme's file dialog can stay open for as long as the person likes: the window is usable, with its X and its sheets.
    void aDialogThatLeavesTheWindowUsable() {
        QStringList answers;
        auto service = secrets();
        service->setForegroundState(QStringLiteral("wallet"), true);
        auto* files = sheet(QStringLiteral("files"));
        files->setWindowModality(Qt::NonModal);
        m_gate->open(files);
        QVERIFY(!m_gate->isBusy());
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] { QFAIL("refused, although the window is there"); });
        QCOMPARE(onTheScreen(*m_window), (QStringList{QStringLiteral("confirm"), QStringLiteral("files")}));
        QVERIFY(m_gate->isBusy());
        named(QStringLiteral("confirm"))->reject();
        QVERIFY(ask(*service, "wallet", &answers) != 0);
        QTRY_COMPARE(onTheScreen(*m_window), (QStringList{QStringLiteral("consentPromptDialog"), QStringLiteral("files")}));
        named(QStringLiteral("consentPromptDialog"))->reject();
        theX();
        QCOMPARE(onTheScreen(*m_window), QStringList());
        back();
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());   // it went with the window
    }

    // A Quit that logosd did not answer: what waited comes with the window, and the window hides as ever.
    void afterAQuitThatFailed() {
        QSignalSpy hidden(m_gate.get(), &SheetGate::hiddenChanged);
        m_gate->stop();
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] { QFAIL("refused, although there is an icon"); });
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        m_gate->goOn();
        QTRY_COMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("confirm")});
        named(QStringLiteral("confirm"))->reject();
        theX();
        QCOMPARE(hidden.size(), 1);
        QVERIFY(m_gate->isHidden());
    }

    // The window comes back before the gate goes on, and what became of the Quit is said before what waited, and without a word that an
    // app waits.
    void whatBecameOfTheQuitComesFirst() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell);
        QSignalSpy hidden(m_gate.get(), &SheetGate::hiddenChanged);
        m_gate->stop();
        theX();
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] { QFAIL("refused, although there is an icon"); });
        m_window->show();
        m_gate->goOn();
        m_gate->windowShown();
        m_gate->openNext(sheet(QStringLiteral("quitFailedDialog")));
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("quitFailedDialog")});
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("quitFailedDialog")});
        named(QStringLiteral("quitFailedDialog"))->reject();
        QTRY_COMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("confirm")});
        QCOMPARE(tells.size(), 0);
        QCOMPARE(hidden.size(), 0);
    }

    // The Quit has failed while the person works in another program: nothing opens, and an app that asks has the mark and one message.
    void whoIsNotThereIsTold() {
        QSignalSpy tells(m_gate.get(), &SheetGate::tell), hidden(m_gate.get(), &SheetGate::hiddenChanged);
        QList<bool> marks;
        connect(m_gate.get(), &SheetGate::appWaits, this, [&](bool waits) { marks << waits; });
        const auto asks = [this](const char* name) {
            m_gate->openForApp(sheet(QString::fromLatin1(name)), [] { QFAIL("refused, although the window is there or its icon"); });
        };
        const auto comes = [this] {
            m_gate->goOn();
            m_gate->openNext(sheet(QStringLiteral("quitFailedDialog")));
            for (const char* name : {"quitFailedDialog", "first", "second"}) {
                QTRY_COMPARE(onTheScreen(*m_window), QStringList{QString::fromLatin1(name)});
                named(QString::fromLatin1(name))->reject();
            }
            QTRY_COMPARE(onTheScreen(*m_window), QStringList());
        };
        m_gate->stop();
        m_gate->goOn(false);
        m_gate->windowShown();
        asks("first");
        asks("second");
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QCOMPARE(tells.count(), 1);
        QCOMPARE(marks, QList<bool>{true});
        comes();
        QCOMPARE(marks, (QList<bool>{true, false}));
        QCOMPARE(hidden.count(), 0);

        // The X before they come: hidden as ever. The window alone brings nothing, and whoever has been told is not told again.
        m_gate->stop();
        m_gate->goOn(false);
        asks("first");
        theX();
        QCOMPARE(hidden.count(), 1);
        asks("second");
        QCOMPARE(tells.count(), 2);
        back();
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        comes();
        QCOMPARE(tells.count(), 2);
        theX();   // and the next time is a new one
        asks("third");
        QCOMPARE(tells.count(), 3);
        back();
        QTRY_COMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("third")});
        named(QStringLiteral("third"))->reject();

        // Without an icon nothing opens either; an app waits for as long as the window is there, and is refused after the X.
        m_icon = false;
        m_gate->stop();
        m_gate->goOn(false);
        bool refused = false;
        auto* asked = sheet(QStringLiteral("confirm"));
        m_gate->openForApp(asked, [&refused, asked] { refused = true; asked->reject(); });
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QVERIFY(!refused);
        theX();
        QTRY_VERIFY(refused);
    }

    // A sheet that was open before the Quit stays in front, and is answered first.
    void whatWasOpenBeforeTheQuitStaysInFront() {
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] { QFAIL("refused, although the window is there"); });
        m_gate->stop();
        m_gate->openForApp(sheet(QStringLiteral("second")), [] { QFAIL("refused, although the window is there"); });
        m_gate->goOn();
        m_gate->windowShown();
        m_gate->openNext(sheet(QStringLiteral("quitFailedDialog")));
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("confirm")});
        named(QStringLiteral("confirm"))->reject();
        QTRY_COMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("quitFailedDialog")});
        named(QStringLiteral("quitFailedDialog"))->reject();
        QTRY_COMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("second")});
    }

    // The X while Basecamp quits: the theme's file dialog goes with the window, as at any other time, and nothing is heard of it.
    void aQuitThatHidesTheWindowLeavesNoDialog() {
        QSignalSpy hidden(m_gate.get(), &SheetGate::hiddenChanged);
        auto* files = sheet(QStringLiteral("files"));
        files->setWindowModality(Qt::NonModal);
        m_gate->open(files);
        m_gate->stop();
        QCOMPARE(onTheScreen(*m_window), QStringList{QStringLiteral("files")});
        theX();
        QCOMPARE(onTheScreen(*m_window), QStringList());
        QCOMPARE(hidden.size(), 0);
        QVERIFY(!m_gate->isHidden());
    }

    void aFailedQuitOffersAnother() {
        QuitFailedDialog d(m_window.get(), &m_host);
        QVERIFY(d.isTrusted());
        QVERIFY(d.keepButton()->isDefault());
        QSignalSpy finished(&d, &QDialog::finished);
        d.open();
        d.reject();   // Esc, and the sheet's own X
        QCOMPARE(finished.takeFirst().first().toInt(), int(QDialog::Rejected));
        d.open();
        d.keepButton()->click();
        QCOMPARE(finished.takeFirst().first().toInt(), int(QDialog::Rejected));
        d.open();
        d.retryButton()->click();
        QCOMPARE(finished.takeFirst().first().toInt(), int(QDialog::Accepted));

        lcn_trusted_qt_host_v1_t none{};
        QVERIFY(!QuitFailedDialog(m_window.get(), &none).isTrusted());
    }

    // The window's end closes the first X's sheet, which hides the window at any other time.
    void nobodyHearsOfTheWindowAtTheEnd() {
        QSignalSpy hidden(m_gate.get(), &SheetGate::hiddenChanged);
        m_gate->stop();
        theX();
        back();
        QCOMPARE(hidden.size(), 0);
        QVERIFY(!m_gate->isHidden());
    }

    void nothingOpensAtTheEnd() {
        theX();
        m_gate->openForApp(sheet(QStringLiteral("confirm")), [] {});
        m_gate->stop();
        back();
        QTest::qWait(50);
        QCOMPARE(onTheScreen(*m_window), QStringList());
    }

    void aSecretWaitsForHalfAnHour() {
        std::int64_t now = 1000;
        QStringList answers;
        auto service = secrets();
        service->setClock([&now] { return now; });
        theX();
        ask(*service, "wallet", &answers);
        now += ConsentPromptService::kMaxWaitMs - 1;
        ask(*service, "mail", &answers);
        service->endLate();
        QCOMPARE(answers, QStringList());
        ++now;
        service->endLate();
        QCOMPARE(answers, QStringList{QStringLiteral("wallet: unavailable: nobody answered in 30 minutes")});
        QCOMPARE(service->waitingAppIds(), QSet<QString>{QStringLiteral("mail")});
    }

    void theFirstXSaysWhereTheIconIs() {
        QTemporaryDir dir;
        const QString user = dir.filePath(QStringLiteral("not made yet"));
        QVERIFY(!HidingDialog::wasShown(user));
        HidingDialog::setShown(user);
        QVERIFY(HidingDialog::wasShown(user));

        for (const bool icon : {true, false}) {
            HidingDialog d(icon, m_window.get(), &m_host);
            QVERIFY(d.isTrusted());
            const QString body = d.findChild<QLabel*>(QStringLiteral("hidingBody"))->text();
            QCOMPARE(body.contains(QStringLiteral("icon")), icon);
            QVERIFY(d.closeButton()->isDefault());
            QSignalSpy finished(&d, &QDialog::finished);
            d.open();
            d.reject();   // Esc, and the sheet's own X
            QCOMPARE(finished.takeFirst().first().toInt(), int(QDialog::Rejected));
        }
    }

    // Every dialog of the shell goes through the gate. What shows itself otherwise is listed, with the reason.
    void noOtherDoor() {
        const QString root = qEnvironmentVariable("BASECAMP_SOURCE_DIR");
        if (root.isEmpty()) {
            std::cout << "[LEFT OUT] every dialog goes through the gate: there are no sources beside this program" << std::endl;
            QSKIP("no sources beside this program");
        }
        const QMap<QString, QString> known{
            {QStringLiteral("app/MainUIBackend.cpp: box->open();"), QStringLiteral("a box in the file dialog that is open")},
            {QStringLiteral("app/dialogs/SheetGate.cpp: if (holdsTheWindow(sheet)) sheet->open();"), QStringLiteral("the gate")},
            {QStringLiteral("app/dialogs/SheetGate.cpp: else sheet->show();"), QStringLiteral("the gate")},
            {QStringLiteral("app/macos/trafficLightsTitleBar.cpp: connect(m_minBtn, &QPushButton::clicked, this, [this]() { window()->showMinimized(); });"), QStringLiteral("the person's click")},
            {QStringLiteral("app/window.cpp: m_trafficLightsTitleBar->show();"), QStringLiteral("a part of the window")},
            {QStringLiteral("app/window.cpp: m_trayIcon->show();"), QStringLiteral("the icon")},
            {QStringLiteral("shell/BasecampShellModule.cpp: w->show();"), QStringLiteral("an app's page in its tab")},
            {QStringLiteral("shell/BasecampShellModule.cpp: m_window->show();"), QStringLiteral("the window at the start")},
            {QStringLiteral("src/WorkspaceArea.cpp: if (QWidget* w = pluginWidget()) w->show();"), QStringLiteral("an app's page in its tab")},
            {QStringLiteral("src/WorkspaceArea.cpp: if (auto* w = d->widget()) w->show();"), QStringLiteral("an app's page in its tab")},
            {QStringLiteral("src/WorkspaceArea.cpp: m_welcomeDock->show();"), QStringLiteral("a tab")},
            {QStringLiteral("src/WorkspaceArea.cpp: dock->show();"), QStringLiteral("a tab")},
            {QStringLiteral("src/WorkspaceArea.cpp: m_welcomeDock->setVisible(true);"), QStringLiteral("a tab")},
            {QStringLiteral("src/WorkspaceArea.cpp: d->setVisible(true);"), QStringLiteral("a tab")},
            {QStringLiteral("src/WorkspaceArea.cpp: m_tabBarSpacer->setVisible(true);"), QStringLiteral("a part of the window")},
        };
        // What the shell and its page are built of.
        QStringList files;
        for (const auto& [list, base] : {std::pair{QStringLiteral("shell/CMakeLists.txt"), QStringLiteral("shell/")},
                                         std::pair{QStringLiteral("src/CMakeLists.txt"), QStringLiteral("src/")}}) {
            QFile f(QDir(root).filePath(list));
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.fileName()));
            const QRegularExpression source(QStringLiteral(R"(^\s+([\w./]+\.(?:cpp|mm))\s*$)"), QRegularExpression::MultilineOption);
            for (auto it = source.globalMatch(QString::fromUtf8(f.readAll())); it.hasNext();)
                files << QDir::cleanPath(base + it.next().captured(1));
        }
        QVERIFY(files.contains(QStringLiteral("app/window.cpp")) && files.contains(QStringLiteral("app/lcn/ConsentPromptService.cpp")));
        const QRegularExpression opens(QStringLiteral(
            R"((?:->|\.)(?:open|exec|popup|show|showNormal|showMaximized|showMinimized|showFullScreen)\(\)|)"
            R"(Q\w*Dialog::get\w+\(|QMessageBox::(?:about|critical|information|question|warning)\(|setVisible\(true\))"));
        QStringList others;
        QSet<QString> met;
        for (const QString& file : std::as_const(files)) {
            QFile f(QDir(root).filePath(file));
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(file));
            for (const QByteArray& raw : f.readAll().split('\n')) {
                const QString line = QString::fromUtf8(raw).section(QStringLiteral("//"), 0, 0).trimmed();
                if (!opens.match(line).hasMatch()) continue;
                const QString place = file + QStringLiteral(": ") + line;
                // A part of a dialog that is made.
                if (line.contains(QStringLiteral("setVisible(true)")) && file.startsWith(QStringLiteral("app/dialogs/"))) continue;
                if (known.contains(place)) met << place;
                else others << place;
            }
        }
        QVERIFY2(others.isEmpty(), qPrintable(QStringLiteral("not through SheetGate:\n") + others.join(QLatin1Char('\n'))));
        QCOMPARE(met.size(), known.size());   // the list holds nothing that is gone
    }
};

QTEST_MAIN(SheetGateTest)
#include "tst_sheet_gate.moc"
