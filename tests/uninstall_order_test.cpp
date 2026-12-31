// srcdeps: lcn/UninstallOrder.cpp lcn/WorkerThreads.cpp
//
// A package's uninstall respects each step's answer (Fable's F6 on 70b4d0a; UninstallOrder.h):
// nothing goes while an instance runs, a pin or a retirement that fails keeps the package, and the
// package is removed once, after every instance.

#include "lcn/UninstallOrder.h"

#include <QCoreApplication>
#include <QHash>
#include <QTest>
#include <QThread>

using logos::lcn::kRetireTries;
using logos::lcn::kStopPollMs;
using logos::lcn::kStopWaitMs;
using logos::lcn::runOffThread;
using logos::lcn::runUninstall;
using logos::lcn::UninstallInstance;
using logos::lcn::UninstallOps;

namespace {

// A node: each instance reads `state` until it was asked to stop, then `stopping` for
// `stoppingReads` reads, then `after` (`unloaded` by default; empty: gone).
struct Node {
    struct Inst {
        QString state = QStringLiteral("ready");
        bool stopped = false;
        int stoppingReads = 0;
        QString after = QStringLiteral("unloaded");
        bool ignoresStop = false;
    };
    QHash<QString, Inst> instances;
    QStringList log;
    int waits = 0;
    bool stateUnreadable = false;
    int retireRefusals = 0;   // this many retirements refused
    QString refuseRetireOf;   // every retirement of this instance refused
    bool pinRefused = false;
    bool autoRefused = false;  // revoke-auto-grants refused

    UninstallOps ops() {
        UninstallOps o;
        o.cliGrants = [this](const QString& i) { return QStringList{QStringLiteral("g-") + i}; };
        o.stop = [this](const UninstallInstance& i) {
            log << QStringLiteral("stop ") + i.instance;
            if (!instances[i.instance].ignoresStop) instances[i.instance].stopped = true;
        };
        o.stateOf = [this](const UninstallInstance& i, QString* err) -> std::optional<QString> {
            if (stateUnreadable) {
                *err = QStringLiteral("deadline");
                return std::nullopt;
            }
            Inst& in = instances[i.instance];
            if (!in.stopped) return in.state;
            if (in.stoppingReads > 0) {
                --in.stoppingReads;
                return QStringLiteral("stopping");
            }
            return in.after;
        };
        o.revokeAutoGrants = [this](const QString& i, const QString& p, QString* err) {
            log << QStringLiteral("auto %1 %2").arg(i, p);
            if (autoRefused) *err = QStringLiteral("refused");
            return !autoRefused;
        };
        o.clearPin = [this](const QString& m, QString* err) {
            log << QStringLiteral("unpin ") + m;
            if (pinRefused) *err = QStringLiteral("refused");
            return !pinRefused;
        };
        o.retire = [this](const QString& i, QString* err) {
            log << QStringLiteral("retire ") + i;
            if (i == refuseRetireOf) {
                *err = QStringLiteral("NOT_READY");
                return false;
            }
            if (retireRefusals > 0) {
                --retireRefusals;
                *err = QStringLiteral("NOT_READY");
                return false;
            }
            return true;
        };
        o.revokeGrant = [this](const QString& g, QString*) {
            log << QStringLiteral("revoke ") + g;
            return true;
        };
        o.removePackage = [this](const QString& p, const QString& v, QString*) {
            log << QStringLiteral("remove %1@%2").arg(p, v);
            return true;
        };
        o.wait = [this](int) { ++waits; };
        return o;
    }

    int count(const QString& prefix) const {
        int n = 0;
        for (const QString& l : log) n += l.startsWith(prefix) ? 1 : 0;
        return n;
    }
};

const std::vector<UninstallInstance> kOne{{QStringLiteral("chat"), QStringLiteral("chat_ui_backend")}};

}  // namespace

class TestUninstallOrder : public QObject {
    Q_OBJECT
private slots:
    void aBackendThatDoesNotStopEndsTheUninstall();
    void aStateThatCannotBeReadEndsTheUninstall();
    void stoppedMeansUnloadedErrorOrGone();
    void aRetirementThatFailsKeepsThePackage();
    void aPinThatCannotBeClearedKeepsThePackage();
    void twoInstancesBothStopBeforeAnythingGoesAndThePackageGoesOnce();
    void aLaterInstanceThatFailsSaysTheEarlierOnesAreRetired();
    void noInstanceRevokesItsAutomaticGrantsAndRemovesIt();
    void theWorkRunsOffTheGuiThreadAndAnswersOnIt();
    void aListThatCannotBeReadPicksNoInstances();
    void aRevokeOfAutomaticGrantsThatFailsKeepsThePackage();
    void withoutItsVersionNothingOfAPackageIsTouched();
};

// Planted control: the same backend, stopping for three reads and then unloaded, is uninstalled.
void TestUninstallOrder::aBackendThatDoesNotStopEndsTheUninstall() {
    Node n;
    n.instances[QStringLiteral("chat")].ignoresStop = true;
    QString err;
    QVERIFY(!runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
    QVERIFY2(err.contains(QStringLiteral("chat did not stop (it is ready)")), qUtf8Printable(err));
    QCOMPARE(n.log, QStringList{QStringLiteral("stop chat")});
    QCOMPARE(n.waits, kStopWaitMs / kStopPollMs);

    Node control;
    control.instances[QStringLiteral("chat")].stoppingReads = 3;
    QString none;
    QVERIFY2(runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), control.ops(), &none),
             qUtf8Printable(none));
    QCOMPARE(control.waits, 3);
    QCOMPARE(control.log, (QStringList{QStringLiteral("stop chat"), QStringLiteral("auto chat chat_ui"),
                                       QStringLiteral("unpin chat_ui_backend"), QStringLiteral("retire chat"),
                                       QStringLiteral("revoke g-chat"), QStringLiteral("remove chat_ui@1.0.0")}));
}

void TestUninstallOrder::aStateThatCannotBeReadEndsTheUninstall() {
    Node n;
    n.stateUnreadable = true;
    QString err;
    QVERIFY(!runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
    QVERIFY2(err.contains(QStringLiteral("whether chat stopped could not be read: deadline")), qUtf8Printable(err));
    QCOMPARE(n.log, QStringList{QStringLiteral("stop chat")});
}

void TestUninstallOrder::stoppedMeansUnloadedErrorOrGone() {
    for (const QString& after : {QStringLiteral("unloaded"), QStringLiteral("error"), QString()}) {
        Node n;
        n.instances[QStringLiteral("chat")].after = after;
        QString err;
        QVERIFY2(runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err), qUtf8Printable(err));
        QCOMPARE(n.count(QStringLiteral("remove ")), 1);
    }
    // `loaded` and `stopping` are not stopped.
    for (const QString& after : {QStringLiteral("loaded"), QStringLiteral("stopping")}) {
        Node n;
        n.instances[QStringLiteral("chat")].after = after;
        QString err;
        QVERIFY(!runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
        QCOMPARE(n.count(QStringLiteral("remove ")), 0);
    }
}

// Planted control: refused while the realization's cleanup runs, then taken, it goes on.
void TestUninstallOrder::aRetirementThatFailsKeepsThePackage() {
    Node n;
    n.retireRefusals = 1000;
    QString err;
    QVERIFY(!runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
    QVERIFY2(err.contains(QStringLiteral("chat could not be retired: NOT_READY")), qUtf8Printable(err));
    QCOMPARE(n.count(QStringLiteral("retire ")), kRetireTries);
    QCOMPARE(n.count(QStringLiteral("remove ")), 0);
    QCOMPARE(n.count(QStringLiteral("revoke ")), 0);

    Node control;
    control.retireRefusals = 2;
    QVERIFY(runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), control.ops(), &err));
    QCOMPARE(control.count(QStringLiteral("retire ")), 3);
    QCOMPARE(control.count(QStringLiteral("remove ")), 1);
}

void TestUninstallOrder::aPinThatCannotBeClearedKeepsThePackage() {
    Node n;
    n.pinRefused = true;
    QString err;
    QVERIFY(!runUninstall(kOne, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
    QVERIFY2(err.contains(QStringLiteral("the pin of chat_ui_backend could not be cleared: refused")), qUtf8Printable(err));
    QCOMPARE(n.count(QStringLiteral("retire ")), 0);
    QCOMPARE(n.count(QStringLiteral("remove ")), 0);
}

// 70b4d0a ran the whole teardown per instance: the first pass cleared the pin and removed the
// package while the second instance still ran.
void TestUninstallOrder::twoInstancesBothStopBeforeAnythingGoesAndThePackageGoesOnce() {
    Node n;
    const std::vector<UninstallInstance> two{{QStringLiteral("a"), QStringLiteral("chat_ui_backend")},
                                             {QStringLiteral("b"), QStringLiteral("chat_ui_backend")}};
    n.instances[QStringLiteral("b")].stoppingReads = 2;
    QString err;
    QVERIFY2(runUninstall(two, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err), qUtf8Printable(err));
    QCOMPARE(n.log, (QStringList{QStringLiteral("stop a"), QStringLiteral("stop b"), QStringLiteral("auto a chat_ui"),
                                 QStringLiteral("unpin chat_ui_backend"), QStringLiteral("retire a"),
                                 QStringLiteral("revoke g-a"), QStringLiteral("auto b chat_ui"),
                                 QStringLiteral("retire b"), QStringLiteral("revoke g-b"),
                                 QStringLiteral("remove chat_ui@1.0.0")}));

    // The second one never stops: nothing of the package goes, the first instance's teardown included.
    Node stuck;
    stuck.instances[QStringLiteral("b")].ignoresStop = true;
    QVERIFY(!runUninstall(two, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), stuck.ops(), &err));
    QCOMPARE(stuck.log, (QStringList{QStringLiteral("stop a"), QStringLiteral("stop b")}));
}

// Fable's smaller point on f6fe657: one instance is retired before the next one's teardown starts,
// so a failure at the second leaves the first retired. The message says so, and that uninstalling
// again finishes. Planted control: a failure at the first names nothing as retired.
void TestUninstallOrder::aLaterInstanceThatFailsSaysTheEarlierOnesAreRetired() {
    const std::vector<UninstallInstance> two{{QStringLiteral("a"), QStringLiteral("chat_ui_backend")},
                                             {QStringLiteral("b"), QStringLiteral("chat_ui_backend")}};
    Node n;
    n.refuseRetireOf = QStringLiteral("b");
    QString err;
    QVERIFY(!runUninstall(two, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
    QCOMPARE(err, QStringLiteral("b could not be retired: NOT_READY. The package was not removed; a already retired. "
                                 "Uninstalling it again finishes the rest."));
    QCOMPARE(n.count(QStringLiteral("remove ")), 0);

    Node first;
    first.refuseRetireOf = QStringLiteral("a");
    err.clear();
    QVERIFY(!runUninstall(two, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), first.ops(), &err));
    QCOMPARE(err, QStringLiteral("a could not be retired: NOT_READY. The package was not removed."));
    QCOMPARE(first.count(QStringLiteral("retire b")), 0);
}

// G1507: the instances went first, and then the removal was refused for want of a version. Planted control: an order that leaves the package
// where it is (what an install takes back, a former part of Basecamp) has no use for the version.
void TestUninstallOrder::withoutItsVersionNothingOfAPackageIsTouched() {
    Node n;
    QString err;
    QVERIFY(!runUninstall(kOne, QStringLiteral("chat_ui"), QString(), n.ops(), &err));
    QCOMPARE(err, QStringLiteral("the installed version of chat_ui is not known. Nothing was removed."));
    QVERIFY2(n.log.isEmpty(), qUtf8Printable(n.log.join(QStringLiteral(", "))));

    Node keeps;
    UninstallOps ops = keeps.ops();
    ops.removePackage = nullptr;
    QVERIFY2(runUninstall(kOne, QStringLiteral("chat_ui"), QString(), ops, &err), qUtf8Printable(err));
    QCOMPARE(keeps.count(QStringLiteral("retire ")), 1);
}

void TestUninstallOrder::noInstanceRevokesItsAutomaticGrantsAndRemovesIt() {
    Node n;
    QString err;
    QVERIFY(runUninstall({}, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
    QCOMPARE(n.log, (QStringList{QStringLiteral("auto  chat_ui"), QStringLiteral("remove chat_ui@1.0.0")}));
}

// Fable's smaller point on 70b4d0a: the uninstall ran on the GUI thread, with calls that wait up to
// 60 s each. Planted control: run in place, the same work is on the test's thread, so the check can
// tell the two apart.
void TestUninstallOrder::theWorkRunsOffTheGuiThreadAndAnswersOnIt() {
    QThread* const gui = QThread::currentThread();
    {
        QObject context;
        QThread* workThread = nullptr;
        QThread* doneThread = nullptr;
        bool answered = false;
        runOffThread(&context,
                     [&](QString* e) {
                         workThread = QThread::currentThread();
                         *e = QStringLiteral("refused");
                         return false;
                     },
                     [&](bool ok, const QString& e) {
                         doneThread = QThread::currentThread();
                         answered = !ok && e == QStringLiteral("refused");
                     });
        QTRY_VERIFY(answered);
        QVERIFY(workThread && workThread != gui);
        QCOMPARE(doneThread, gui);
    }
    {
        QObject context;
        QThread* workThread = nullptr;
        bool answered = false;
        runOffThread(&context, [&](QString*) { workThread = QThread::currentThread(); return true; },
                     [&](bool ok, const QString&) { answered = ok; },
                     [](std::function<void()> job) { job(); });
        QCOMPARE(workThread, gui);
        QVERIFY(!answered);  // still queued: the answer never comes inside the call
        QTRY_VERIFY(answered);
    }
    {
        // The context is gone before the work ends: no answer.
        auto* context = new QObject;
        std::function<void()> held;
        bool answered = false;
        runOffThread(context, [](QString*) { return true; }, [&](bool, const QString&) { answered = true; },
                     [&held](std::function<void()> job) { held = std::move(job); });
        delete context;
        held();
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QVERIFY(!answered);
    }
}

// A2 on 8d64782: the uninstall picked its instances from the old cache when the module list could
// not be read, so an instance made since was not stopped and the package went under it. Now an
// unreadable list picks nothing, and the uninstall ends. Planted control: the same list read whole
// gives the paired backend and every instance of the package (and only at the version asked).
void TestUninstallOrder::aListThatCannotBeReadPicksNoInstances() {
    using logos::lcn::InstanceRow;
    QVERIFY(!logos::lcn::instancesToStop(std::nullopt, QStringLiteral("chat_backend"), QStringLiteral("chat_ui"),
                                         QString()));

    const std::vector<InstanceRow> rows = {
        {QStringLiteral("chat_backend"), QStringLiteral("chat_ui_backend"), QStringLiteral("chat_ui"), QStringLiteral("1.0.0")},
        {QStringLiteral("made_since"), QStringLiteral("chat_ui_backend"), QStringLiteral("chat_ui"), QStringLiteral("1.0.0")},
        {QStringLiteral("old"), QStringLiteral("chat_ui_backend"), QStringLiteral("chat_ui"), QStringLiteral("0.9.0")},
        {QStringLiteral("wallet"), QStringLiteral("wallet_module"), QStringLiteral("wallet"), QStringLiteral("1.0.0")},
    };
    const auto all = logos::lcn::instancesToStop(rows, QStringLiteral("chat_backend"), QStringLiteral("chat_ui"), QString());
    QVERIFY(all.has_value());
    QStringList names;
    for (const auto& i : *all) names << i.instance + QLatin1Char('/') + i.module;
    QCOMPARE(names, (QStringList{QStringLiteral("chat_backend/chat_ui_backend"), QStringLiteral("made_since/chat_ui_backend"),
                                 QStringLiteral("old/chat_ui_backend")}));
    const auto at = logos::lcn::instancesToStop(rows, QString(), QStringLiteral("chat_ui"), QStringLiteral("1.0.0"));
    QVERIFY(at.has_value());
    QCOMPARE(at->size(), std::size_t(2));
    // Read whole and empty: nothing to stop, which is an answer (the uninstall goes on).
    const auto none = logos::lcn::instancesToStop(std::vector<InstanceRow>{}, QString(), QStringLiteral("chat_ui"), QString());
    QVERIFY(none.has_value() && none->empty());
}

// Fable's smaller point on 8d64782: a revoke-auto-grants that failed did not end the uninstall, so
// the package was removed while the answer said it was not. Now it ends there, nothing after it runs,
// and the answer says the package stays. Planted controls: the same uninstalls with the revoke
// accepted go on to the pin, the retirement and the removal (noInstance… shows the no-instance case).
void TestUninstallOrder::aRevokeOfAutomaticGrantsThatFailsKeepsThePackage() {
    {
        Node n;
        n.autoRefused = true;
        QString err;
        QVERIFY(!runUninstall({{QStringLiteral("chat"), QStringLiteral("chat_ui_backend")}}, QStringLiteral("chat_ui"),
                              QStringLiteral("1.0.0"), n.ops(), &err));
        QCOMPARE(n.log, (QStringList{QStringLiteral("stop chat"), QStringLiteral("auto chat chat_ui")}));
        QVERIFY2(err.contains(QStringLiteral("could not be revoked")) && err.contains(QStringLiteral("not removed")),
                 qPrintable(err));
    }
    {
        Node n;
        n.autoRefused = true;
        QString err;
        QVERIFY(!runUninstall({}, QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), n.ops(), &err));
        QCOMPARE(n.log, (QStringList{QStringLiteral("auto  chat_ui")}));
        QVERIFY2(err.contains(QStringLiteral("not removed")), qPrintable(err));
    }
    {
        Node n;  // control: accepted, it goes on to the end
        QString err;
        QVERIFY2(runUninstall({{QStringLiteral("chat"), QStringLiteral("chat_ui_backend")}}, QStringLiteral("chat_ui"),
                              QStringLiteral("1.0.0"), n.ops(), &err),
                 qPrintable(err));
        QCOMPARE(n.count(QStringLiteral("retire ")), 1);
        QCOMPARE(n.count(QStringLiteral("remove ")), 1);
    }
}

QTEST_MAIN(TestUninstallOrder)
#include "uninstall_order_test.moc"
