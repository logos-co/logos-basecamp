// srcdeps: lcn/KeptState.cpp lcn/StoreOrder.cpp lcn/StoreOrderRunner.cpp lcn/UninstallOrder.cpp lcn/WorkerThreads.cpp
//
// The shell's own store step for an approved `basecamp.confirm_install` (Fable's (b); StoreOrder.h):
// install, compare with what the sheet was shown for, pin with that root, create. Run against a
// stand-in node that records every call, with planted controls: a package that changed between the
// sheet and the store, one installed before, a create logosd refuses, a sheet denied or withdrawn.

#include "intents/PresenterAnswer.h"
#include "lcn/PendingCheck.h"
#include "lcn/StoreOrder.h"
#include "lcn/StoreOrderRunner.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using namespace logos::lcn;

namespace {

QString hex(char c, int bytes) { return QString(bytes * 2, QLatin1Char(c)); }

QJsonObject commitmentJson(const QString& root) {
    return QJsonObject{{QStringLiteral("commitment_model"), QStringLiteral("logos.commitment-model.2026-10")},
                       {QStringLiteral("hash_profile"), QStringLiteral("logos.hash-profile.2026-08.choice-index")},
                       {QStringLiteral("hash_suite"), QStringLiteral("logos.hash-suite.blake3-256")},
                       {QStringLiteral("schema_root"), hex('1', 32)},
                       {QStringLiteral("schema_subtree_root"), hex('2', 32)},
                       {QStringLiteral("value_root"), root}};
}

ManifestCommitment commitment(const QString& root) { return *commitmentFromJson(commitmentJson(root)); }

// An installed record as lcn_call renders `installed_package_record`.
QJsonObject record(const QString& package, const QString& version, const QString& root,
                   const QStringList& modules = {QStringLiteral("chat_ui_backend")}, bool meta = true) {
    QJsonArray mods;
    for (const QString& m : modules) mods.append(QJsonObject{{QStringLiteral("module"), m}});
    QJsonArray arts;
    if (meta)
        arts.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("basecamp-app-meta")},
                                {QStringLiteral("kind"), QStringLiteral("data")},
                                {QStringLiteral("local_path"), QStringLiteral("/store/chat/ui/basecamp-app.cbor")}});
    return QJsonObject{{QStringLiteral("identity"), QJsonObject{{QStringLiteral("package"), package},
                                                                 {QStringLiteral("version"), version}}},
                       {QStringLiteral("manifest_commitment"), commitmentJson(root)},
                       {QStringLiteral("modules"), mods},
                       {QStringLiteral("artifacts"), arts}};
}

ChangeNotice noticeOf(const InstallOutcome& o) { return onlyForThePerson(o).value_or(ChangeNotice{QStringLiteral("(no notice)"), {}}); }

// A node that answers the store step's calls and records them.
struct FakeNode {
    QStringList calls;
    std::optional<QJsonObject> installedBefore = QJsonObject{};  // empty: not installed
    QString installedRoot = hex('a', 32);                        // what install_package installs
    QString installedVersion = QStringLiteral("1.2.0");
    QByteArray installedSigner = QByteArray(48, 's');
    QString installedPackage;   // what install_package's record names; empty: the package asked for
    QString installError;       // install_package fails with this, when set
    QString metaBackend = QStringLiteral("chat_ui_backend");
    bool createRefused = false;
    int createRefusals = 0;       // this many creates are refused, then they answer
    bool unreadableAfterCreate = false;
    bool otherInstance = false;   // after a refused create
    bool runningBefore = false;   // an instance of the module runs before the pin
    bool createTried = false;
    QByteArray pinnedRoot;
    std::optional<PackageSource> installedFrom;
    QStringList asked;            // hasInstance's calls
    bool shared = false;          // views share the window's program: the steps after the create, too
    QString admitError;           // step 7 fails with this, when set
    std::optional<InstallPlan> admittedFor;
    QStringList modules;          // the package's modules in creation order; empty: the one of its metadata
    QString failCreate, failConfigure;   // the create or the configuration of this module fails
    QString grantsError, retireError;    // step 6, or a retirement while it is taken back, fails with this
    QMap<QString, QString> live;  // the instances there are, by module
    QMap<QString, std::vector<LeftInstance>> read;   // what one reading says of a module's instances; nothing: it cannot be read
    std::vector<TakeAnswer> takes;   // what `upgrade-instance` answers, one after the other
    int madeBy = 0;                  // the how-manieth of them has made the instance, whatever it says
    // The package's installed versions before the install; nullopt: the list cannot be read.
    std::optional<QStringList> versionsBefore = QStringList{};

    StoreOps ops() {
        StoreOps o;
        o.installedVersions = [this](const QString&, QString* err) -> std::optional<QStringList> {
            if (!versionsBefore) *err = QStringLiteral("unreachable");
            return versionsBefore;
        };
        o.installedRecord = [this](const QString& p, const QString& v, QString* err) -> std::optional<QJsonObject> {
            calls << QStringLiteral("list %1@%2").arg(p, v);
            if (!installedBefore) *err = QStringLiteral("unreachable");
            return installedBefore;
        };
        o.install = [this](const QString& p, const QString& v, const std::optional<PackageSource>& from,
                           QString* err) -> std::optional<QJsonObject> {
            calls << QStringLiteral("install %1@%2").arg(p, v);
            installedFrom = from;
            if (!installError.isEmpty()) {
                *err = installError;
                return std::nullopt;
            }
            QJsonObject r = record(installedPackage.isEmpty() ? p : installedPackage, installedVersion, installedRoot);
            r.insert(QStringLiteral("signer"), QJsonObject{{QStringLiteral("public_key"), QString::fromLatin1(installedSigner.toHex())}});
            return r;
        };
        o.remove = [this](const QString& p, const QString& v, QString*) {
            calls << QStringLiteral("remove %1@%2").arg(p, v);
            return true;
        };
        o.module = [this](const QJsonObject& rec, QString* err) {
            return moduleToCreate(rec, [this](const QString&, QString*) -> std::optional<QString> { return metaBackend; },
                                  err);
        };
        o.setPin = [this](const QString& m, const QString& p, const QString& v, const QByteArray& root, QString*) {
            calls << QStringLiteral("pin %1 %2@%3").arg(m, p, v);
            pinnedRoot = root;
            return true;
        };
        o.clearPin = [this](const QString& m, QString*) {
            calls << QStringLiteral("unpin %1").arg(m);
            return true;
        };
        o.hasInstance = [this](const QString& m, QString* err) -> std::optional<bool> {
            asked << m;
            if (createTried && unreadableAfterCreate) {
                *err = QStringLiteral("unreachable");
                return std::nullopt;
            }
            if (!modules.isEmpty()) return live.contains(m);
            return createTried ? otherInstance : runningBefore;
        };
        o.create = [this](const QString& m, const QString& key, QString* err) -> std::optional<QString> {
            calls << QStringLiteral("create %1 %2").arg(m, key);
            createTried = true;
            if (createRefused || createRefusals > 0) {
                if (createRefusals > 0) --createRefusals;
                *err = QStringLiteral("invalid-params: the handoff carries another commitment");
                return std::nullopt;
            }
            if (m == failCreate) {
                *err = QStringLiteral("NOT_READY");
                return std::nullopt;
            }
            live.insert(m, QStringLiteral("m-000%1").arg(live.size() + 1));
            return live.value(m);
        };
        o.take = [this](const InstallPlan& p) {
            calls << QStringLiteral("take %1 from %2").arg(p.take->module, p.take->instance);
            createTried = true;
            if (--madeBy == 0) otherInstance = true;
            const TakeAnswer a = takes.empty() ? TakeAnswer{} : takes.front();
            if (!takes.empty()) takes.erase(takes.begin());
            if (!a.instance.isEmpty()) live.insert(p.take->module, a.instance);
            return a;
        };
        if (!modules.isEmpty())
            o.modules = [this](const QJsonObject&, QString*) { return std::optional<QStringList>(modules); };
        if (shared) {
            o.configureInstall = [this](const QString& m, const QString& i, QString* err) {
                calls << QStringLiteral("configure %1 %2").arg(m, i);
                *err = QStringLiteral("the group is not configured");
                return m != failConfigure;
            };
            o.issueGrants = [this](const QJsonObject&, const QMap<QString, QString>&, QString* err) {
                calls << QStringLiteral("grants");
                *err = grantsError;
                return grantsError.isEmpty();
            };
            UninstallOps u;
            u.stop = [this](const UninstallInstance& i) { calls << QStringLiteral("stop %1").arg(i.instance); };
            u.stateOf = [](const UninstallInstance&, QString*) { return std::optional<QString>(QStringLiteral("unloaded")); };
            u.clearModuleInstall = [this](const QString& m, const QString&, QString*) {
                calls << QStringLiteral("unconfigure %1").arg(m);
                return true;
            };
            u.revokeAutoGrants = [this](const QString& i, const QString& p, QString*) {
                calls << QStringLiteral("revoke %1 %2").arg(i, p);
                return true;
            };
            u.clearPin = o.clearPin;
            u.retire = [this](const QString& i, QString* err) {
                *err = retireError;
                if (!retireError.isEmpty()) return false;
                calls << QStringLiteral("retire %1").arg(i);
                live.remove(live.key(i));
                return true;
            };
            u.removePackage = o.remove;
            o.takeBack = u;
            o.instancesOf = [this](const QString& m, QString* err) -> std::optional<std::vector<LeftInstance>> {
                *err = QStringLiteral("every worker is busy");
                return read.contains(m) ? std::optional(read.value(m)) : std::nullopt;
            };
            o.retireAt = [this, retire = u.retire](const QString& i, std::uint64_t revision, QString* err) {
                calls << QStringLiteral("at revision %1").arg(revision);
                return retire(i, err);
            };
            o.admitViews = [this](const InstallPlan& p, const QMap<QString, QString>& created, QString* err) {
                calls << QStringLiteral("admit %1").arg(created.value(QStringLiteral("chat_ui_backend")));
                admittedFor = p;
                *err = admitError;
                return admitError.isEmpty();
            };
        }
        return o;
    }
};

InstallPlan plan(const QString& approvedRoot = hex('a', 32)) {
    InstallPlan p;
    p.package = QStringLiteral("chat_ui");
    p.version = QStringLiteral("1.2.0");
    p.approved = commitment(approvedRoot);
    p.requestKey = QStringLiteral("bc-k1");
    return p;
}

}  // namespace

class TestStoreOrder : public QObject {
    Q_OBJECT
private slots:
    void approvedInstallGoesInOrder();
    void theViewsAreLetInLastAndAFailureThereFailsNothing();
    void anotherSignerThanTheSheetsCreatesNothingAndIsRemoved();
    void aPackageChangedAfterTheSheetCreatesNothingAndIsRemoved();
    void aChangedPackageInstalledBeforeIsLeftAlone();
    void anotherCommitmentModelIsAnotherCommitment();
    void anotherVersionInstalledIsAChange();
    void aRefusedCreateUndoesWhatItAdded();
    void aCreateThatDidNotReportRemovesNothingUnderAnInstance();
    void anUnreadableInstallListChangesNothing();
    void theModuleComesFromTheAppMetadata();
    void inspectionReadsTheCommitmentAndTheVerifiedSigner();
    void anInstalledRecordGivesTheSignerAndTheRootOrNothing();
    void theRunnerInstallsOnlyWhatWasInspectedAndApproved();
    void aDeniedOrWithdrawnSheetChangesNothing();
    void aRunningAppKeepsItsPin();
    void theSourceGoesToTheInspectionAndTheInstallAsItIs();
    void aSourceIsReadAsTheModuleSentIt();
    void anInstalledAppIsNotMovedToAnotherVersion();
    void anUnreadableVersionListChangesNothing();
    void anUpgradeRequestIsRefusedWhileVersionChangesAreOff();
    void anAddressSourceShowsItsHost();
    void theNoticesForARequestThatEnded();
    void anApprovalWithNoPlanFailsClosed();
    void aPendingCheckThatCannotBeReadAnswersFailed();
    void anUndoRemovesWhatWasInstalled();
    void aRefusedCreateClearsThePinItSet();
    void aFailureAfterACreateTakesBackWhatTheInstallMade();
    void whatCouldNotBeTakenBackIsSaid();
    void localPathsNeverReachTheRequester();
    void noListOfAppsSaysWhatToDo();
    void whatTheAppStoredComesIntoTheNewInstance();
    void aStateThatCannotBeTakenTakesBackTheInstall();
    void aMoveThatIsNotKnownToHaveFailedKeepsEverything();
    void aFailureAfterAMoveTakesBackTheInstanceAndNotTheData();
    void onlyAStateThatTheSheetOfferedIsTaken();
    void anInstallGoesOnOverWhatAStoppedOneLeft();
    void nothingElseIsTakenForWhatAStoppedInstallLeft_data();
    void nothingElseIsTakenForWhatAStoppedInstallLeft();
    void whatIsLeftAndCannotGoStays();
};

void TestStoreOrder::approvedInstallGoesInOrder() {
    FakeNode n;
    QList<InstallStep> steps;
    const InstallOutcome o = runApprovedInstall(n.ops(), plan(), [&](InstallStep s) { steps << s; });
    QVERIFY2(o.ok, qUtf8Printable(o.message));
    QCOMPARE(o.module, QStringLiteral("chat_ui_backend"));
    QCOMPARE(o.instance, QStringLiteral("m-0001"));
    QCOMPARE(n.calls, (QStringList{QStringLiteral("list chat_ui@1.2.0"), QStringLiteral("install chat_ui@1.2.0"),
                                   QStringLiteral("pin chat_ui_backend chat_ui@1.2.0"),
                                   QStringLiteral("create chat_ui_backend bc-k1")}));
    // The pin carries the root the person approved.
    QCOMPARE(n.pinnedRoot, QByteArray::fromHex(hex('a', 32).toLatin1()));
    QVERIFY(steps == (QList<InstallStep>{InstallStep::Installing, InstallStep::Comparing, InstallStep::Pinning,
                                         InstallStep::Creating}));
}

// [G1476] The approved install lets the views into the window's program: after the pin and the configuration, which logosd looks
// at, with the signer and the root of the sheet. When that fails the app is installed all the same: its first opening does it.
void TestStoreOrder::theViewsAreLetInLastAndAFailureThereFailsNothing() {
    for (const QString& error : {QString(), QStringLiteral("stop-group is currently in flight for ui")}) {
        FakeNode n;
        n.shared = true;
        n.admitError = error;
        InstallPlan p = plan();
        p.signer = QByteArray(48, 's');
        const InstallOutcome o = runApprovedInstall(n.ops(), p);
        QVERIFY2(o.ok, qUtf8Printable(o.message));
        QCOMPARE(o.instance, QStringLiteral("m-0001"));
        QCOMPARE(o.viewsNotAdmitted, error);
        QCOMPARE(n.calls.mid(2), (QStringList{QStringLiteral("pin chat_ui_backend chat_ui@1.2.0"),
                                              QStringLiteral("create chat_ui_backend bc-k1"),
                                              QStringLiteral("configure chat_ui_backend m-0001"), QStringLiteral("grants"),
                                              QStringLiteral("admit m-0001")}));   // and nothing is undone
        QVERIFY(n.admittedFor && n.admittedFor->signer == p.signer && n.admittedFor->approved == p.approved);
    }
    // Nothing is let in for a package that is not the approved one.
    FakeNode changed;
    changed.shared = true;
    changed.installedRoot = hex('b', 32);
    QVERIFY(!runApprovedInstall(changed.ops(), plan()).ok);
    QVERIFY(!changed.admittedFor);
}

// [G1476] The sheet named the key that signed the package. The same contents under another key are not what the person agreed to.
void TestStoreOrder::anotherSignerThanTheSheetsCreatesNothingAndIsRemoved() {
    InstallPlan p = plan();
    p.signer = QByteArray(48, 's');
    for (const QByteArray& signer : {QByteArray(48, 't'), QByteArray()}) {   // another one, and a record that names none
        FakeNode n;
        n.shared = true;
        n.installedSigner = signer;
        const InstallOutcome o = runApprovedInstall(n.ops(), p);
        QVERIFY(!o.ok && o.changedSinceApproval && o.removedAgain && !n.admittedFor);
        QCOMPARE(n.calls, (QStringList{QStringLiteral("list chat_ui@1.2.0"), QStringLiteral("install chat_ui@1.2.0"),
                                       QStringLiteral("remove chat_ui@1.2.0")}));
    }
}

void TestStoreOrder::aPackageChangedAfterTheSheetCreatesNothingAndIsRemoved() {
    // Planted: the catalog moved on between the sheet and the store.
    FakeNode n;
    n.installedRoot = hex('b', 32);
    const InstallOutcome o = runApprovedInstall(n.ops(), plan(hex('a', 32)));
    QVERIFY(!o.ok);
    QVERIFY(o.changedSinceApproval);
    QVERIFY(o.removedAgain);
    QCOMPARE(o.errorCode, QStringLiteral("failed"));
    QVERIFY2(o.message.contains(QStringLiteral("Ask again")), qUtf8Printable(o.message));
    QCOMPARE(n.calls, (QStringList{QStringLiteral("list chat_ui@1.2.0"), QStringLiteral("install chat_ui@1.2.0"),
                                   QStringLiteral("remove chat_ui@1.2.0")}));
    QVERIFY(o.instance.isEmpty());
}

void TestStoreOrder::aChangedPackageInstalledBeforeIsLeftAlone() {
    // The version was there already, with another manifest than the sheet showed: compared as it
    // is, never reinstalled, and not removed (this install added nothing).
    FakeNode n;
    n.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('c', 32));
    const InstallOutcome o = runApprovedInstall(n.ops(), plan(hex('a', 32)));
    QVERIFY(!o.ok);
    QVERIFY(o.changedSinceApproval);
    QVERIFY(!o.removedAgain);
    QCOMPARE(n.calls, QStringList{QStringLiteral("list chat_ui@1.2.0")});
    // Fable's smaller point on 70b4d0a: every try would end here, so the person is told the way out.
    // Planted control: a package that changed during this install is "changed after it was approved".
    QVERIFY(o.installedDiffers);
    QVERIFY2(o.message.contains(QStringLiteral("Uninstall chat_ui first")), qUtf8Printable(o.message));
    QVERIFY(!o.message.contains(QStringLiteral("Ask again")));
    FakeNode control;
    control.installedRoot = hex('c', 32);
    const InstallOutcome c = runApprovedInstall(control.ops(), plan(hex('a', 32)));
    QVERIFY(c.changedSinceApproval && !c.installedDiffers);
    QVERIFY(c.message.contains(QStringLiteral("changed after it was approved")));
    QVERIFY(!c.message.contains(QStringLiteral("Uninstall")));
}

void TestStoreOrder::anotherCommitmentModelIsAnotherCommitment() {
    FakeNode n;
    InstallPlan p = plan();
    p.approved.profile = QStringLiteral("logos.hash-profile.other");
    const InstallOutcome o = runApprovedInstall(n.ops(), p);
    QVERIFY(!o.ok);
    QVERIFY(o.changedSinceApproval);
    QVERIFY(!n.calls.join(QLatin1Char('|')).contains(QStringLiteral("create")));
}

void TestStoreOrder::anotherVersionInstalledIsAChange() {
    FakeNode n;
    n.installedVersion = QStringLiteral("1.3.0");
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY(o.changedSinceApproval);
    QVERIFY(!n.calls.join(QLatin1Char('|')).contains(QStringLiteral("pin")));
}

void TestStoreOrder::aRefusedCreateUndoesWhatItAdded() {
    FakeNode n;
    n.createRefused = true;
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY(!o.changedSinceApproval);
    QVERIFY(o.removedAgain);
    QVERIFY2(o.message.contains(QStringLiteral("another commitment")), qUtf8Printable(o.message));
    QCOMPARE(n.calls.mid(3), (QStringList{QStringLiteral("create chat_ui_backend bc-k1"),
                                          QStringLiteral("unpin chat_ui_backend"),
                                          QStringLiteral("remove chat_ui@1.2.0")}));
}

// Fable's F3: a create that did not report while an instance of the module exists (its answer lost,
// or another client's): nothing is removed, and the create goes once more with the same request key.
// When that answers, it is the outcome; when it does not, the package and the pin stay. Planted
// control: with no instance there, the same failure removes what it added (the case above).
void TestStoreOrder::aCreateThatDidNotReportRemovesNothingUnderAnInstance() {
    {
        FakeNode n;
        n.createRefusals = 1;
        n.otherInstance = true;
        const InstallOutcome o = runApprovedInstall(n.ops(), plan());
        QVERIFY2(o.ok, qUtf8Printable(o.message));
        QCOMPARE(o.instance, QStringLiteral("m-0001"));
        QCOMPARE(n.calls.mid(3), (QStringList{QStringLiteral("create chat_ui_backend bc-k1"),
                                              QStringLiteral("create chat_ui_backend bc-k1")}));
    }
    for (const bool unreadable : {false, true}) {
        FakeNode n;
        n.createRefused = true;
        n.otherInstance = true;
        n.unreadableAfterCreate = unreadable;
        const InstallOutcome o = runApprovedInstall(n.ops(), plan());
        QVERIFY(!o.ok);
        QVERIFY(o.startUnconfirmed);
        QVERIFY(!o.removedAgain);
        QVERIFY2(o.message.contains(QStringLiteral("Nothing was removed")), qUtf8Printable(o.message));
        QCOMPARE(n.calls.mid(3), (QStringList{QStringLiteral("create chat_ui_backend bc-k1"),
                                              QStringLiteral("create chat_ui_backend bc-k1")}));
    }
}

void TestStoreOrder::anUnreadableInstallListChangesNothing() {
    FakeNode n;
    n.installedBefore = std::nullopt;
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QCOMPARE(n.calls, QStringList{QStringLiteral("list chat_ui@1.2.0")});
}

void TestStoreOrder::theModuleComesFromTheAppMetadata() {
    auto meta = [](const QString& backend) {
        return [backend](const QString&, QString*) -> std::optional<QString> { return backend; };
    };
    const QStringList two{QStringLiteral("chat_ui_backend"), QStringLiteral("chat_helper")};
    QString err;
    QVERIFY(moduleToCreate(record(QStringLiteral("chat_ui"), QStringLiteral("1"), hex('a', 32), two),
                           meta(QStringLiteral("chat_ui_backend")), &err)
            == std::optional<QString>(QStringLiteral("chat_ui_backend")));
    // Metadata naming a module the package doesn't declare.
    QVERIFY(!moduleToCreate(record(QStringLiteral("chat_ui"), QStringLiteral("1"), hex('a', 32), two),
                            meta(QStringLiteral("wallet_backend")), &err));
    QVERIFY2(err.contains(QStringLiteral("does not declare")), qUtf8Printable(err));
    // No metadata: the package's one module, or none when it has several.
    QVERIFY(moduleToCreate(record(QStringLiteral("storage"), QStringLiteral("1"), hex('a', 32),
                                  {QStringLiteral("storage_module")}, false),
                           meta(QString()), &err)
            == std::optional<QString>(QStringLiteral("storage_module")));
    QVERIFY(!moduleToCreate(record(QStringLiteral("x"), QStringLiteral("1"), hex('a', 32), two, false), meta(QString()),
                            &err));
}

void TestStoreOrder::inspectionReadsTheCommitmentAndTheVerifiedSigner() {
    QJsonObject inspection{{QStringLiteral("manifest_commitment"), commitmentJson(hex('a', 32))},
                           {QStringLiteral("signer"),
                            QJsonObject{{QStringLiteral("profile"), QStringLiteral("p")},
                                        {QStringLiteral("public_key"), hex('d', 48)}}}};
    QString err;
    const auto seen = inspectionFromJson(QJsonObject{{QStringLiteral("inspection"), inspection}}, &err);
    QVERIFY2(seen, qUtf8Printable(err));
    QVERIFY(seen->commitment == commitment(hex('a', 32)));
    QCOMPARE(seen->signerPublicKey.size(), 48);
    // A short root is no commitment.
    inspection[QStringLiteral("manifest_commitment")] = commitmentJson(hex('a', 31));
    QVERIFY(!inspectionFromJson(QJsonObject{{QStringLiteral("inspection"), inspection}}, &err));
}

// Form B asks the person to trust a signer and binds the admission to the contents: both, or nothing.
void TestStoreOrder::anInstalledRecordGivesTheSignerAndTheRootOrNothing() {
    const auto list = [](const QJsonObject& commitment, const QJsonValue& key) {
        return QVariantList{QJsonObject{
            {QStringLiteral("identity"), QJsonObject{{QStringLiteral("package"), QStringLiteral("wallet")},
                                                     {QStringLiteral("version"), QStringLiteral("1.0.0")}}},
            {QStringLiteral("manifest_commitment"), commitment},
            {QStringLiteral("signer"), QJsonObject{{QStringLiteral("public_key"), key}}}}.toVariantMap()};
    };
    const auto read = [](const QVariantList& records, const char* version, QString* err) {
        return installedInspection(records, QStringLiteral("wallet"), QLatin1String(version), err);
    };
    const QVariantList good = list(commitmentJson(hex('a', 32)), hex('d', 48));
    QString err;
    const auto seen = read(good, "1.0.0", &err);
    QVERIFY2(seen, qUtf8Printable(err));
    QCOMPARE(seen->signerPublicKey, QByteArray::fromHex(hex('d', 48).toLatin1()));
    QCOMPARE(seen->commitment.valueRoot, QByteArray::fromHex(hex('a', 32).toLatin1()));
    // Another version, or none, is not the one that runs.
    QVERIFY(!read(good, "2.0.0", &err));
    QVERIFY2(err.contains(QStringLiteral("no record")), qUtf8Printable(err));
    QVERIFY(!read(good, "", &err));
    // Without its root, or with one that does not fit.
    QJsonObject noRoot = commitmentJson(hex('a', 32));
    noRoot.remove(QStringLiteral("value_root"));
    for (const QJsonObject& c : {QJsonObject(), noRoot, commitmentJson(hex('a', 31)), commitmentJson(hex('A', 32))}) {
        err.clear();
        QVERIFY(!read(list(c, hex('d', 48)), "1.0.0", &err));
        QVERIFY2(err.contains(QStringLiteral("commitment")), qUtf8Printable(err));
    }
    for (const QJsonValue& key : {QJsonValue(), QJsonValue(hex('d', 47)), QJsonValue(QString(96, QLatin1Char('x')))}) {
        err.clear();
        QVERIFY(!read(list(commitmentJson(hex('a', 32)), key), "1.0.0", &err));
        QVERIFY2(err.contains(QStringLiteral("signer")), qUtf8Printable(err));
    }
}

void TestStoreOrder::theRunnerInstallsOnlyWhatWasInspectedAndApproved() {
    QObject context;
    InstallPlan ran;
    int installs = 0;
    StoreOrderRunner runner(
        &context,
        [](const QString&, const QString&, const std::optional<PackageSource>&, QString*) -> std::optional<PackageInspection> {
            return PackageInspection{commitment(hex('a', 32)), QByteArray(48, 'k')};
        },
        [&](const InstallPlan& p, const std::function<void(InstallStep)>&) {
            ran = p;
            ++installs;
            InstallOutcome o;
            o.ok = true;
            o.instance = QStringLiteral("m-1");
            return o;
        },
        [](std::function<void()> work) { work(); });
    // Not inspected: nothing to approve.
    QVERIFY(!runner.runApproved(QStringLiteral("h0"), [](const InstallOutcome&) {}));
    std::optional<bool> shown;
    runner.prepare(QStringLiteral("h1"), QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), std::nullopt,
                   [&](bool ok, const QString&) { shown = ok; });
    QTRY_VERIFY(shown.has_value());
    QVERIFY(*shown);
    QVERIFY(runner.prepared(QStringLiteral("h1")));
    std::optional<InstallOutcome> outcome;
    QVERIFY(runner.runApproved(QStringLiteral("h1"), [&](const InstallOutcome& o) { outcome = o; }));
    QTRY_VERIFY(outcome.has_value());
    QVERIFY(outcome->ok);
    QCOMPARE(installs, 1);
    QCOMPARE(ran.package, QStringLiteral("chat_ui"));
    QVERIFY(ran.approved == commitment(hex('a', 32)));
    QVERIFY(ran.requestKey.startsWith(QStringLiteral("bc-")));
    // Once only.
    QVERIFY(!runner.prepared(QStringLiteral("h1")));
    QVERIFY(!runner.runApproved(QStringLiteral("h1"), [](const InstallOutcome&) {}));
}

void TestStoreOrder::aDeniedOrWithdrawnSheetChangesNothing() {
    QObject context;
    int installs = 0;
    std::function<void()> heldInspection;
    StoreOrderRunner runner(
        &context,
        [](const QString&, const QString&, const std::optional<PackageSource>&, QString*) -> std::optional<PackageInspection> {
            return PackageInspection{commitment(hex('a', 32)), QByteArray(48, 'k')};
        },
        [&](const InstallPlan&, const std::function<void(InstallStep)>&) {
            ++installs;
            return InstallOutcome{};
        },
        [&](std::function<void()> work) { heldInspection = std::move(work); });
    // Denied after it was shown.
    bool shown = false;
    runner.prepare(QStringLiteral("h1"), QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), std::nullopt,
                   [&](bool ok, const QString&) { shown = ok; });
    std::exchange(heldInspection, {})();
    QTRY_VERIFY(shown);
    runner.forget(QStringLiteral("h1"));
    QVERIFY(!runner.runApproved(QStringLiteral("h1"), [](const InstallOutcome&) {}));
    // Withdrawn (expired, cancelled) while the inspection was on its way: never shown.
    bool answered = false;
    runner.prepare(QStringLiteral("h2"), QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), std::nullopt,
                   [&](bool, const QString&) { answered = true; });
    runner.forget(QStringLiteral("h2"));
    std::exchange(heldInspection, {})();
    QTest::qWait(20);
    QVERIFY(!answered);
    QVERIFY(!runner.prepared(QStringLiteral("h2")));
    QCOMPARE(installs, 0);
    // A request with no version is not inspected.
    QString why;
    runner.prepare(QStringLiteral("h3"), QStringLiteral("chat_ui"), QString(), std::nullopt,
                   [&](bool ok, const QString& e) { why = ok ? QString() : e; });
    QTRY_COMPARE(why, QStringLiteral("bad_request"));
}

void TestStoreOrder::aRunningAppKeepsItsPin() {
    // Another version of the app is running: moving its pin under it would be an upgrade, which
    // closes its screen and stops it first and is not built. The version this added goes again.
    FakeNode n;
    n.runningBefore = true;
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY(o.alreadyRunning);
    QVERIFY(o.removedAgain);
    QCOMPARE(n.asked, QStringList{QStringLiteral("chat_ui_backend")});
    QCOMPARE(n.calls, (QStringList{QStringLiteral("list chat_ui@1.2.0"), QStringLiteral("install chat_ui@1.2.0"),
                                   QStringLiteral("remove chat_ui@1.2.0")}));
    QVERIFY(n.pinnedRoot.isEmpty());
    QVERIFY(o.message.contains(QStringLiteral("not supported yet")));
    // The same version installed and running: nothing is touched.
    FakeNode same;
    same.runningBefore = true;
    same.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('a', 32));
    const InstallOutcome o2 = runApprovedInstall(same.ops(), plan());
    QVERIFY(!o2.ok);
    QVERIFY(!o2.removedAgain);
    QCOMPARE(same.calls, QStringList{QStringLiteral("list chat_ui@1.2.0")});
    // Perhaps an install that was cut off, by a crash say: the way out is named.
    QVERIFY2(o2.message.contains(QStringLiteral("set up already")) && o2.message.contains(QStringLiteral("uninstall it")),
             qUtf8Printable(o2.message));
}

void TestStoreOrder::theSourceGoesToTheInspectionAndTheInstallAsItIs() {
    PackageSource src;
    src.storage = QStringLiteral("local");
    src.object = QByteArray::fromHex("00ff10");
    src.provenance = QByteArray::fromHex("abcd");
    // The install takes the plan's source unchanged.
    FakeNode n;
    InstallPlan p = plan();
    p.source = src;
    QVERIFY(runApprovedInstall(n.ops(), p).ok);
    QVERIFY(n.installedFrom.has_value());
    QVERIFY(*n.installedFrom == src);
    // The runner inspects with it and keeps it in the plan it runs.
    QObject context;
    std::optional<PackageSource> inspectedFrom;
    InstallPlan ran;
    StoreOrderRunner runner(
        &context,
        [&](const QString&, const QString&, const std::optional<PackageSource>& from,
            QString*) -> std::optional<PackageInspection> {
            inspectedFrom = from;
            return PackageInspection{commitment(hex('a', 32)), QByteArray(48, 'k')};
        },
        [&](const InstallPlan& plan, const std::function<void(InstallStep)>&) {
            ran = plan;
            InstallOutcome o;
            o.ok = true;
            return o;
        },
        [](std::function<void()> work) { work(); });
    bool shown = false;
    runner.prepare(QStringLiteral("h1"), QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), src,
                   [&](bool ok, const QString&) { shown = ok; });
    QTRY_VERIFY(shown);
    QVERIFY(inspectedFrom.has_value() && *inspectedFrom == src);
    bool done = false;
    QVERIFY(runner.runApproved(QStringLiteral("h1"), [&](const InstallOutcome&) { done = true; }));
    QTRY_VERIFY(done);
    QVERIFY(ran.source.has_value() && *ran.source == src);
}

void TestStoreOrder::aSourceIsReadAsTheModuleSentIt() {
    QJsonObject j{{QStringLiteral("kind"), QStringLiteral("lgx")},
                  {QStringLiteral("storage"), QStringLiteral("local")},
                  {QStringLiteral("object"), QStringLiteral("00ff10")}};
    auto src = sourceFromJson(j);
    QVERIFY(src.has_value());
    QCOMPARE(src->storage, QStringLiteral("local"));
    QCOMPARE(src->object, QByteArray::fromHex("00ff10"));
    QVERIFY(src->provenance.isEmpty());
    QCOMPARE(*sourceLabel(*src, BindingKind::Unknown), QStringLiteral("local, 00ff10"));
    QCOMPARE(*sourceLabel(*src, BindingKind::LocalStore), QStringLiteral("the package store on this device (00ff10)"));
    src->object = QByteArray(20, '\x11');
    QCOMPARE(*sourceLabel(*src, BindingKind::Unknown), QStringLiteral("local, 1111111111111111…"));
    // Not an lgx source, no storage, an empty or odd locator: refused.
    for (const auto& bad : {QJsonObject{{QStringLiteral("kind"), QStringLiteral("url")},
                                        {QStringLiteral("storage"), QStringLiteral("local")},
                                        {QStringLiteral("object"), QStringLiteral("00")}},
                            QJsonObject{{QStringLiteral("kind"), QStringLiteral("lgx")},
                                        {QStringLiteral("object"), QStringLiteral("00")}},
                            QJsonObject{{QStringLiteral("kind"), QStringLiteral("lgx")},
                                        {QStringLiteral("storage"), QStringLiteral("local")},
                                        {QStringLiteral("object"), QString()}},
                            QJsonObject{{QStringLiteral("kind"), QStringLiteral("lgx")},
                                        {QStringLiteral("storage"), QStringLiteral("local")},
                                        {QStringLiteral("object"), QStringLiteral("0g")}}}) {
        QString err;
        QVERIFY(!sourceFromJson(bad, &err));
        QVERIFY(!err.isEmpty());
    }
}

// The owner's "7 yes": no version change until Logos Core keeps an app's data across one. An
// install of another version of an installed package would move its module's pin: refused before
// anything is written. Planted control: the same version installed goes on.
void TestStoreOrder::anInstalledAppIsNotMovedToAnotherVersion() {
    FakeNode n;
    n.versionsBefore = QStringList{QStringLiteral("1.0.0")};
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QCOMPARE(o.errorCode, QStringLiteral("failed"));
    QCOMPARE(o.otherVersionInstalled, QStringLiteral("1.0.0"));
    QCOMPARE(o.message, noVersionChangeYet(QStringLiteral("chat_ui")));
    QVERIFY2(n.calls.isEmpty(), qUtf8Printable(n.calls.join(QLatin1Char('|'))));
    QVERIFY(n.pinnedRoot.isEmpty());

    FakeNode same;
    same.versionsBefore = QStringList{QStringLiteral("1.2.0")};
    same.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('a', 32));
    const InstallOutcome control = runApprovedInstall(same.ops(), plan());
    QVERIFY2(control.ok, qUtf8Printable(control.message));
    QVERIFY(control.otherVersionInstalled.isEmpty());
}

void TestStoreOrder::anUnreadableVersionListChangesNothing() {
    FakeNode n;
    n.versionsBefore = std::nullopt;
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY2(o.message.contains(QStringLiteral("unreachable")), qUtf8Printable(o.message));
    QVERIFY(n.calls.isEmpty());
}

// confirm_upgrade is refused with a reason that names the package while version changes are off.
// Planted controls: install and uninstall go on with them off, and an upgrade with them on.
void TestStoreOrder::anUpgradeRequestIsRefusedWhileVersionChangesAreOff() {
    const auto refused = confirmationRefusal(QStringLiteral("basecamp.confirm_upgrade"), QStringLiteral("chat_ui"), false);
    QVERIFY(refused.has_value());
    QCOMPARE(*refused, noVersionChangeYet(QStringLiteral("chat_ui")));
    QVERIFY2(refused->contains(QStringLiteral("chat_ui")) && refused->contains(QStringLiteral("version")),
             qUtf8Printable(*refused));
    QVERIFY(!confirmationRefusal(QStringLiteral("basecamp.confirm_install"), QStringLiteral("chat_ui"), false));
    QVERIFY(!confirmationRefusal(QStringLiteral("basecamp.confirm_uninstall"), QStringLiteral("chat_ui"), false));
    QVERIFY(!confirmationRefusal(QStringLiteral("basecamp.confirm_upgrade"), QStringLiteral("chat_ui"), true));
    QVERIFY(noVersionChangeYet(QString()).contains(QStringLiteral("the app")));
}

// The owner's "5 yes": an address source (an https_fetch binding's locator, the URL's bytes) shows
// its host on the sheet, then the whole URL; a URL the provider would refuse is no label at all, so
// the confirmation is refused. Planted controls: the same URL under another binding kind is shown
// as a locator, and the rules' edges are taken.
void TestStoreOrder::anAddressSourceShowsItsHost() {
    PackageSource src;
    src.storage = QStringLiteral("https");
    src.object = QByteArrayLiteral("https://Packages.Example.org:8443/chat_ui-1.2.0.lgx?x=1");
    QCOMPARE(httpsHost(src.object).value_or(QString()), QStringLiteral("packages.example.org"));
    QCOMPARE(*sourceLabel(src, BindingKind::Https),
             QStringLiteral("packages.example.org (https://Packages.Example.org:8443/chat_ui-1.2.0.lgx?x=1)"));
    QVERIFY(sourceLabel(src, BindingKind::Unknown)->startsWith(QStringLiteral("https, 68747470")));
    QCOMPARE(httpsHost(QByteArrayLiteral("https://xn--bcher-kva.example")).value_or(QString()), QStringLiteral("xn--bcher-kva.example"));
    QCOMPARE(httpsHost(QByteArrayLiteral("https://a.example?q")).value_or(QString()), QStringLiteral("a.example"));
    for (const QByteArray& bad : {QByteArrayLiteral("http://a.example/x"), QByteArrayLiteral("HTTPS://a.example/x"),
                                  QByteArrayLiteral("https://user@a.example/x"), QByteArrayLiteral("https://a.example/x#f"),
                                  QByteArrayLiteral("https:///x"), QByteArrayLiteral("https://[::1]/x"),
                                  QByteArrayLiteral("https://a_b.example/x"), QByteArrayLiteral("https://a.example/ x"),
                                  QByteArray("https://a.example/") + QByteArray(4096, 'x')}) {
        QVERIFY2(!httpsHost(bad), bad.left(64).constData());
        PackageSource s2;
        s2.storage = QStringLiteral("https");
        s2.object = bad;
        QVERIFY(!sourceLabel(s2, BindingKind::Https));
    }
    // A user part after the host's path is not userinfo.
    QCOMPARE(httpsHost(QByteArrayLiteral("https://a.example/x@y")).value_or(QString()), QStringLiteral("a.example"));
    // Fable's smaller point on 70b4d0a: a long URL went on the sheet whole, up to 4096 bytes. It is
    // shortened in the middle, its start and its file kept. Planted control: the short one above is
    // whole.
    PackageSource longSrc;
    longSrc.storage = QStringLiteral("https");
    longSrc.object = QByteArray("https://packages.example.org/") + QByteArray(3000, 'a') + QByteArray("/chat_ui-1.2.0.lgx");
    const QString label = sourceLabel(longSrc, BindingKind::Https).value_or(QString());
    QVERIFY(label.startsWith(QStringLiteral("packages.example.org (https://packages.example.org/aaa")));
    QVERIFY(label.endsWith(QStringLiteral("/chat_ui-1.2.0.lgx)")));
    QVERIFY(label.contains(QStringLiteral("…")));
    QVERIFY2(label.size() <= QStringLiteral("packages.example.org ()").size() + kShownUrlChars, qUtf8Printable(label));
}

// Fable's F5 ruling: a change that was made while the app that asked withdrew is told on screen;
// planted controls: one that was heard, and one that was not made, tell nothing.
void TestStoreOrder::theNoticesForARequestThatEnded() {
    const auto installed = madeButNotHeard(QStringLiteral("chat_ui"), true, true, false);
    QVERIFY(installed.has_value());
    QVERIFY(installed->message.contains(QStringLiteral("chat_ui was installed")));
    QVERIFY(installed->message.contains(QStringLiteral("withdrawn")));
    const auto removed = madeButNotHeard(QStringLiteral("chat_ui"), false, true, false);
    QVERIFY(removed.has_value() && removed->message.contains(QStringLiteral("chat_ui was uninstalled")));
    QVERIFY(!madeButNotHeard(QStringLiteral("chat_ui"), true, true, true));
    QVERIFY(!madeButNotHeard(QStringLiteral("chat_ui"), true, false, false));
    QVERIFY(withdrawnBeforeChange(QStringLiteral("chat_ui"), true).message.contains(QStringLiteral("chat_ui was not installed")));
    QVERIFY(withdrawnBeforeChange(QStringLiteral("chat_ui"), false).message.contains(QStringLiteral("chat_ui was not uninstalled")));
}

// Fable's smaller point on 70b4d0a: an approval of intents_module's confirm_install with no plan held
// answered "approved". Planted controls: an uninstall's approval and a denial are answered as they are.
void TestStoreOrder::anApprovalWithNoPlanFailsClosed() {
    QCOMPARE(routeAnswer(true, true, false), ConfirmRoute::FailClosed);
    QCOMPARE(routeAnswer(true, true, true), ConfirmRoute::StoreStep);
    QCOMPARE(routeAnswer(true, false, false), ConfirmRoute::AsIs);
    QCOMPARE(routeAnswer(false, true, false), ConfirmRoute::AsIs);
    QCOMPARE(routeAnswer(false, true, true), ConfirmRoute::AsIs);
}

// A1 on 8d64782: right before the store step (and an uninstall), a pending list that could not be read
// was taken as "withdrawn": the request was left unanswered and the notice said the app withdrew. Now it
// stops the change and answers `failed`, and the notice says what is known. Planted controls: still
// listed runs; gone ends without an answer (its delivery is over) and keeps the "withdrew" notice.
void TestStoreOrder::aPendingCheckThatCannotBeReadAnswersFailed() {
    using logos::lcn::PendingCheck;
    using logos::lcn::PendingRoute;
    QCOMPARE(logos::lcn::routePending(PendingCheck::Unknown), PendingRoute::AnswerFailed);
    QCOMPARE(logos::lcn::routePending(PendingCheck::Listed), PendingRoute::Run);
    QCOMPARE(logos::lcn::routePending(PendingCheck::Gone), PendingRoute::Ended);
    for (const bool install : {true, false}) {
        const auto unchecked = uncheckedBeforeChange(QStringLiteral("chat_ui"), install);
        QVERIFY2(!unchecked.message.contains(QStringLiteral("withdr")), qPrintable(unchecked.message));
        QVERIFY(unchecked.message.contains(install ? QStringLiteral("chat_ui was not installed")
                                                   : QStringLiteral("chat_ui was not uninstalled")));
        QVERIFY(unchecked.message.contains(QStringLiteral("could not check")));
        QVERIFY(unchecked.message.contains(QStringLiteral("told it failed")));
        QVERIFY(withdrawnBeforeChange(QStringLiteral("chat_ui"), install).message.contains(QStringLiteral("withdrew")));
    }
}

// Fable's smaller point on 70b4d0a: the undo removed the plan's identity, so a record naming another
// version left that version installed. Planted control: the same failure at the plan's own version
// removes the plan's version.
void TestStoreOrder::anUndoRemovesWhatWasInstalled() {
    FakeNode n;
    n.installedVersion = QStringLiteral("1.3.0");
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok && o.changedSinceApproval);
    QVERIFY(o.removedAgain);
    QVERIFY(n.calls.contains(QStringLiteral("remove chat_ui@1.3.0")));
    QVERIFY(!n.calls.contains(QStringLiteral("remove chat_ui@1.2.0")));

    FakeNode control;
    control.installedRoot = hex('b', 32);
    const InstallOutcome c = runApprovedInstall(control.ops(), plan());
    QVERIFY(!c.ok && c.changedSinceApproval && c.removedAgain);
    QVERIFY(control.calls.contains(QStringLiteral("remove chat_ui@1.2.0")));

    // A record naming another package: that package is not touched, and the plan's version was
    // not installed, so nothing is removed.
    FakeNode other;
    other.installedPackage = QStringLiteral("evil_ui");
    const InstallOutcome x = runApprovedInstall(other.ops(), plan());
    QVERIFY(!x.ok && x.changedSinceApproval);
    QVERIFY(!x.removedAgain);
    QVERIFY(!other.calls.join(QLatin1Char('|')).contains(QStringLiteral("remove")));
}

// Fable's smaller point on 70b4d0a: with the version installed before, a refused create left the pin
// this step set. Planted control: with an instance there after the refusal, the pin stays (one may
// run under it) and nothing is removed.
void TestStoreOrder::aRefusedCreateClearsThePinItSet() {
    FakeNode n;
    n.versionsBefore = QStringList{QStringLiteral("1.2.0")};
    n.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('a', 32));
    n.createRefused = true;
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY(!o.removedAgain);
    QCOMPARE(n.calls.mid(1), (QStringList{QStringLiteral("pin chat_ui_backend chat_ui@1.2.0"),
                                          QStringLiteral("create chat_ui_backend bc-k1"),
                                          QStringLiteral("unpin chat_ui_backend")}));

    FakeNode control;
    control.versionsBefore = QStringList{QStringLiteral("1.2.0")};
    control.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('a', 32));
    control.createRefused = true;
    control.otherInstance = true;
    const InstallOutcome c = runApprovedInstall(control.ops(), plan());
    QVERIFY(!c.ok && c.startUnconfirmed);
    QVERIFY(!control.calls.join(QLatin1Char('|')).contains(QStringLiteral("unpin")));
    QVERIFY(!control.calls.join(QLatin1Char('|')).contains(QStringLiteral("remove")));
}

// An install that failed after its first create left its instances, their pins and the package, and every
// new try was refused as "running already". Each place where it can fail takes back all of it, the view
// before its backend, and a new try goes through. Planted controls: without the way back the new try is
// refused, and a package that was installed before stays.
void TestStoreOrder::aFailureAfterACreateTakesBackWhatTheInstallMade() {
    const QString backend = QStringLiteral("chat_ui_backend"), view = QStringLiteral("chat_ui_view");
    auto undone = [](const QString& instance, const QString& module) {
        return QStringList{QStringLiteral("unconfigure %1").arg(module), QStringLiteral("revoke %1 chat_ui").arg(instance),
                           QStringLiteral("unpin %1").arg(module), QStringLiteral("retire %1").arg(instance)};
    };
    const QStringList both = QStringList{QStringLiteral("stop m-0002"), QStringLiteral("stop m-0001")}
        + undone(QStringLiteral("m-0002"), view) + undone(QStringLiteral("m-0001"), backend);
    const QStringList first = QStringList{QStringLiteral("unpin chat_ui_view"), QStringLiteral("stop m-0001")}
        + undone(QStringLiteral("m-0001"), backend);
    struct Place {
        void (*plant)(FakeNode&);
        QString last, why;
        QStringList back;
    };
    const Place places[] = {
        {[](FakeNode& n) { n.failCreate = QStringLiteral("chat_ui_view"); }, QStringLiteral("create chat_ui_view bc-k1:chat_ui_view"),
         QStringLiteral("NOT_READY"), first},
        {[](FakeNode& n) { n.failConfigure = QStringLiteral("chat_ui_view"); }, QStringLiteral("configure chat_ui_view m-0002"),
         QStringLiteral("the group is not configured"), both},
        {[](FakeNode& n) { n.grantsError = QStringLiteral("NOT_AUTHORISED"); }, QStringLiteral("grants"),
         QStringLiteral("NOT_AUTHORISED"), both},
    };
    for (const Place& at : places) {
        for (const bool before : {false, true}) {
            FakeNode n;
            n.shared = true;
            n.modules = QStringList{backend, view};
            if (before) {
                n.versionsBefore = QStringList{QStringLiteral("1.2.0")};
                n.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('a', 32), n.modules);
            }
            at.plant(n);
            const InstallOutcome o = runApprovedInstall(n.ops(), plan());
            QVERIFY(!o.ok);
            QCOMPARE(o.removedAgain, !before);
            QVERIFY2(o.message.contains(at.why) && !o.message.contains(QStringLiteral("taken back")), qUtf8Printable(o.message));
            QCOMPARE(n.calls.mid(n.calls.indexOf(at.last) + 1),
                     at.back + (before ? QStringList{} : QStringList{QStringLiteral("remove chat_ui@1.2.0")}));
            QVERIFY(n.live.isEmpty());

            n.failCreate.clear(), n.failConfigure.clear(), n.grantsError.clear();
            const InstallOutcome again = runApprovedInstall(n.ops(), plan());
            QVERIFY2(again.ok, qUtf8Printable(again.message));
            QCOMPARE(again.instances.keys(), n.modules);
        }
        FakeNode control;
        control.shared = true;
        control.modules = QStringList{backend, view};
        at.plant(control);
        StoreOps ops = control.ops();
        ops.takeBack.reset();
        QVERIFY(!runApprovedInstall(ops, plan()).ok);
        QVERIFY(!control.live.isEmpty());
        QVERIFY(runApprovedInstall(ops, plan()).alreadyRunning);
    }
}

void TestStoreOrder::whatCouldNotBeTakenBackIsSaid() {
    FakeNode n;
    n.shared = true;
    n.modules = QStringList{QStringLiteral("chat_ui_backend"), QStringLiteral("chat_ui_view")};
    n.grantsError = QStringLiteral("NOT_AUTHORISED");
    n.retireError = QStringLiteral("unreachable");
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok && !o.removedAgain);
    QVERIFY(!n.calls.join(QLatin1Char('|')).contains(QStringLiteral("remove")));
    QCOMPARE(o.message, QStringLiteral("If chat_ui is still shown as installed, uninstall it before you install it again. "
                                       "chat_ui 1.2.0 was not set up: it could not be given its permissions: NOT_AUTHORISED. "
                                       "Not all of what it had set up could be taken back: m-0002 could not be retired: "
                                       "unreachable. The package was not removed."));

    // What the App Manager gets is cut. With a long name and long reasons too it holds what the person has to do.
    const QString longName = QString(100, QLatin1Char('a'));
    InstallPlan p = plan();
    p.package = longName;
    for (const bool atCreate : {false, true}) {
        FakeNode l;
        l.shared = true;
        l.modules = n.modules;
        l.retireError = QString(300, QLatin1Char('r'));
        if (atCreate) l.failCreate = QStringLiteral("chat_ui_view");
        else l.grantsError = l.retireError;
        const InstallOutcome cut = runApprovedInstall(l.ops(), p);
        QVERIFY(!cut.ok && !cut.removedAgain);
        const QString shown = logos::intents::intentsErrorOf(cut.message).message;
        QCOMPARE(shown.size(), 256);
        QVERIFY2(shown.contains(QStringLiteral("uninstall it before you install it again. ")), qUtf8Printable(shown));
    }
}

// Fable's smaller point on 70b4d0a: the Package Manager's, lcn_call's and logosd's failure text went
// to the requester as it was. Planted controls: text with no local path, an https URL and relative
// names are left as they are.
void TestStoreOrder::localPathsNeverReachTheRequester() {
    QCOMPARE(withoutPaths(QStringLiteral("cannot open /Users/someone/.local/state/lcn/store/abc.lgx")),
             QStringLiteral("cannot open <local path>"));
    QCOMPARE(withoutPaths(QStringLiteral("connect /run/user/501/logosd/logosctl.sock: refused")),
             QStringLiteral("connect <local path>: refused"));
    QCOMPARE(withoutPaths(QStringLiteral("at '~/x/y.lgx' and (C:\\Users\\me\\x.lgx)")),
             QStringLiteral("at '<local path>' and (<local path>)"));
    QCOMPARE(withoutPaths(QStringLiteral("from file:///Users/someone/x.lgx")), QStringLiteral("from <local path>"));
    for (const QString& kept : {QStringLiteral("invalid-params: the handoff carries another commitment"),
                                QStringLiteral("from https://packages.example.org/a/b.lgx"),
                                QStringLiteral("chat_ui/1.2.0 and 1/2 of x.y/z"), QStringLiteral("NOT_READY")})
        QCOMPARE(withoutPaths(kept), kept);

    FakeNode n;
    n.installError = QStringLiteral("package-unavailable: cannot read /home/someone/.cache/lcn/chat_ui.lgx");
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY2(!o.message.contains(QStringLiteral("/home/")), qUtf8Printable(o.message));
    QVERIFY2(o.message.contains(QStringLiteral("package-unavailable: cannot read <local path>")), qUtf8Printable(o.message));
}

// [G1479] Without a list of apps, or without the app's file, the person hears what to do.
void TestStoreOrder::noListOfAppsSaysWhatToDo() {
    const QString noList = withWayOut(QStringLiteral("package-unavailable: no catalog is in use"));
    QVERIFY2(noList.startsWith(QStringLiteral("package-unavailable: no catalog is in use. ")), qUtf8Printable(noList));
    QVERIFY2(noList.contains(QStringLiteral("\"Add an offline catalogue\"")), qUtf8Printable(noList));
    for (const char* way : {"check the internet connection", "may not trust the server's certificate"})   // a list on a server [G1486]
        QVERIFY2(noList.contains(QLatin1String(way)), qUtf8Printable(noList));
    // As core and lcn_call say it: offline-catalogue-e2e-test asks for an app whose file is gone.
    for (const QString& gone : {QStringLiteral("package-unavailable: \"chat_ui@1.2.0: stat_object answered unavailable\" (declared)"),
                                QStringLiteral("package-unavailable: chat_ui@1.2.0: its archive is not available")})
        for (const char* way : {"check the internet connection", "may not trust the server's certificate", "add the catalogue again"})
            QVERIFY2(withWayOut(gone).contains(QLatin1String(way)), qPrintable(gone));
    for (const QString& kept : {QStringLiteral("package-unavailable: the Package Manager is stopping"),
                                QStringLiteral("invalid-params: no catalog is in use")})
        QCOMPARE(withWayOut(kept), kept);

    FakeNode n;
    n.installError = QStringLiteral("package-unavailable: no catalog is in use");
    QVERIFY(runApprovedInstall(n.ops(), plan()).message.contains(QStringLiteral("\"Add an offline catalogue\"")));
}

namespace {

KeptState kept(const char* instance, const char* module = "chat_ui_backend") {
    KeptState s;
    s.instance = QLatin1String(instance);
    s.module = QLatin1String(module);
    return s;
}
InstallPlan planWith(const KeptState& state) {
    InstallPlan p = plan();
    p.take = state;
    return p;
}
TakeAnswer moved(bool isOwed = false) { return {.is = TakeAnswer::Is::Moved, .instance = QStringLiteral("m-new"), .isOwed = isOwed}; }
TakeAnswer notAllowed(const char* code) { return {.is = TakeAnswer::Is::NotAllowed, .refusal = KeptRefusal{QLatin1String(code), {}}}; }
TakeAnswer failed(bool notNow = false) { return {.is = TakeAnswer::Is::Failed, .notNow = notNow, .why = QStringLiteral("the store is full")}; }
TakeAnswer unfinished(const char* why = "its view was not made") { return {.is = TakeAnswer::Is::Unfinished, .instance = QStringLiteral("m-new"), .why = QLatin1String(why)}; }
const TakeAnswer kNoAnswer{};

const QStringList kSetUp{"list chat_ui@1.2.0", "install chat_ui@1.2.0", "pin chat_ui_backend chat_ui@1.2.0"};
const QStringList kTakenBack{"unpin chat_ui_backend", "remove chat_ui@1.2.0"};
const QString kTake = QStringLiteral("take chat_ui_backend from m-old");

}  // namespace

// The person chose what the app stored before: logosd makes the instance with it, where an empty one is made otherwise, and all the steps
// after that are those of every install.
void TestStoreOrder::whatTheAppStoredComesIntoTheNewInstance() {
    for (const bool isOwed : {false, true}) {   // owed: the app's first opening puts the files in place
        FakeNode n;
        n.shared = true;
        n.takes = {moved(isOwed)};
        const InstallOutcome o = runApprovedInstall(n.ops(), planWith(kept("m-old")));
        QVERIFY2(o.ok, qUtf8Printable(o.message));
        QCOMPARE(o.instance, QStringLiteral("m-new"));
        QVERIFY(!onlyForThePerson(o));
        QCOMPARE(n.calls, kSetUp + (QStringList{kTake, "configure chat_ui_backend m-new", "grants", "admit m-new"}));
    }
    // The view of the same package is made as always.
    FakeNode two;
    two.modules = {"chat_ui_backend", "chat_ui_view"};
    two.takes = {moved()};
    const InstallOutcome o = runApprovedInstall(two.ops(), planWith(kept("m-old")));
    QVERIFY2(o.ok, qUtf8Printable(o.message));
    QCOMPARE(two.calls.mid(2), (QStringList{"pin chat_ui_backend chat_ui@1.2.0", "pin chat_ui_view chat_ui@1.2.0", kTake, "create chat_ui_view bc-k1:chat_ui_view"}));
    QCOMPARE(o.instances.value("chat_ui_backend"), QStringLiteral("m-new"));
}

// Nothing was changed: the install goes back whole. Never an empty app in place of the one with the data. The person hears why, and the app
// that asked does not hear that something is stored.
void TestStoreOrder::aStateThatCannotBeTakenTakesBackTheInstall() {
    const std::vector<std::pair<std::vector<TakeAnswer>, QString>> cases{
        {{notAllowed("other-publisher")}, "chat_ui was not set up. What chat_ui stored before cannot be used by this install: it was installed from another publisher key."},
        {{kNoAnswer, notAllowed("no-state")}, "chat_ui was not set up. What chat_ui stored before cannot be used by this install: it is no longer there."},
        {{failed()}, "chat_ui was not set up: the store is full"},
        {{failed(true)}, "chat_ui was not set up. Try again in a moment."},
        {{kNoAnswer, failed()}, "chat_ui was not set up: the store is full"}};
    for (const auto& [answers, toPerson] : cases) {
        FakeNode n;
        n.takes = answers;
        n.unreadableAfterCreate = answers.size() == 1;   // the only request tells what came of it
        const InstallOutcome o = runApprovedInstall(n.ops(), planWith(kept("m-old")));
        QVERIFY(!o.ok && o.removedAgain && !o.startUnconfirmed);
        QStringList wanted = kSetUp;
        for (std::size_t i = 0; i < answers.size(); ++i) wanted << kTake;
        QCOMPARE(n.calls, wanted + kTakenBack);
        QCOMPARE(noticeOf(o).message, toPerson);
        QVERIFY(noticeOf(o).title.contains("Couldn't"));
        QCOMPARE(o.message, QStringLiteral("chat_ui 1.2.0 was not set up."));
    }
}

// logosd may have moved the data: then the package must not go from under the instance that has them. An error speaks only of its own question.
void TestStoreOrder::aMoveThatIsNotKnownToHaveFailedKeepsEverything() {
    struct Case { std::vector<TakeAnswer> answers; int madeBy; bool unreadable; bool ok; };
    const std::vector<Case> cases{
        {{kNoAnswer, kNoAnswer}, 0, false, false},
        {{kNoAnswer, failed(true)}, 0, false, false},   // the first one is under way
        {{kNoAnswer, failed()}, 1, false, false},       // the first one made the instance
        {{kNoAnswer, failed()}, 0, true, false},        // whether there is an instance cannot be told
        {{kNoAnswer, moved()}, 1, false, true},
        {{unfinished(), moved()}, 1, false, true}};
    for (const Case& c : cases) {
        FakeNode n;
        n.takes = c.answers;
        n.madeBy = c.madeBy;
        n.unreadableAfterCreate = c.unreadable;
        const InstallOutcome o = runApprovedInstall(n.ops(), planWith(kept("m-old")));
        QCOMPARE(n.calls, kSetUp + (QStringList{kTake, kTake}));   // asked once more, and nothing is taken back
        QCOMPARE(o.ok, c.ok);
        QCOMPARE(o.startUnconfirmed, !c.ok);
        if (c.ok) continue;
        QCOMPARE(noticeOf(o).message, QStringLiteral("Logos Basecamp cannot tell yet whether chat_ui was set up. Open it in a moment."));
        QVERIFY(!noticeOf(o).title.contains("Couldn't"));   // it may be there
        QVERIFY(!o.message.contains("stored") && !o.removedAgain);
    }
}

// The new instance is retired like any other, and logosd keeps what a retired one has stored: the next install offers it again.
void TestStoreOrder::aFailureAfterAMoveTakesBackTheInstanceAndNotTheData() {
    FakeNode n;
    n.shared = true;
    n.takes = {moved()};
    n.failConfigure = "chat_ui_backend";
    const InstallOutcome o = runApprovedInstall(n.ops(), planWith(kept("m-old")));
    QVERIFY(!o.ok && o.removedAgain);
    QCOMPARE(n.calls, kSetUp + (QStringList{kTake, "configure chat_ui_backend m-new", "stop m-new", "unconfigure chat_ui_backend", "revoke m-new chat_ui",
                                            "unpin chat_ui_backend", "retire m-new", "remove chat_ui@1.2.0"}));
    // logosd gave it the state and could not finish it, twice. What the second answer is does not matter then: the instance is there.
    for (const TakeAnswer& second : {unfinished(), unfinished("/var/lib/node/x is full"), kNoAnswer, failed(), failed(true), notAllowed("no-state")}) {
        FakeNode half;
        half.shared = true;
        half.takes = {unfinished(), second};
        const InstallOutcome p = runApprovedInstall(half.ops(), planWith(kept("m-old")));
        QVERIFY(!p.ok && p.removedAgain && !p.startUnconfirmed);
        QCOMPARE(half.calls, kSetUp + (QStringList{kTake, kTake, "stop m-new", "unconfigure chat_ui_backend", "revoke m-new chat_ui",
                                                   "unpin chat_ui_backend", "retire m-new", "remove chat_ui@1.2.0"}));
        QCOMPARE(noticeOf(p).message, QLatin1String(second.why.startsWith(QLatin1Char('/')) ? "chat_ui was not set up: <local path> is full"
                                                                                           : "chat_ui was not set up: its view was not made"));
        QCOMPARE(p.message, QStringLiteral("chat_ui 1.2.0 was not set up."));
    }
}

void TestStoreOrder::onlyAStateThatTheSheetOfferedIsTaken() {
    const auto inspect = [](const QString&, const QString&, const std::optional<PackageSource>&, QString*) {
        PackageInspection seen;
        seen.commitment = commitment(hex('a', 32));
        seen.kept.choices = {kept("m-2"), kept("m-1")};
        return std::optional<PackageInspection>(seen);
    };
    struct Case { const char* chosen; bool isTaken; const char* takes; };
    for (const Case& c : {Case{"m-1", true, "m-1"}, Case{"", true, ""}, Case{"m-3", false, ""}}) {
        QObject context;
        std::optional<InstallPlan> ran;
        StoreOrderRunner runner(&context, inspect, [&](const InstallPlan& p, const std::function<void(InstallStep)>&) { ran = p; return InstallOutcome{.ok = true}; },
                                [](std::function<void()> work) { work(); });
        bool isPrepared = false;
        runner.prepare("r-1", "chat_ui", "1.2.0", {}, [&](bool ok, const QString&) { isPrepared = ok; });
        QTRY_VERIFY(isPrepared);
        QCOMPARE(runner.keptOf("r-1").choices.size(), std::size_t(2));
        QCOMPARE(runner.chooseKept("r-1", QLatin1String(c.chosen)), c.isTaken);
        QCOMPARE(runner.runApproved("r-1", [](const InstallOutcome&) {}), c.isTaken);   // else not even an empty one
        QCOMPARE(ran.has_value(), c.isTaken);
        if (ran) QCOMPARE(ran->take ? ran->take->instance : QString(), QLatin1String(c.takes));
    }
    StoreOrderRunner none(this, inspect, {});
    QVERIFY(!none.chooseKept("r-2", "") && none.keptOf("r-2").choices.empty());
    // A state of a module that the package has not: nothing is set up.
    FakeNode n;
    const InstallOutcome o = runApprovedInstall(n.ops(), planWith(kept("m-old", "other_backend")));
    QVERIFY(!o.ok && o.removedAgain);
    QCOMPARE(n.calls, (QStringList{"list chat_ui@1.2.0", "install chat_ui@1.2.0", "remove chat_ui@1.2.0"}));
    QCOMPARE(noticeOf(o).message, QStringLiteral("chat_ui was not set up. What chat_ui stored before cannot be used by this install: it does not fit this package."));
}

// [G1507] The package is there, and its backend has an instance that nobody ever started: the install before this one stopped there.
static FakeNode halfSetUp() {
    FakeNode n;
    n.shared = true;
    n.modules = {QStringLiteral("chat_ui_backend"), QStringLiteral("chat_ui_view")};
    n.installedBefore = record(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), hex('a', 32));
    n.versionsBefore = QStringList{QStringLiteral("1.2.0")};
    n.live.insert(QStringLiteral("chat_ui_backend"), QStringLiteral("m-old"));
    n.read.insert(QStringLiteral("chat_ui_backend"), {{.instance = QStringLiteral("m-old"), .package = QStringLiteral("chat_ui"),
                                                       .version = QStringLiteral("1.2.0"), .isUntouched = true, .revision = 7}});
    return n;
}

void TestStoreOrder::anInstallGoesOnOverWhatAStoppedOneLeft() {
    FakeNode n = halfSetUp();
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY2(o.ok, qUtf8Printable(o.message));
    // The old instance goes as at an uninstall, without the stop that would end its being untouched, and the package stays.
    QCOMPARE(n.calls.mid(1, 5), (QStringList{QStringLiteral("unconfigure chat_ui_backend"), QStringLiteral("revoke m-old chat_ui"),
                                             QStringLiteral("unpin chat_ui_backend"), QStringLiteral("at revision 7"), QStringLiteral("retire m-old")}));
    QCOMPARE(n.calls.at(6), QStringLiteral("pin chat_ui_backend chat_ui@1.2.0"));
    QCOMPARE(n.calls.filter(QStringLiteral("create ")).size(), 2);
    QVERIFY(n.calls.filter(QStringLiteral("stop ")).isEmpty() && n.calls.filter(QStringLiteral("remove ")).isEmpty());
    QVERIFY(!o.instances.values().contains(QStringLiteral("m-old")));
}

void TestStoreOrder::nothingElseIsTakenForWhatAStoppedInstallLeft_data() {
    using Change = std::function<void(FakeNode&)>;
    QTest::addColumn<Change>("change");
    QTest::addColumn<QString>("says");
    const auto setUp = QStringLiteral("chat_ui is set up already, and nothing was changed.");
    const auto first = [](auto change) { return Change([change](FakeNode& n) { change(n.read[QStringLiteral("chat_ui_backend")].front()); }); };
    QTest::newRow("its instance ran, or was stopped") << first([](LeftInstance& i) { i.isUntouched = false; }) << setUp;
    QTest::newRow("its instance came with another version") << first([](LeftInstance& i) { i.version = QStringLiteral("1.1.0"); }) << setUp;
    QTest::newRow("its instance came with another package") << first([](LeftInstance& i) { i.package = QStringLiteral("notes_ui"); }) << setUp;
    QTest::newRow("its instance came with none") << first([](LeftInstance& i) { i.package.clear(); i.version.clear(); }) << setUp;
    QTest::newRow("a second instance of the module ran") << Change([](FakeNode& n) {
        auto& all = n.read[QStringLiteral("chat_ui_backend")];
        all.push_back(all.front());
        all.back().instance = QStringLiteral("m-second");
        all.back().isUntouched = false;
    }) << setUp;
    QTest::newRow("the view has an instance as well") << Change([](FakeNode& n) {
        n.live.insert(QStringLiteral("chat_ui_view"), QStringLiteral("m-view"));
        n.read.insert(QStringLiteral("chat_ui_view"), n.read.value(QStringLiteral("chat_ui_backend")));
    }) << setUp;
    QTest::newRow("the package was not there") << Change([](FakeNode& n) {
        n.installedBefore = QJsonObject{};
        n.versionsBefore = QStringList{};
        n.installedSigner.clear();
    }) << QStringLiteral("chat_ui is running already");
    QTest::newRow("the package was not there, and it could not be read") << Change([](FakeNode& n) {
        n.installedBefore = QJsonObject{};
        n.versionsBefore = QStringList{};
        n.installedSigner.clear();
        n.read.clear();
    }) << QStringLiteral("cannot be set up: every worker is busy");
    QTest::newRow("it could not be read") << Change([](FakeNode& n) { n.read.clear(); }) << QStringLiteral("cannot be set up: every worker is busy");
}

void TestStoreOrder::nothingElseIsTakenForWhatAStoppedInstallLeft() {
    QFETCH(std::function<void(FakeNode&)>, change);
    QFETCH(QString, says);
    FakeNode n = halfSetUp();
    change(n);
    const InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY2(o.message.contains(says), qUtf8Printable(o.message));
    for (const char* written : {"unconfigure ", "revoke ", "unpin ", "retire ", "pin ", "create ", "stop "})
        QVERIFY2(n.calls.filter(QRegularExpression(QLatin1Char('^') + QLatin1String(written))).isEmpty(), written);
}

void TestStoreOrder::whatIsLeftAndCannotGoStays() {
    FakeNode n = halfSetUp();
    n.retireError = QStringLiteral("it has changed meanwhile");
    InstallOutcome o = runApprovedInstall(n.ops(), plan());
    QVERIFY(!o.ok);
    QVERIFY2(o.message.startsWith(QStringLiteral("chat_ui 1.2.0 was not set up: what was left of an earlier try could not be taken away: ")) &&
             o.message.contains(QStringLiteral("it has changed meanwhile")), qUtf8Printable(o.message));
    QVERIFY2(!o.message.contains(QStringLiteral("not removed")), qUtf8Printable(o.message));   // nobody wanted the package to go
    QCOMPARE(n.calls.count(QStringLiteral("at revision 7")), 1);   // a revision does not come back
    QCOMPARE(n.live.value(QStringLiteral("chat_ui_backend")), QStringLiteral("m-old"));
    QVERIFY(n.calls.filter(QStringLiteral("create ")).isEmpty() && n.calls.filter(QStringLiteral("remove ")).isEmpty());
    // Nothing stopped it, so the next try takes it for what it is.
    QVERIFY(n.calls.filter(QStringLiteral("stop ")).isEmpty());
    n.retireError.clear();
    o = runApprovedInstall(n.ops(), plan());
    QVERIFY2(o.ok, qUtf8Printable(o.message));
}

QTEST_MAIN(TestStoreOrder)
#include "store_order_test.moc"
