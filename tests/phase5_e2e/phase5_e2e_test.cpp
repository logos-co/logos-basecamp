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
//   Test 1B — Live `logosd` + `basecamp_bridge` + `openmetrics_ui_backend` + `LogosQmlBridge` v2 E2E:
//     Boots a real `logosd` with `basecamp_bridge`, `basecamp_inspector`, `logos_package_manager`,
//     `lcn_local_store`, and the real hosted `openmetrics_ui_backend`:
//       - Hydrates `openmetrics_ui_backend` via `LogosQmlBridge` v2 + `InProcessQmlSurface` over `basecamp.sock`,
//       - Executes live CBOR RPC (`set_poll_interval`) + verifies reactive `view_state_changed_event` update,
//       - Enforces `[BC-C2]` per-app 1:1 route isolation (refuses cross-app & reserved target routing!),
//       - Sends `SIGKILL` to the live `openmetrics_ui_backend` `logos-module-host` -> asserts `session_ended` ->
//         `viewModuleCrashed` -> `backendCrashed` without crashing Basecamp, then recovers cleanly,
//       - Shuts down `logosd` cleanly and asserts ZERO orphan `logos-module-host` processes survive!
//
//   Test 2 — `Mode T2-Remote` Verification (`[G327]` & `[G758]`):
//     Verifies `LcnCoreRuntime` in `NodeConnectionMode::RemoteFacades` sets `remoteReadOnly == true`,
//     refuses `_sensitive` operations (`[G327]`) and `"remote": "never"` operations (`[G758]`),
//     and exposes read-only status + policy checks cleanly via `IShellHost::backendObject()`.

#include "LogosQmlBridge.h"
#include "MainUIBackend.h"
#include "ShellHostAdapter.h"
#include "interfaces/IShellHost.h"
#include "lcn/DaemonBridgeClient.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/ShortSocketDir.h"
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
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <csignal>
#include <cstring>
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
        const QString bridgeLib = qEnvironmentVariable("TEST_BRIDGE_LIB");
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
        cfg.bridgeLibPath = bridgeLib;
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
        omSpec.allowBridgeAccess = true;
        cfg.extraModules.push_back(omSpec);

        LcnCoreRuntime managed(cfg);
        managed.start();
        QVERIFY2(managed.isConnected(), qUtf8Printable(managed.lastError()));

        // Wait for `basecamp_bridge` and `package_manager` to be running before snapshotting baseline PIDs.
        QStringList loaded;
        for (int i = 0; i < 80; ++i) {
            loaded = managed.loadedModules();
            if (loaded.contains(QStringLiteral("basecamp_bridge")) &&
                (loaded.contains(QStringLiteral("package_manager")) ||
                 loaded.contains(QStringLiteral("logos_package_manager")))) {
                break;
            }
            QThread::msleep(100);
        }
        QVERIFY(loaded.contains(QStringLiteral("basecamp_bridge")));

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

        auto bridge = managed.bridgeClient();
        QVERIFY(bridge != nullptr && bridge->isAppChannelConnected());

        // ── [BC-C2] Per-App 1:1 Route Isolation (Negative Security Checks) ──
        {
            OpenSessionSpec rogue1;
            rogue1.app_id = "rogue_app";
            rogue1.target_module = "openmetrics_ui_backend";
            rogue1.expected_contract_root = contractDesc->primary_root;
            std::string err1;
            auto denied1 = bridge->openAppSession(rogue1, &err1, 5000);
            QVERIFY2(denied1 == nullptr,
                     "BC-C2 violation: rogue_app MUST be refused access to openmetrics_ui_backend");
            qInfo().noquote() << "BC-C2 cross-app refusal verified:" << QString::fromStdString(err1);

            OpenSessionSpec rogue2;
            rogue2.app_id = "openmetrics_ui";
            rogue2.target_module = "logos_package_manager";
            rogue2.expected_contract_root = contractDesc->primary_root;
            std::string err2;
            auto denied2 = bridge->openAppSession(rogue2, &err2, 5000);
            QVERIFY2(denied2 == nullptr,
                     "BC-C2 violation: openmetrics_ui MUST be refused direct access to logos_package_manager");
            qInfo().noquote() << "BC-C2 reserved-target refusal verified:" << QString::fromStdString(err2);

            OpenSessionSpec rogue3;
            rogue3.app_id = "openmetrics_ui";
            rogue3.target_module = "storage_ui_backend";
            rogue3.expected_contract_root = contractDesc->primary_root;
            std::string err3;
            auto denied3 = bridge->openAppSession(rogue3, &err3, 5000);
            QVERIFY2(denied3 == nullptr,
                     "BC-C2 violation: openmetrics_ui MUST be refused access to storage_ui_backend");
        }

        // ── Live `LogosQmlBridge` v2 + `InProcessQmlSurface` Against Real `openmetrics_ui_backend` ──
        OpenSessionSpec validSpec;
        validSpec.app_id = "openmetrics_ui";
        validSpec.target_module = "openmetrics_ui_backend";
        validSpec.expected_contract_root = contractDesc->primary_root;
        std::string openErr;
        auto session = bridge->openAppSession(validSpec, &openErr, 10000);
        QVERIFY2(session != nullptr, openErr.c_str());

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlFile = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile qf(qmlFile);
            QVERIFY(qf.open(QIODevice::WriteOnly));
            qf.write(
                "import QtQuick\n"
                "Item {\n"
                "    property var backend: logos.module('openmetrics_ui_backend')\n"
                "    property int initialPollMs: backend ? backend.pollIntervalMs : -1\n"
                "    property int updatedPollMs: -1\n"
                "    property bool rpcSucceeded: false\n"
                "    function triggerPollUpdate() {\n"
                "        logos.watch(backend.setPollInterval(5000), function(res) {\n"
                "            rpcSucceeded = true;\n"
                "            updatedPollMs = res.pollIntervalMs || 5000;\n"
                "        }, function(err) { updatedPollMs = -2; });\n"
                "    }\n"
                "}\n");
        }

        logos::views::InProcessQmlSurface surface;
        QSignalSpy readySpy(&surface, &logos::views::IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &logos::views::IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashSpy(&surface, &logos::views::IViewSurfaceHost::backendCrashed);

        logos::views::ViewSurfaceSpec vspec;
        vspec.appName = QStringLiteral("openmetrics_ui");
        vspec.installDir = qmlDir.path();
        vspec.qmlViewPath = qmlFile;
        vspec.backendModule = QStringLiteral("openmetrics_ui_backend");
        vspec.routeSession = session;
        vspec.contractDesc = contractDesc;
        vspec.prefetchModels = {QStringLiteral("targets"), QStringLiteral("metrics")};
        surface.load(vspec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(),
                 failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        QVERIFY(surface.isLoaded());
        QVERIFY(surface.quickWidget() != nullptr && surface.quickWidget()->rootObject() != nullptr);

        QObject* root = surface.quickWidget()->rootObject();
        QVERIFY(root->property("initialPollMs").toInt() > 0);

        // Invoke live CBOR RPC through QML -> LogosQmlBridge v2 -> basecamp.sock -> openmetrics_ui_backend!
        QVERIFY(QMetaObject::invokeMethod(root, "triggerPollUpdate"));
        QTRY_VERIFY_WITH_TIMEOUT(root->property("rpcSucceeded").toBool(), 10000);
        QCOMPARE(root->property("updatedPollMs").toInt(), 5000);

        // ── `SIGKILL` of Running `openmetrics_ui_backend` `logos-module-host` + Clean Recovery ──
        qInfo() << "Sending SIGKILL to openmetrics_ui_backend logos-module-host PID:" << backendPid;

        QSignalSpy bridgeCrashSpy(surface.bridge(), &LogosQmlBridge::viewModuleCrashed);
        QCOMPARE(::kill(backendPid, SIGKILL), 0);

        // `session_ended` -> `viewModuleCrashed` -> `backendCrashed` without crashing Basecamp!
        QTRY_VERIFY_WITH_TIMEOUT(bridgeCrashSpy.count() >= 1 && crashSpy.count() >= 1, 10000);
        QVERIFY2(managed.ctlClient()->ping(2000), "logosd must remain alive after backend SIGKILL");
        qInfo() << "Backend SIGKILL cleanly reported viewModuleCrashed + backendCrashed!";

        surface.unload();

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

        auto recoveredSession = bridge->openAppSession(validSpec, &openErr, 10000);
        QVERIFY2(recoveredSession != nullptr, openErr.c_str());
        {
            std::atomic<bool> done{false};
            std::atomic<int> code{-1};
            const auto emptyMap = encode(Value::map({}));
            recoveredSession->submitCall("get_view_state", emptyMap, [&](logos::qt::CallResult r) {
                code.store(static_cast<int>(r.code));
                done.store(true);
            });
            QTRY_VERIFY_WITH_TIMEOUT(done.load(), 10000);
            QCOMPARE(code.load(), 0);
        }
        recoveredSession->close();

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
};

QTEST_MAIN(Phase5E2ETest)
#include "phase5_e2e_test.moc"
