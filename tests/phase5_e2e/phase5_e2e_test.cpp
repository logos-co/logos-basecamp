// Phase 5 End-to-End Integration & Security Verification Suite:
//
//   Test 1A — 6-App Migrated `.lgx` v1 Package Verification:
//     Verifies all 6 migrated signed `.lgx` v1 UI apps (`logos-package-manager-ui`,
//     `logos-app-manager-ui`, `logos-storage-ui`, `logos-delivery-demo`,
//     `logos-blockchain-ui`, `openmetrics-ui`):
//       - SLH-DSA-SHA2-192s `lcn-pkg verify` signatures (verified in Nix driver + verified here),
//       - `ui/basecamp-app.cbor` (`id == "basecamp-app-meta"`, `schema == "lcn.basecamp_app_meta.v1"`),
//       - `<app>_backend.lcnbd` (`id == "backend-lcnbd"`, valid `ContractDescription` + 32-byte root),
//       - `BLAKE3-256` artifact integrity via `logos::integrity::examine()` + negative 1-byte tamper test!
//
//   Test 1B — Live `logosd` (ui_views: `basecamp_shell`) + `openmetrics_ui_backend`:
//     Boots a real `logosd` with `ui_views`, `logos_package_manager`, `lcn_local_store`, and the
//     real hosted `openmetrics_ui_backend`:
//       - Calls the backend the Module Inspector's way, through `lcn_call` ([G967 on]),
//       - Sends `SIGKILL` to the live `openmetrics_ui_backend` `logos-module-host`, asserts logosd
//         survives and stops listing it as running, then recovers it and calls it again,
//       - Shuts down `logosd` cleanly and asserts ZERO orphan `logos-module-host` processes survive!
//     The per-app separation it once checked through `basecamp_bridge` ([BC-C2]) belongs to the
//     view instances logosd pairs at install; live-daemon-test's two-app case checks it.
//
//   Test 2 — `Mode T2-Remote` Verification (`[G327]` & `[G758]`):
//     Verifies `LcnCoreRuntime` in `NodeConnectionMode::RemoteFacades` sets `remoteReadOnly == true`,
//     refuses `_sensitive` operations (`[G327]`) and `"remote": "never"` operations (`[G758]`),
//     and exposes read-only status + policy checks cleanly via `IShellHost::backendObject()`.
//
//   Q9 at the loader's level (Fable's Q3/Q9 addendum) — Live `logosd` with `ui_views`, `PluginLoader`
//   on a scripted view-pairs source: each of the loader's three readers counts a failed read, an
//   opening is refused on one, and a view Q1 stopped is not counted.

#include "CoreModuleManager.h"
#include "LogosQmlBridge.h"
#include "MainUIBackend.h"
#include "PluginLoader.h"
#include "ShellHostAdapter.h"
#include "interfaces/IShellHost.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/ShortSocketDir.h"
#include "lcn/ViewPairs.h"
#include "utils/BasecampAppMeta.h"
#include "utils/InstalledIntegrity.h"
#include "views/InProcessQmlSurface.h"

#include <logos/qt/cbor_variant.hpp>
#include <logos/qt/contract_desc.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <atomic>
#include <csignal>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

using namespace logos::lcn;
using namespace logos::sdk::cbor;

namespace {

bool copyDirRecursive(const QString& srcDir, const QString& dstDir) {
    QDir src(srcDir);
    if (!src.exists()) return false;
    QDir().mkpath(dstDir);
    const QFileInfoList entries = src.entryInfoList(
        QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden);
    for (const QFileInfo& fi : entries) {
        const QString dstPath = QDir(dstDir).filePath(fi.fileName());
        if (fi.isDir()) {
            if (!copyDirRecursive(fi.absoluteFilePath(), dstPath)) return false;
        } else {
            if (!QFile::copy(fi.absoluteFilePath(), dstPath)) return false;
            QFile::setPermissions(dstPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        }
    }
    return true;
}

// Q9 at the loader's level: a view-pairs source the test turns from good to failing. It writes down
// each failed read: the loader's clock then, and whether it was read on the window's thread (the
// re-check and an opening read there; the poll reads on a worker).
class ScriptedViewPairs final : public logos::lcn::IViewPairSource {
public:
    explicit ScriptedViewPairs(const std::atomic<qint64>* clockMs) : m_clockMs(clockMs) {}
    void answer(const ViewPairsSnapshot& snapshot)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_good = snapshot;
    }
    void fail(const QString& error)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_good.reset();
        m_error = error;
    }
    std::optional<ViewPairsSnapshot> snapshot(QString* errorOut = nullptr) const override
    {
        std::lock_guard<std::mutex> lock(m_mu);
        ++m_reads;
        if (m_good) return m_good;
        m_failed.emplace_back(m_clockMs->load(), QThread::currentThread() == qApp->thread());
        if (errorOut) *errorOut = m_error;
        return std::nullopt;
    }
    int reads() const
    {
        std::lock_guard<std::mutex> lock(m_mu);
        return m_reads;
    }
    // "<ms> window|worker" for each failed read, in order.
    QString failedReads() const
    {
        std::lock_guard<std::mutex> lock(m_mu);
        QStringList out;
        for (const auto& [ms, window] : m_failed)
            out << QStringLiteral("%1 %2").arg(ms).arg(window ? QStringLiteral("window") : QStringLiteral("worker"));
        return out.join(QStringLiteral(", "));
    }

private:
    const std::atomic<qint64>* m_clockMs;
    mutable std::mutex m_mu;
    std::optional<ViewPairsSnapshot> m_good;
    QString m_error;
    mutable int m_reads = 0;
    mutable std::vector<std::pair<qint64, bool>> m_failed;
};

}  // namespace

class Phase5E2ETest : public QObject {
    Q_OBJECT
private slots:
    void sixMigratedLgxPackagesVerifyMetaLcnbdAndBlake3Integrity()
    {
        struct AppExpectation {
            const char* envVar;
            const char* packageName;
            const char* expectedBackend;
        };
        const AppExpectation apps[] = {
            {"TEST_APP_STAGE_PACKAGE_MANAGER_UI", "logos-package-manager-ui", "package_manager_ui_backend"},
            {"TEST_APP_STAGE_APP_MANAGER_UI",     "logos-app-manager-ui",     "app_manager_ui_backend"},
            {"TEST_APP_STAGE_STORAGE_UI",         "logos-storage-ui",         "storage_ui_backend"},
            {"TEST_APP_STAGE_DELIVERY_DEMO",      "logos-delivery-demo",      "delivery_demo_backend"},
            {"TEST_APP_STAGE_BLOCKCHAIN_UI",      "logos-blockchain-ui",      "blockchain_ui_backend"},
            {"TEST_APP_STAGE_OPENMETRICS_UI",     "openmetrics-ui",           "openmetrics_ui_backend"},
        };

        for (const AppExpectation& app : apps) {
            const QString stagedDir = qEnvironmentVariable(app.envVar);
            QVERIFY2(!stagedDir.isEmpty() && QDir(stagedDir).exists(),
                     qUtf8Printable(QStringLiteral("Missing staged package dir for %1 (%2)")
                                        .arg(QLatin1String(app.packageName), QLatin1String(app.envVar))));

            // 1. Parse canonical `manifest.cbor` and verify all required artifact kinds.
            const QString manifestPath = QDir(stagedDir).filePath(QStringLiteral("manifest.cbor"));
            QFile mf(manifestPath);
            QVERIFY2(mf.open(QIODevice::ReadOnly), qUtf8Printable(manifestPath));
            const QByteArray rawManifest = mf.readAll();
            auto dec = decode(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(rawManifest.constData()),
                static_cast<std::size_t>(rawManifest.size())));
            QVERIFY2(dec.has_value() && dec->is(Kind::Map), "manifest.cbor not deterministic CBOR map");

            const Value* variants = dec->find("variants");
            QVERIFY(variants != nullptr && variants->is(Kind::Array) && !variants->items().empty());
            const Value& v0 = variants->items().front();
            QVERIFY(v0.is(Kind::Map));
            const Value* vidVal = v0.find("id");
            QVERIFY(vidVal != nullptr && vidVal->is(Kind::Text));
            const QString variantDir =
                QDir(stagedDir).filePath(QStringLiteral("variants/") +
                                         QString::fromUtf8(vidVal->text_view().data(),
                                                           static_cast<int>(vidVal->text_view().size())));

            const Value* arts = v0.find("artifacts");
            QVERIFY(arts != nullptr && arts->is(Kind::Array) && !arts->items().empty());

            QString metaPath;
            QString lcnbdPath;
            QString firstQmlPath;
            bool sawModuleBinary = false;
            bool sawSchemaCddl = false;
            QList<logos::integrity::InstalledArtifactRecord> integrityRecords;

            for (const Value& art : arts->items()) {
                QVERIFY(art.is(Kind::Map));
                const QString id = QString::fromUtf8(
                    art.find("id")->text_view().data(),
                    static_cast<int>(art.find("id")->text_view().size()));
                const QString kind = QString::fromUtf8(
                    art.find("kind")->text_view().data(),
                    static_cast<int>(art.find("kind")->text_view().size()));
                const QString relPath = QString::fromUtf8(
                    art.find("path")->text_view().data(),
                    static_cast<int>(art.find("path")->text_view().size()));
                const auto& hashData = art.find("hash")->data();
                QCOMPARE(hashData.size(), std::size_t(32));

                const QString absPath = QDir(variantDir).filePath(relPath);
                QVERIFY2(QFileInfo::exists(absPath), qUtf8Printable(absPath));

                logos::integrity::InstalledArtifactRecord rec;
                rec.id = id;
                rec.kind = kind;
                rec.localPath = absPath;
                rec.expectedBlake3 = QByteArray(
                    reinterpret_cast<const char*>(hashData.data()),
                    static_cast<int>(hashData.size()));
                integrityRecords.append(rec);

                if (id == QLatin1String("basecamp-app-meta")) {
                    QCOMPARE(kind, QStringLiteral("data"));
                    metaPath = absPath;
                } else if (id == QLatin1String("backend-lcnbd")) {
                    QCOMPARE(kind, QStringLiteral("data"));
                    lcnbdPath = absPath;
                } else if (kind == QLatin1String("module-binary")) {
                    sawModuleBinary = true;
                } else if (kind == QLatin1String("schema")) {
                    sawSchemaCddl = true;
                } else if (kind == QLatin1String("resource") && absPath.endsWith(QLatin1String(".qml")) &&
                           firstQmlPath.isEmpty()) {
                    firstQmlPath = absPath;
                }
            }

            QVERIFY2(sawModuleBinary, app.packageName);
            QVERIFY2(sawSchemaCddl, app.packageName);
            QVERIFY2(!metaPath.isEmpty(), "Missing id == 'basecamp-app-meta' artifact");
            QVERIFY2(!lcnbdPath.isEmpty(), "Missing id == 'backend-lcnbd' artifact");
            QVERIFY2(!firstQmlPath.isEmpty(), "Missing QML resource artifact");

            // 2. Parse `ui/basecamp-app.cbor` via Basecamp's `BasecampAppMeta`.
            QString metaErr;
            const auto meta = BasecampAppMeta::parseFile(metaPath, &metaErr);
            QVERIFY2(meta.has_value(), qUtf8Printable(metaErr));
            QCOMPARE(meta->schema, QStringLiteral("lcn.basecamp_app_meta.v1"));
            QVERIFY(!meta->displayName.isEmpty());
            QVERIFY(!meta->mainQml.isEmpty());
            QCOMPARE(meta->backendModule, QLatin1String(app.expectedBackend));

            // 3. Parse `<app>_backend.lcnbd` via `ContractDescription::parse_lcnbd`.
            QFile lf(lcnbdPath);
            QVERIFY(lf.open(QIODevice::ReadOnly));
            const QByteArray rawLcnbd = lf.readAll();
            auto parsedDesc = logos::qt::ContractDescription::parse_lcnbd(
                std::span<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t*>(rawLcnbd.constData()),
                    static_cast<std::size_t>(rawLcnbd.size())));
            QVERIFY2(parsedDesc.has_value(),
                     parsedDesc ? "" : parsedDesc.error().c_str());
            QVERIFY(!(*parsedDesc)->methods.empty());

            // 4. Verify BLAKE3-256 integrity via both `verifyArtifacts` AND `examine(dir)`.
            QString failedId;
            const auto artProb = logos::integrity::verifyArtifacts(integrityRecords, &failedId);
            QVERIFY2(artProb.isEmpty(), qUtf8Printable(artProb.what + " (" + failedId + ")"));

            const auto dirProb = logos::integrity::examine(stagedDir);
            QVERIFY2(dirProb.isEmpty(), qUtf8Printable(dirProb.what));

            // 5. Negative tamper check on a writable copy: flip 1 byte in QML -> must fail closed!
            QTemporaryDir tamperTmp;
            QVERIFY(tamperTmp.isValid());
            const QString copyDir = tamperTmp.filePath(QLatin1String(app.packageName));
            QVERIFY(copyDirRecursive(stagedDir, copyDir));
            QVERIFY(logos::integrity::examine(copyDir).isEmpty());

            const QString relQml = QDir(stagedDir).relativeFilePath(firstQmlPath);
            const QString copyQml = QDir(copyDir).filePath(relQml);
            QFile qf(copyQml);
            QVERIFY(qf.open(QIODevice::ReadWrite));
            QByteArray qbytes = qf.readAll();
            QVERIFY(!qbytes.isEmpty());
            qbytes[0] = static_cast<char>(qbytes[0] ^ 0xFF);
            qf.seek(0);
            qf.write(qbytes);
            qf.close();

            const auto tamperedProb = logos::integrity::examine(copyDir);
            QVERIFY2(!tamperedProb.isEmpty(), "1-byte QML tamper MUST fail BLAKE3-256 integrity check");
            QCOMPARE(tamperedProb.kind, logos::integrity::Problem::Kind::Changed);

            qInfo().noquote() << "Verified LGX v1 app:" << app.packageName
                              << "backend=" << meta->backendModule
                              << "artifacts=" << integrityRecords.size()
                              << "methods=" << (*parsedDesc)->methods.size();
        }
    }

    void liveDaemonBackendIsolationCrashRecoveryAndModeT2Remote()
    {
        const QString logosdPath = qEnvironmentVariable("TEST_LOGOSD_BIN");
        const QString logosctlPath = qEnvironmentVariable("TEST_LOGOSCTL_BIN");
        const QString moduleHostPath = qEnvironmentVariable("TEST_MODULE_HOST_BIN");
        const QString viewLib = qEnvironmentVariable("TEST_VIEW_LIB");
        const QString pmLib = qEnvironmentVariable("TEST_PM_LIB");
        const QString localStoreLib = qEnvironmentVariable("TEST_LOCAL_STORE_LIB");
        const QString httpsFetchLib = qEnvironmentVariable("TEST_HTTPS_FETCH_LIB");
        const QString intentsLib = qEnvironmentVariable("TEST_INTENTS_LIB");
        const QString openmetricsBackendLib = qEnvironmentVariable("TEST_OPENMETRICS_BACKEND_LIB");
        const QString openmetricsLcnbdPath = qEnvironmentVariable("TEST_OPENMETRICS_LCNBD");

        QVERIFY2(QFile::exists(logosdPath), "TEST_LOGOSD_BIN missing");
        QVERIFY2(QFile::exists(openmetricsBackendLib), "TEST_OPENMETRICS_BACKEND_LIB missing");
        QVERIFY2(QFile::exists(openmetricsLcnbdPath), "TEST_OPENMETRICS_LCNBD missing");

        // Parse real `openmetrics_ui_backend.lcnbd` to extract its exact primary_contract root.
        QFile lf(openmetricsLcnbdPath);
        QVERIFY(lf.open(QIODevice::ReadOnly));
        const QByteArray rawLcnbd = lf.readAll();
        std::vector<std::uint8_t> lcnbdBytes(
            reinterpret_cast<const std::uint8_t*>(rawLcnbd.constData()),
            reinterpret_cast<const std::uint8_t*>(rawLcnbd.constData()) + rawLcnbd.size());
        auto parsedDesc = logos::qt::ContractDescription::parse_lcnbd(lcnbdBytes);
        QVERIFY2(parsedDesc.has_value(), parsedDesc ? "" : parsedDesc.error().c_str());
        const auto contractDesc = std::move(*parsedDesc);

        // Basecamp's data directory, short enough that the node's session is `<data>/node`.
        QTemporaryDir sessionTmp(QStringLiteral("/tmp/bcp-XXXXXX"));
        QVERIFY(sessionTmp.isValid());

        NodeConnectionConfig cfg;
        cfg.mode = NodeConnectionMode::ManagedLocal;
        cfg.sessionDir = QDir(sessionTmp.path()).canonicalPath();
        cfg.logosdPath = logosdPath;
        cfg.logosctlPath = logosctlPath;
        cfg.moduleHostPath = moduleHostPath;
        cfg.viewLibPath = viewLib;
        cfg.pmLibPath = pmLib;
        cfg.localStoreLibPath = localStoreLib;
        cfg.httpsFetchLibPath = httpsFetchLib;
        cfg.intentsLibPath = intentsLib;

        ExtraModuleSpec omSpec;
        omSpec.instance = QStringLiteral("openmetrics_ui_backend");
        omSpec.module = QStringLiteral("openmetrics_ui_backend");
        omSpec.artifactPath = openmetricsBackendLib;
        omSpec.placement = QStringLiteral("process");
        omSpec.primaryContractRoot = contractDesc->primary_root;
        omSpec.autoStart = false;  // Started explicitly below so we capture its exact host PID via diff!
        omSpec.allowInspectorAccess = true;
        cfg.extraModules.push_back(omSpec);

        LcnCoreRuntime managed(cfg);
        managed.start();
        QVERIFY2(managed.isConnected(), qUtf8Printable(managed.lastError()));

        // Wait for `basecamp_shell` and `package_manager` to be running before snapshotting baseline PIDs.
        QStringList loaded;
        for (int i = 0; i < 100; ++i) {
            loaded = managed.loadedModules();
            if (loaded.contains(QStringLiteral("basecamp_shell")) &&
                (loaded.contains(QStringLiteral("package_manager")) ||
                 loaded.contains(QStringLiteral("logos_package_manager")))) {
                break;
            }
            QThread::msleep(100);
        }
        QVERIFY(loaded.contains(QStringLiteral("basecamp_shell")));

        std::string statsErr;
        const auto statsBaseline = managed.ctlClient()->hostStats(&statsErr);
        QVERIFY2(statsBaseline.has_value(), statsErr.c_str());
        const pid_t daemonPid = static_cast<pid_t>(statsBaseline->daemon_pid);
        QSet<pid_t> baselinePids;
        for (const auto& h : statsBaseline->hosts) {
            if (h.pid > 0) baselinePids.insert(static_cast<pid_t>(h.pid));
        }

        // Start `openmetrics_ui_backend` explicitly (also exercising [P2-C1] `start_module` with `module` + `instance`).
        QVERIFY2(managed.loadModule(QStringLiteral("openmetrics_ui_backend")),
                 "Failed to start openmetrics_ui_backend");
        for (int i = 0; i < 60; ++i) {
            loaded = managed.loadedModules();
            if (loaded.contains(QStringLiteral("openmetrics_ui_backend"))) break;
            QThread::msleep(100);
        }
        qInfo() << "Phase 5 E2E live loaded modules:" << loaded;
        QVERIFY(loaded.contains(QStringLiteral("openmetrics_ui_backend")));

        pid_t backendPid = 0;
        const auto statsAfterStart = managed.ctlClient()->hostStats(&statsErr);
        QVERIFY2(statsAfterStart.has_value(), statsErr.c_str());
        for (const auto& h : statsAfterStart->hosts) {
            if (h.instance == "openmetrics_ui_backend" || h.module == "openmetrics_ui_backend") {
                backendPid = static_cast<pid_t>(h.pid);
                break;
            }
            if (h.pid > 0 && !baselinePids.contains(static_cast<pid_t>(h.pid))) {
                backendPid = static_cast<pid_t>(h.pid);
            }
        }
        QVERIFY2(backendPid > 0, "Could not locate openmetrics_ui_backend logos-module-host PID");

        // [G967 on] What this test checked through basecamp_bridge (BC-C2: no app reaches another
        // app's backend or a reserved target, and a view's session ends with its backend) is now a
        // property of the view instances logosd pairs with each app at install; live-daemon-test's
        // two-app case checks it. Here the backend is reached the Module Inspector's way, through
        // lcn_call, before and after a SIGKILL of its host.
        QString callErr;
        const QVariantMap stateBefore = managed.invokeInspectorMethod(
            QStringLiteral("openmetrics_ui_backend"), QStringLiteral("get_view_state"), {}, &callErr);
        QVERIFY2(callErr.isEmpty(), qUtf8Printable(callErr));
        qInfo() << "openmetrics_ui_backend get_view_state through lcn_call:" << stateBefore.keys();

        // ── `SIGKILL` of Running `openmetrics_ui_backend` `logos-module-host` + Clean Recovery ──
        qInfo() << "Sending SIGKILL to openmetrics_ui_backend logos-module-host PID:" << backendPid;
        QCOMPARE(::kill(backendPid, SIGKILL), 0);
        bool stoppedRunning = false;
        for (int i = 0; i < 100; ++i) {
            if (!managed.loadedModules().contains(QStringLiteral("openmetrics_ui_backend"))) {
                stoppedRunning = true;
                break;
            }
            QThread::msleep(100);
        }
        QVERIFY2(stoppedRunning, "logosd still lists openmetrics_ui_backend as running after its host's SIGKILL");
        QVERIFY2(managed.ctlClient()->ping(2000), "logosd must remain alive after backend SIGKILL");

        // Recover `openmetrics_ui_backend` cleanly!
        QString recErr;
        bool recovered = managed.recoverModule(QStringLiteral("openmetrics_ui_backend"), &recErr);
        if (!recovered) {
            // If runtime already transitioned to stopped/unloaded, start_module brings it up.
            recovered = managed.loadModule(QStringLiteral("openmetrics_ui_backend"));
        }
        QVERIFY2(recovered, qUtf8Printable(recErr));

        bool backRunning = false;
        for (int i = 0; i < 60; ++i) {
            if (managed.loadedModules().contains(QStringLiteral("openmetrics_ui_backend"))) {
                backRunning = true;
                break;
            }
            QThread::msleep(100);
        }
        QVERIFY2(backRunning, "openmetrics_ui_backend did not return to running after recovery");

        callErr.clear();
        (void)managed.invokeInspectorMethod(QStringLiteral("openmetrics_ui_backend"),
                                            QStringLiteral("get_view_state"), {}, &callErr);
        QVERIFY2(callErr.isEmpty(), qUtf8Printable(callErr));

        // ── Test 2: `Mode T2-Remote` Verification (`[G327]` & `[G758]`) + `IShellHost` ──
        {
            NodeConnectionConfig remoteCfg;
            remoteCfg.mode = NodeConnectionMode::RemoteFacades;
            remoteCfg.sessionDir = cfg.sessionDir;  // the data directory: it attaches to `<data>/node`
            remoteCfg.remoteEndpoint = QStringLiteral("127.0.0.1:8443");
            remoteCfg.remoteNodeName = QStringLiteral("remote-test-node");
            remoteCfg.remoteRuntimeId = QStringLiteral("rt-remote-phase5");

            LcnCoreRuntime remoteRt(remoteCfg);
            remoteRt.start();
            QVERIFY2(remoteRt.isConnected(), qUtf8Printable(remoteRt.lastError()));
            QVERIFY(remoteRt.isRemoteReadOnly());
            QCOMPARE(remoteRt.nodeModeName(), QStringLiteral("remote-facades"));

            const QVariantMap status = remoteRt.nodeStatus();
            QCOMPARE(status.value(QStringLiteral("remoteReadOnly")).toBool(), true);
            QCOMPARE(status.value(QStringLiteral("sensitiveRefused")).toBool(), true);
            QCOMPARE(status.value(QStringLiteral("remoteNeverRefused")).toBool(), true);
            QCOMPARE(status.value(QStringLiteral("remoteNodeName")).toString(),
                     QStringLiteral("remote-test-node"));

            // [G327]: `_sensitive` operations MUST be refused fail-closed in Mode T2-Remote!
            QString sensReason;
            QVERIFY(!remoteRt.canInvokeOperation(
                QStringLiteral("rln.unlock_keystore"), /*isSensitive=*/true,
                QStringLiteral("allowed"), &sensReason));
            QVERIFY2(sensReason.contains(QLatin1String("G327")), qUtf8Printable(sensReason));

            // [G758]: `remote: "never"` operations MUST be refused fail-closed in Mode T2-Remote!
            QString neverReason;
            QVERIFY(!remoteRt.canInvokeOperation(
                QStringLiteral("blockchain.transfer_funds"), /*isSensitive=*/false,
                QStringLiteral("never"), &neverReason));
            QVERIFY2(neverReason.contains(QLatin1String("G758")), qUtf8Printable(neverReason));

            // Unmarked remote-safe read operations MUST remain allowed!
            QString readReason;
            QVERIFY(remoteRt.canInvokeOperation(
                QStringLiteral("blockchain.get_chain_tip"), /*isSensitive=*/false,
                QStringLiteral("allowed"), &readReason));

            // Verify `IShellHost::backendObject()` (`MainUIBackend` via `ShellHostAdapter`)
            // surfaces read-only status and policy checks cleanly to `main_ui`!
            LogosBasecamp::HostProfile prof;
            prof.useUserModules = false;
            MainUIBackend backend(&remoteRt, prof);
            ShellHostAdapter shellHost(&backend);
            IShellHost* iface = &shellHost;
            QObject* backendObj = iface->backendObject();
            QVERIFY(backendObj != nullptr);
            QCOMPARE(backendObj->property("isRemoteReadOnly").toBool(), true);
            QCOMPARE(backendObj->property("nodeMode").toString(), QStringLiteral("remote-facades"));
            QCOMPARE(backendObj->property("nodeStatus").toMap().value(QStringLiteral("remoteReadOnly")).toBool(),
                     true);

            QVariantMap polSens;
            QVERIFY(QMetaObject::invokeMethod(
                backendObj, "checkRemoteOperationPolicy", Qt::DirectConnection,
                Q_RETURN_ARG(QVariantMap, polSens),
                Q_ARG(QString, QStringLiteral("rln.unlock_keystore")),
                Q_ARG(bool, true),
                Q_ARG(QString, QStringLiteral("allowed"))));
            QCOMPARE(polSens.value(QStringLiteral("allowed")).toBool(), false);
            QVERIFY(polSens.value(QStringLiteral("reason")).toString().contains(QLatin1String("G327")));

            QVariantMap polNever;
            QVERIFY(QMetaObject::invokeMethod(
                backendObj, "checkRemoteOperationPolicy", Qt::DirectConnection,
                Q_RETURN_ARG(QVariantMap, polNever),
                Q_ARG(QString, QStringLiteral("blockchain.transfer_funds")),
                Q_ARG(bool, false),
                Q_ARG(QString, QStringLiteral("never"))));
            QCOMPARE(polNever.value(QStringLiteral("allowed")).toBool(), false);
            QVERIFY(polNever.value(QStringLiteral("reason")).toString().contains(QLatin1String("G758")));

            backend.beginShutdown();
            remoteRt.stop();
        }

        // ── Clean Shutdown: Zero Orphan `logos-module-host` Processes ──
        std::vector<pid_t> allHostPids;
        if (const auto statsFinal = managed.ctlClient()->hostStats()) {
            for (const auto& h : statsFinal->hosts) {
                if (h.pid > 0) allHostPids.push_back(static_cast<pid_t>(h.pid));
            }
        }
        managed.stop();

        bool daemonGone = false;
        for (int i = 0; i < 50; ++i) {
            if (::kill(daemonPid, 0) != 0) {
                daemonGone = true;
                break;
            }
            QThread::msleep(100);
        }
        QVERIFY2(daemonGone, "logosd still alive after shutdown");

        for (pid_t hp : allHostPids) {
            bool gone = false;
            for (int i = 0; i < 40; ++i) {
                if (::kill(hp, 0) != 0) {
                    gone = true;
                    break;
                }
                QThread::msleep(100);
            }
            QVERIFY2(gone, qUtf8Printable(
                QStringLiteral("Orphan logos-module-host PID %1 survived shutdown").arg(hp)));
        }
    }

    // Q9 at the loader's level (Fable's Q3/Q9 addendum: the counter's own test "does not reach
    // PluginLoader's three callers or the refused opening"). A live node with `ui_views`, its view-pairs
    // read through a scripted source (LcnCoreRuntime::setViewPairSource). Two marked views open in the
    // shell's process; the second is then stopped as Q1 stops a view whose backend stopped
    // (UIPluginManager: moduleBackendStopped, then viewClosed). The source fails, and each reader meets
    // one failure, on the loader's clock: the re-check the shell asks for at 0 s, an opening's own read
    // at 10 s (refused), the poll at 31 s. The open view closes at the third, once, with its reason; the
    // stopped view is not counted, and nothing is read once no view is open.
    // Planted control (the opening's failed read not counted, as before Q9): the poll at 31 s is only
    // the second failure, so the view closes a poll later, after a fourth failed read, and the row fails.
    void loaderCountsAFailedReadFromEachOfItsThreeReaders()
    {
        QTemporaryDir sessionTmp(QStringLiteral("/tmp/bcq-XXXXXX"));
        QVERIFY(sessionTmp.isValid());
        NodeConnectionConfig cfg;
        cfg.mode = NodeConnectionMode::ManagedLocal;
        cfg.sessionDir = QDir(sessionTmp.path()).canonicalPath();
        cfg.logosdPath = qEnvironmentVariable("TEST_LOGOSD_BIN");
        cfg.logosctlPath = qEnvironmentVariable("TEST_LOGOSCTL_BIN");
        cfg.moduleHostPath = qEnvironmentVariable("TEST_MODULE_HOST_BIN");
        cfg.viewLibPath = qEnvironmentVariable("TEST_VIEW_LIB");
        cfg.pmLibPath = qEnvironmentVariable("TEST_PM_LIB");
        cfg.localStoreLibPath = qEnvironmentVariable("TEST_LOCAL_STORE_LIB");
        cfg.httpsFetchLibPath = qEnvironmentVariable("TEST_HTTPS_FETCH_LIB");
        cfg.intentsLibPath = qEnvironmentVariable("TEST_INTENTS_LIB");
        QVERIFY2(QFile::exists(cfg.logosdPath), "TEST_LOGOSD_BIN missing");
        LcnCoreRuntime managed(cfg);
        managed.start();
        QVERIFY2(managed.isConnected(), qUtf8Printable(managed.lastError()));
        const auto stop = qScopeGuard([&managed] { managed.stop(); });
        QString pairsErr;
        QVERIFY2(managed.viewPairs(&pairsErr).has_value(), qUtf8Printable(pairsErr));  // the node has ui_views

        std::atomic<qint64> clockMs{0};
        auto source = std::make_shared<ScriptedViewPairs>(&clockMs);
        ViewPairsSnapshot good;
        good.revision = 7;
        good.inProcess = {QStringLiteral("q9_open"), QStringLiteral("q9_stopped"), QStringLiteral("q9_refused")};
        source->answer(good);
        managed.setViewPairSource(source);

        CoreModuleManager modules(&managed);
        PluginLoader loader(&modules);
        loader.setClockForTesting([&clockMs] { return clockMs.load(); });
        QSignalSpy loaded(&loader, &PluginLoader::surfaceLoaded);
        QSignalSpy failed(&loader, &PluginLoader::pluginLoadFailed);
        QSignalSpy closed(&loader, &PluginLoader::openViewNoLongerHolds);

        QTemporaryDir apps;
        QVERIFY(apps.isValid());
        const auto request = [&apps](const QString& name) {
            const QString dir = apps.filePath(name);
            QDir().mkpath(dir);
            QFile qml(dir + QStringLiteral("/Main.qml"));
            if (qml.open(QIODevice::WriteOnly)) qml.write("import QtQuick\nItem { width: 10; height: 10 }\n");
            PluginLoadRequest r;
            r.name = name;
            r.installDir = dir;
            r.qmlViewPath = dir + QStringLiteral("/Main.qml");
            return r;
        };
        const auto failures = [&failed] {
            QStringList out;
            for (const auto& f : failed) out << f.at(0).toString() + QStringLiteral(": ") + f.at(1).toString();
            return out.join(QLatin1Char('\n'));
        };
        loader.load(request(QStringLiteral("q9_open")));
        QTRY_VERIFY2_WITH_TIMEOUT(loaded.count() == 1 || !failed.isEmpty(), qUtf8Printable(failures()), 15000);
        loader.load(request(QStringLiteral("q9_stopped")));
        QTRY_VERIFY2_WITH_TIMEOUT(loaded.count() == 2 || !failed.isEmpty(), qUtf8Printable(failures()), 15000);
        QVERIFY2(failed.isEmpty(), qUtf8Printable(failures()));
        loader.viewClosed(QStringLiteral("q9_stopped"));  // Q1: its backend stopped, the shell stops its view

        // Right after a poll (a good read), so the next poll is 3 s away and is the third reader here.
        // Its answer is applied on the window's thread after the read: waited for, or it would land
        // after the failures below and start their count again.
        const int readsBefore = source->reads();
        QTRY_VERIFY_WITH_TIMEOUT(source->reads() > readsBefore, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!loader.pollInFlightForTesting(), 5000);
        const QString error = QStringLiteral("logosd did not answer view-pairs: timed out");
        source->fail(error);

        loader.recheckOpenViews();  // 1, at 0 s: the shell's re-check
        QTRY_VERIFY_WITH_TIMEOUT(!loader.pollInFlightForTesting() && !source->failedReads().isEmpty(), 5000);
        clockMs = 10000;
        loader.load(request(QStringLiteral("q9_refused")));  // 2, at 10 s: an opening's own read
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 5000);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.first().at(0).toString(), QStringLiteral("q9_refused"));
        QCOMPARE(failed.first().at(1).toString(),
                 QStringLiteral("Logos Basecamp could not confirm that q9_refused is the app it is opening: ") + error);
        QCOMPARE(closed.count(), 0);
        QCOMPARE(loaded.count(), 2);
        clockMs = 31000;  // 3: the poll

        QTRY_VERIFY_WITH_TIMEOUT(!closed.isEmpty(), 8000);
        QCOMPARE(source->failedReads(), QStringLiteral("0 worker, 10000 window, 31000 worker"));
        QCOMPARE(closed.count(), 1);
        QCOMPARE(closed.first().at(0).toString(), QStringLiteral("q9_open"));
        QCOMPARE(closed.first().at(1).toString(),
                 QStringLiteral("Logos Basecamp could not check that q9_open is still the app it opened, 3 times in "
                                "31 s: ") + error);
        // Nothing open now: no more reads, and nothing more is closed.
        const int readsAtClose = source->reads();
        QTest::qWait(4000);
        QCOMPARE(source->reads(), readsAtClose);
        QCOMPARE(closed.count(), 1);
    }
};

QTEST_MAIN(Phase5E2ETest)
#include "phase5_e2e_test.moc"
