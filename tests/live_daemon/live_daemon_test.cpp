#include "lcn/LcnCoreRuntime.h"
#include "lcn/ShortSocketDir.h"
#include "views/InProcessQmlSurface.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <signal.h>
#include <vector>

using namespace logos::lcn;

class LiveDaemonTest : public QObject {
    Q_OBJECT
private slots:
    void managedSpawnExternalAttachAndCleanShutdown()
    {
        const QString logosdPath = qEnvironmentVariable("TEST_LOGOSD_BIN");
        const QString logosctlPath = qEnvironmentVariable("TEST_LOGOSCTL_BIN");
        const QString moduleHostPath = qEnvironmentVariable("TEST_MODULE_HOST_BIN");
        const QString viewLib = qEnvironmentVariable("TEST_VIEW_LIB");
        const QString pmLib = qEnvironmentVariable("TEST_PM_LIB");
        const QString localStoreLib = qEnvironmentVariable("TEST_LOCAL_STORE_LIB");
        const QString httpsFetchLib = qEnvironmentVariable("TEST_HTTPS_FETCH_LIB");
        const QString intentsLib = qEnvironmentVariable("TEST_INTENTS_LIB");

        QVERIFY2(!logosdPath.isEmpty() && QFile::exists(logosdPath), "TEST_LOGOSD_BIN missing");
        QVERIFY2(!moduleHostPath.isEmpty() && QFile::exists(moduleHostPath), "TEST_MODULE_HOST_BIN missing");
        QVERIFY2(!viewLib.isEmpty() && QFile::exists(viewLib), "TEST_VIEW_LIB missing");
        QVERIFY2(!pmLib.isEmpty() && QFile::exists(pmLib), "TEST_PM_LIB missing");
        QVERIFY2(!localStoreLib.isEmpty() && QFile::exists(localStoreLib), "TEST_LOCAL_STORE_LIB missing");

        // Basecamp's data directory, short enough that the node's session is `<data>/node`.
        QTemporaryDir sessionTmp(QStringLiteral("/tmp/bcd-XXXXXX"));
        QVERIFY(sessionTmp.isValid());
        const QString dataDir = QDir(sessionTmp.path()).canonicalPath();

        // The user's own files in the data directory, which managed mode must never touch.
        auto writeFile = [](const QString& path, const QByteArray& bytes) {
            QDir().mkpath(QFileInfo(path).path());
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        const QStringList userFiles{
            dataDir + QStringLiteral("/plugins/demo_ui/manifest.cbor"),
            dataDir + QStringLiteral("/modules/demo/libdemo.so"),
            dataDir + QStringLiteral("/logs/basecamp.log"),
            dataDir + QStringLiteral("/keyring.dat"),
        };
        for (const QString& f : userFiles) QVERIFY(writeFile(f, "user data"));

        NodeConnectionConfig cfg;
        cfg.mode = NodeConnectionMode::ManagedLocal;
        cfg.sessionDir = dataDir;
        cfg.logosdPath = logosdPath;
        cfg.logosctlPath = logosctlPath;
        cfg.moduleHostPath = moduleHostPath;
        cfg.viewLibPath = viewLib;
        cfg.pmLibPath = pmLib;
        cfg.localStoreLibPath = localStoreLib;
        cfg.httpsFetchLibPath = httpsFetchLib;
        cfg.intentsLibPath = intentsLib;

        // A node directory that holds files but no runtime state is refused, and nothing is deleted
        // (it used to be removed recursively, with the user's directory when that was the session).
        const QString nodeDir = dataDir + QStringLiteral("/node");
        const QString stray = nodeDir + QStringLiteral("/stray.txt");
        QVERIFY(writeFile(stray, "not a session"));
        {
            LcnCoreRuntime refused(cfg);
            refused.start();
            QVERIFY(!refused.isConnected());
            QVERIFY2(refused.lastError().contains(QStringLiteral("does not delete it")),
                     qUtf8Printable(refused.lastError()));
        }
        QVERIFY(QFile::exists(stray));
        for (const QString& f : userFiles) QVERIFY2(QFile::exists(f), qUtf8Printable(f));
        // The user's decision, made by the test as the message says: move the directory aside.
        // (Emptying it in place would leave a directory that is not owner-only, which
        // `logosctl init` refuses.)
        const QString aside = dataDir + QStringLiteral("/node.aside");
        QVERIFY(QDir().rename(nodeDir, aside));

        LcnCoreRuntime managed(cfg);
        managed.start();
        QVERIFY2(managed.isConnected(), qUtf8Printable(managed.lastError()));

        // The session is a directory of its own, the user's files are untouched, and its sockets fit
        // ([G58]).
        QCOMPARE(managed.activeSessionDir(), nodeDir);
        QVERIFY(sessionDirFitsSockets(managed.activeSessionDir()));
        for (const QString& f : userFiles) QVERIFY2(QFile::exists(f), qUtf8Printable(f));
        QVERIFY(QFile::exists(aside + QStringLiteral("/stray.txt")));

        // Development trust is off unless selected: the node is production (BCP l.403-404, D27).
        QVERIFY(!managed.isNonProduction());
        QCOMPARE(managed.nodeStatus().value(QStringLiteral("deployment")).toString(),
                 QStringLiteral("production"));

        // 1. daemon-info
        const auto info = managed.daemonInfo();
        QVERIFY(info.has_value());
        QVERIFY(!info->runtime_instance_id.empty());

        // 2. list_modules + host-stats (wait briefly for orchestrator to bring up package_manager).
        //    [G967 on] The shell's view instance basecamp_shell starts with the node (ui_views.auto_start).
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
        qInfo() << "Live logosd loaded modules:" << loaded;
        QVERIFY(loaded.contains(QStringLiteral("basecamp_shell")));
        QVERIFY(!loaded.contains(QStringLiteral("basecamp_bridge")));
        QVERIFY(loaded.contains(QStringLiteral("package_manager")) ||
                loaded.contains(QStringLiteral("logos_package_manager")));

        std::string statsErr;
        const auto stats = managed.ctlClient()->hostStats(&statsErr);
        QVERIFY2(stats.has_value(), statsErr.c_str());
        QVERIFY(stats->daemon_pid > 0);
        const pid_t daemonPid = static_cast<pid_t>(stats->daemon_pid);
        std::vector<pid_t> hostPids;
        for (const auto& h : stats->hosts) {
            if (h.pid > 0) hostPids.push_back(static_cast<pid_t>(h.pid));
        }
        qInfo() << "Live logosd pid:" << daemonPid << "host count:" << hostPids.size();

        // 3. The shell's one connection to basecamp_shell: its targets are the Package Manager's
        //    reader (and the intents presenter only when ui_views names it); the PM's lists come
        //    through it (pm_input.readers' default).
        const QVariantMap status = managed.nodeStatus();
        QVERIFY2(QFileInfo(status.value(QStringLiteral("shellSocket")).toString()).exists(),
                 qUtf8Printable(status.value(QStringLiteral("shellSocket")).toString()));
        QString shellErr;
        QVERIFY2(managed.shellClient()->ensureConnected(10000, &shellErr), qUtf8Printable(shellErr));
        QCOMPARE(managed.shellClient()->targetNames(), QStringList({QStringLiteral("package_manager")}));
        QVERIFY(!managed.shellHasTarget(QStringLiteral("intents")));
        QString pmErr;
        const QVariantList installedPkgs = managed.listInstalledPackages(&pmErr);
        QVERIFY2(pmErr.isEmpty(), qUtf8Printable(pmErr));
        qInfo() << "Installed packages count:" << installedPkgs.size();

        // 3b. [P2-C1]: Live CA `listGrants` (through lcn_call, which logosd starts on first use:
        //     DAEMON.md §7a), RC `getPermissionSettings`, and `updatePermissionSettings`
        //     verifying canonical `module_instance_address` (`runtime_instance_id` + `module_instance_id`),
        //     CA `inspect` rule, and `[O3]` operator rule against real `logosd`!
        QString grantsErr;
        const QVariantList grants = managed.listGrants(QString(), &grantsErr);
        QVERIFY2(grantsErr.isEmpty(), qUtf8Printable(grantsErr));
        qInfo() << "Live CA grants count:" << grants.size();
        // basecamp_shell holds no issued grant: its access is logosd's policy (rules S16 and S17,
        // G968), which `list_grants` does not list. That the listing answers at all is the inspect
        // rule and the list_grants allow rule Basecamp's config gives lcn_call.
        for (const QVariant& g : grants) {
            const QString text = QString::fromUtf8(QJsonDocument::fromVariant(g).toJson(QJsonDocument::Compact));
            QVERIFY2(!text.contains(QStringLiteral("basecamp_bridge")), qUtf8Printable(text));
        }

        // 3c. describe through lcn_call: the Module Inspector's view of a provider.
        QString descErr;
        const QVariantMap desc = managed.describeProvider(QStringLiteral("logos_package_manager"), &descErr);
        QVERIFY2(descErr.isEmpty(), qUtf8Printable(descErr));
        QVERIFY(!desc.value(QStringLiteral("methods")).toList().isEmpty());

        if (!intentsLib.isEmpty() && QFile::exists(intentsLib)) {
            QString permErr;
            const QVariantMap permState =
                managed.getPermissionSettings(QStringLiteral("intents"), &permErr);
            QVERIFY2(permErr.isEmpty(), qUtf8Printable(permErr));
            const QVariantMap stateMap = permState.value(QStringLiteral("state")).toMap();
            QVERIFY2(stateMap.contains(QStringLiteral("revision")),
                     "getPermissionSettings response missing state.revision");
            const quint64 rev0 = stateMap.value(QStringLiteral("revision")).toULongLong();

            QString updErr;
            const bool updated = managed.updatePermissionSettings(
                QStringLiteral("intents"), rev0, {}, &updErr);
            QVERIFY2(updated, qUtf8Printable(updErr));

            const QVariantMap permAfter =
                managed.getPermissionSettings(QStringLiteral("intents"), &permErr);
            QVERIFY2(permErr.isEmpty(), qUtf8Printable(permErr));
            const quint64 rev1 =
                permAfter.value(QStringLiteral("state")).toMap().value(QStringLiteral("revision")).toULongLong();
            QCOMPARE(rev1, rev0 + 1);
            qInfo() << "Live updatePermissionSettings advanced revision:" << rev0 << "->" << rev1;
        }

        // 4. External Attach mode (--session-dir) against the live running logosd!
        {
            NodeConnectionConfig extCfg;
            extCfg.mode = NodeConnectionMode::ExternalLocal;
            extCfg.sessionDir = managed.activeSessionDir();

            LcnCoreRuntime external(extCfg);
            external.start();
            QVERIFY2(external.isConnected(), qUtf8Printable(external.lastError()));
            QCOMPARE(external.nodeModeName(), QStringLiteral("external-local"));
            const auto extInfo = external.daemonInfo();
            QVERIFY(extInfo.has_value());
            QCOMPARE(extInfo->runtime_instance_id, info->runtime_instance_id);
            QVERIFY(external.loadedModules().contains(QStringLiteral("basecamp_shell")));
            // basecamp_shell serves one shell connection at a time: while the managed runtime holds
            // it, another is refused; once it lets go, the external one connects.
            QString extShellErr;
            QVERIFY(!external.shellClient()->ensureConnected(2000, &extShellErr));
            qInfo() << "Second shell connection refused:" << extShellErr;
            managed.shellClient()->disconnect();
            bool extConnected = false;
            for (int i = 0; i < 50 && !extConnected; ++i) {
                extConnected = external.shellClient()->ensureConnected(2000, &extShellErr);
                if (!extConnected) QThread::msleep(100);
            }
            QVERIFY2(extConnected, qUtf8Printable(extShellErr));
            QCOMPARE(external.shellClient()->targetNames(), QStringList({QStringLiteral("package_manager")}));
            external.stop();
        }

        // The managed runtime takes basecamp_shell back once the external one has let it go.
        {
            QString backErr;
            bool back = false;
            for (int i = 0; i < 50 && !back; ++i) {
                back = managed.shellClient()->ensureConnected(2000, &backErr);
                if (!back) QThread::msleep(100);
            }
            QVERIFY2(back, qUtf8Printable(backErr));
        }

        // Stopping external attach MUST NOT stop the managed daemon!
        QVERIFY(managed.ctlClient()->ping(2000));

        // 5. Clean shutdown: managed.stop() drains logosd and leaves ZERO orphan hosts!
        managed.stop();

        bool daemonGone = false;
        for (int i = 0; i < 40; ++i) {
            if (::kill(daemonPid, 0) != 0) {
                daemonGone = true;
                break;
            }
            QThread::msleep(100);
        }
        QVERIFY2(daemonGone, "Managed logosd process still alive after LcnCoreRuntime::stop()");

        for (pid_t hp : hostPids) {
            bool hostGone = false;
            for (int i = 0; i < 30; ++i) {
                if (::kill(hp, 0) != 0) {
                    hostGone = true;
                    break;
                }
                QThread::msleep(100);
            }
            QVERIFY2(hostGone, qUtf8Printable(QStringLiteral("Orphan logos-module-host PID %1 survived shutdown").arg(hp)));
        }
    }
};

QTEST_MAIN(LiveDaemonTest)
#include "live_daemon_test.moc"
