// What the shell asks a logosd that keeps states [G1508], and what it makes of each answer. LcnCoreRuntime is the window's own; logosd is played.
#include "../support/PlayedLogosd.h"

#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"

#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace logos::lcn;
using played::Value;
using played::field;

namespace {

Value error(unsigned code) {
    return Value::map({field("code", Value::uint(code)), field("message", Value::text("the store is full")), field("status", Value::text("rc-error"))});
}
Value answered(std::vector<logos::sdk::cbor::Entry> fields) {
    return Value::map({field("result", Value::bytes(logos::sdk::cbor::encode(Value::map(std::move(fields))))), field("status", Value::text("ok"))});
}

}  // namespace

class KeptStateCallsTest : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<played::Logosd> m_logosd;
    std::unique_ptr<LcnCoreRuntime> m_core;

    PackageInspection seen(const QStringList& programs = {QStringLiteral("half_backend")}) const {
        PackageInspection out;
        out.signerPublicKey = QByteArray(48, 's');
        out.modules.programs = programs;
        return out;
    }

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/kc-XXXXXX"));
        qputenv("LOGOS_USER_DIR", m_dir->path().toUtf8());
        played::makeSession(m_dir->path(), /*packageManager=*/false);
        m_logosd = std::make_unique<played::Logosd>(m_dir->path() + QStringLiteral("/run/logosctl.sock"));
        NodeConnectionConfig c;
        c.mode = NodeConnectionMode::ExternalLocal;
        c.sessionDir = m_dir->path();
        m_core = std::make_unique<LcnCoreRuntime>(std::move(c));
        m_core->start();
        QVERIFY(m_core->hasAnswered());
    }
    void cleanup() {
        m_core.reset();
        m_logosd.reset();
        QVERIFY(workers::waitAll(60000));
    }

    void onlyALogosdThatKeepsStatesIsAsked() {
        const KeptOffer none = m_core->keptFor(QStringLiteral("half_app"), QStringLiteral("4.0.0"), seen());
        QVERIFY(none.choices.empty() && !none.refusal && !none.isUnknown);
        QCOMPARE(m_logosd->asked("kept-states"), 0);

        // Another logosd has come since, and it is asked for it at each install.
        m_logosd->keepsStates({Value::map({field("instance", Value::text("m-old")), field("size_bytes", Value::uint(5u)),
                                           field("facts", Value::map({field("module", Value::text("half_backend")), field("version", Value::text("3.1.0")),
                                                                      field("retired_seq", Value::uint(7u)), field("retired_at", Value::uint(1u))}))})});
        const KeptOffer offer = m_core->keptFor(QStringLiteral("half_app"), QStringLiteral("4.0.0"), seen());
        QCOMPARE(offer.choices.size(), std::size_t(1));
        QCOMPARE(offer.choices.front().instance, QStringLiteral("m-old"));
        const Value asked = m_logosd->lastAsked("kept-states");
        const Value* target = asked.find("package_to_install");
        QCOMPARE(target->find("version")->text_view(), "4.0.0");
        QCOMPARE(target->find("signer")->data().size(), std::size_t(48));   // the one that the Package Manager verified
    }

    void aQuestionThatFailsIsNoEmptyAnswer_data() {
        QTest::addColumn<QString>("fails");
        QTest::newRow("daemon-info") << QStringLiteral("daemon-info");
        QTest::newRow("kept-states") << QStringLiteral("kept-states");
    }
    void aQuestionThatFailsIsNoEmptyAnswer() {
        QFETCH(QString, fails);
        m_logosd->keepsStates({});
        m_logosd->noAnswerTo(fails.toStdString(), false);
        QVERIFY(m_core->keptFor(QStringLiteral("half_app"), QStringLiteral("4.0.0"), seen()).isUnknown);
    }

    // logosd compares the package, its version, its root and its placement with the module's pin.
    void theMoveNamesWhatThePinHas() {
        m_logosd->keepsStates({});
        const StoreOps ops = m_core->storeOps();
        InstallPlan plan;
        plan.package = QStringLiteral("half_app");
        plan.version = QStringLiteral("4.0.0");
        plan.approved.valueRoot = QByteArray(32, 'r');
        plan.take = KeptState{QStringLiteral("m-old"), QStringLiteral("half_backend")};
        QString err;
        QVERIFY2(ops.setPin(plan.take->module, plan.package, plan.version, plan.approved.valueRoot, &err), qUtf8Printable(err));
        const TakeAnswer a = ops.take(plan);
        QVERIFY(a.is == TakeAnswer::Is::Moved);
        QCOMPARE(a.instance, QStringLiteral("m-moved"));
        const Value pin = m_logosd->lastAsked("set-package-pin"), move = m_logosd->lastAsked("upgrade-instance");
        QCOMPARE(move.find("from")->text_view(), "m-old");
        for (const char* name : {"module", "package", "version", "expected_manifest_root", "placement"})
            QVERIFY2(pin.find(name) && move.find(name) && logos::sdk::cbor::encode(*pin.find(name)) == logos::sdk::cbor::encode(*move.find(name)), name);
        QCOMPARE(ops.hasInstance(plan.take->module, &err).value_or(false), true);
    }

    // [G1507] What the install asks of an instance that a stopped one may have left. It goes only as it was when it was looked at.
    void whatAStoppedInstallLeftIsReadAtOnce() {
        const StoreOps ops = m_core->storeOps();
        const QString module = QStringLiteral("half_backend");
        QString err;
        QVERIFY(ops.instancesOf(module, &err).value().empty());
        m_logosd->addInstance("m-1", "half_backend", "half_app", "4.0.0");
        m_logosd->addInstance("m-2", "other_backend");
        auto left = ops.instancesOf(module, &err).value();
        QCOMPARE(left.size(), std::size_t(1));
        QVERIFY(left[0].instance == QLatin1String("m-1") && left[0].package == QLatin1String("half_app") && left[0].version == QLatin1String("4.0.0"));
        QVERIFY(left[0].isUntouched && ops.instancesOf(QStringLiteral("other_backend"), &err).value().at(0).package.isEmpty());

        // It may have been given what the app stored before.
        m_logosd->keepsStates({});
        QVERIFY(!ops.instancesOf(module, &err).value().at(0).isUntouched);

        // Somebody starts it: it stays.
        m_logosd->beforeNext("retire_module", "half_backend", /*byCommand=*/true);
        QVERIFY(!ops.retireAt(left[0].instance, left[0].revision, &err));
        QCOMPARE(err, QStringLiteral("it has changed meanwhile"));
        left = ops.instancesOf(module, &err).value();
        QVERIFY(!left[0].isUntouched && m_logosd->retired().empty());
        QVERIFY(ops.retireAt(left[0].instance, left[0].revision, &err));
        QVERIFY(m_logosd->retired() == std::vector<std::string>{"m-1"});

        for (const char* fails : {"daemon-info", "list_modules", "get_execution_summary"}) {
            m_logosd->noAnswerTo(fails, false);
            QVERIFY2(!ops.instancesOf(QStringLiteral("other_backend"), &err), fails);
        }
    }

    void eachAnswerOfTheMove() {
        using Is = TakeAnswer::Is;
        m_logosd->keepsStates({});
        const StoreOps ops = m_core->storeOps();
        InstallPlan plan;
        plan.take = KeptState{QStringLiteral("m-old"), QStringLiteral("half_backend")};

        m_logosd->nextMove(error(8u));
        TakeAnswer a = ops.take(plan);
        QVERIFY(a.is == Is::Failed && a.notNow);
        m_logosd->nextMove(error(7u));
        a = ops.take(plan);
        QVERIFY(a.is == Is::Failed && !a.notNow);
        QCOMPARE(a.why, QStringLiteral("the store is full"));
        m_logosd->refusals = 1;   // with all its workers taken it has read nothing, and is asked again [G1548]
        QVERIFY(ops.take(plan).is == Is::Moved);
        m_logosd->nextMove(answered({field("answer", Value::text("not-allowed")), field("refusal", Value::map({field("code", Value::text("no-state"))}))}));
        a = ops.take(plan);
        QVERIFY(a.is == Is::NotAllowed);
        QCOMPARE(a.refusal->code, QStringLiteral("no-state"));
        m_logosd->nextMove(answered({field("answer", Value::text("unfinished")), field("instance", Value::text("m-moved")), field("reason", Value::text("no grant"))}));
        a = ops.take(plan);
        QVERIFY(a.is == Is::Unfinished);
        QCOMPARE(a.why, QStringLiteral("no grant"));
        m_logosd->nextMove(answered({field("answer", Value::text("not-known"))}));
        QVERIFY(ops.take(plan).is == Is::NotKnown);
        // logosd may have done it: a connection that ends tells nothing, nor does a logosd that is gone.
        m_logosd->noAnswerTo("upgrade-instance", true);
        QVERIFY(ops.take(plan).is == Is::NotKnown);
        m_logosd.reset();
        QVERIFY(ops.take(plan).is == Is::NotKnown);
    }
};

QTEST_MAIN(KeptStateCallsTest)
#include "kept_state_calls_test.moc"
