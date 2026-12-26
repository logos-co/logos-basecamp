#include "DefaultApps.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/ShortSocketDir.h"
#include "lcn/ViewConnection.h"
#include "lcn/ViewPairs.h"
#include "views/InProcessQmlSurface.h"
#include "views/ShellViewHost.h"

#include <logos/qt/contract_desc.hpp>
#include <logos/qt/ui_view_client.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <chrono>
#include <future>
#include <optional>
#include <signal.h>
#include <span>
#include <vector>

using namespace logos::lcn;
namespace uv = logos::qt::uiview;

namespace {

NodeConnectionConfig managedConfig(const QString& dataDir) {
    NodeConnectionConfig cfg;
    cfg.mode = NodeConnectionMode::ManagedLocal;
    cfg.sessionDir = dataDir;
    cfg.logosdPath = qEnvironmentVariable("TEST_LOGOSD_BIN");
    cfg.logosctlPath = qEnvironmentVariable("TEST_LOGOSCTL_BIN");
    cfg.moduleHostPath = qEnvironmentVariable("TEST_MODULE_HOST_BIN");
    cfg.viewLibPath = qEnvironmentVariable("TEST_VIEW_LIB");
    cfg.pmLibPath = qEnvironmentVariable("TEST_PM_LIB");
    cfg.localStoreLibPath = qEnvironmentVariable("TEST_LOCAL_STORE_LIB");
    cfg.httpsFetchLibPath = qEnvironmentVariable("TEST_HTTPS_FETCH_LIB");
    cfg.intentsLibPath = qEnvironmentVariable("TEST_INTENTS_LIB");
    cfg.intentsConfigDeclPath = qEnvironmentVariable("TEST_INTENTS_CONFIG_DECL");
    cfg.intentsDescriptionPath = qEnvironmentVariable("TEST_INTENTS_LCNBD");
    cfg.intentsRootPath = qEnvironmentVariable("TEST_INTENTS_ROOT");
    return cfg;
}

// One `logosctl --json` run against the session, as an operator runs it.
struct Ctl {
    int code = -1;
    QJsonObject json;
    QString raw;
};

Ctl runCtl(const QString& sessionDir, const QStringList& args, int timeoutMs = 120000) {
    QProcess p;
    p.setProgram(qEnvironmentVariable("TEST_LOGOSCTL_BIN"));
    p.setArguments(QStringList{QStringLiteral("--session-dir"), sessionDir, QStringLiteral("--json")} + args);
    p.start();
    Ctl r;
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
        r.raw = QStringLiteral("logosctl %1: no answer in %2 ms").arg(args.join(QLatin1Char(' '))).arg(timeoutMs);
        return r;
    }
    const QByteArray out = p.readAllStandardOutput();
    r.code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    r.json = QJsonDocument::fromJson(out).object();
    r.raw = QStringLiteral("logosctl %1 (exit %2): %3 %4")
                .arg(args.join(QLatin1Char(' ')))
                .arg(r.code)
                .arg(QString::fromUtf8(out), QString::fromUtf8(p.readAllStandardError()));
    return r;
}

bool ctlOk(const Ctl& r) {
    return r.code == 0 && r.json.value(QStringLiteral("status")).toString() == QLatin1String("ok");
}

QString stateOf(const QString& sessionDir, const QString& instance) {
    const Ctl r = runCtl(sessionDir, {QStringLiteral("module"), QStringLiteral("ls")});
    for (const QJsonValue& m : r.json.value(QStringLiteral("result")).toObject().value(QStringLiteral("modules")).toArray()) {
        if (m.toObject().value(QStringLiteral("instance")).toString() == instance)
            return m.toObject().value(QStringLiteral("state")).toString();
    }
    return {};
}

// The instance's record as `logosctl module ls` gives it, for a failure's message.
QString recordOf(const QString& sessionDir, const QString& instance) {
    const Ctl r = runCtl(sessionDir, {QStringLiteral("module"), QStringLiteral("ls")});
    for (const QJsonValue& m : r.json.value(QStringLiteral("result")).toObject().value(QStringLiteral("modules")).toArray()) {
        if (m.toObject().value(QStringLiteral("instance")).toString() == instance)
            return QString::fromUtf8(QJsonDocument(m.toObject()).toJson(QJsonDocument::Compact));
    }
    return QStringLiteral("(no record)");
}

// The shell's own invoke_intent through basecamp_shell's intents target.
QVariantMap invokeAsShell(LcnCoreRuntime& rt, const QString& intent, QString* err) {
    err->clear();
    return rt.callShellTarget(QLatin1String(logos::lcn::kShellTargetIntents), QStringLiteral("invoke_intent"),
                              {{QStringLiteral("intent"), intent}}, err);
}

// The module's own refusal code in an answer ({failure: {code, detail}}), empty when none.
QString failureCode(const QVariantMap& answer) {
    return answer.value(QStringLiteral("failure")).toMap().value(QStringLiteral("code")).toString();
}

bool reaches(const QString& sessionDir, const QString& instance, const QString& state, int timeoutMs = 60000) {
    for (int waited = 0; waited < timeoutMs; waited += 200) {
        if (stateOf(sessionDir, instance) == state) return true;
        QThread::msleep(200);
    }
    return false;
}

// The app's contract root, from its `.lcnbd` as Basecamp's PluginLoader reads it.
QByteArray rootOf(const QString& lcnbdPath) {
    QFile f(lcnbdPath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray raw = f.readAll();
    const std::vector<std::uint8_t> bytes(raw.begin(), raw.end());
    auto parsed = logos::qt::ContractDescription::parse_lcnbd(bytes);
    if (!parsed) return {};
    const auto& r = (*parsed)->primary_root;
    return QByteArray(reinterpret_cast<const char*>(r.data()), static_cast<qsizetype>(r.size()));
}

// The view host's side: the greeted view connection Basecamp hands a view host, resumed here. The
// instance may still be ending an earlier one: greetedViewFd itself retries the relay's NOT_READY.
std::shared_ptr<uv::Connection> viewHostConnection(ViewConnection& view, const QByteArray& root, QString* errorOut) {
    const int fd = view.greetedViewFd(root, ViewConnection::kRoleFreeMs, errorOut);
    if (fd < 0) return nullptr;
    auto conn = uv::Connection::adopt(fd, /*verifyPeer=*/true);
    std::string err;
    if (!conn->resumeGreeted(uv::Role::View, &err)) {
        if (errorOut) *errorOut = QString::fromStdString(err);
        return nullptr;
    }
    return conn;
}

logos::qt::CallResult callOn(uv::Connection& conn, std::optional<std::uint8_t> target, const char* method) {
    auto done = std::make_shared<std::promise<logos::qt::CallResult>>();
    auto answer = done->get_future();
    static const std::vector<std::uint8_t> kEmptyMap{0xa0};
    conn.submitCall(target, method, kEmptyMap, [done](logos::qt::CallResult r) { done->set_value(r); }, {}, 15000);
    if (answer.wait_for(std::chrono::seconds(20)) != std::future_status::ready) {
        logos::qt::CallResult none;
        none.code = 0xff;
        none.message = "no answer in 20 s";
        return none;
    }
    return answer.get();
}

logos::qt::FileWriteResult writeOn(uv::Connection& conn, std::uint64_t fileId, const QByteArray& bytes) {
    auto done = std::make_shared<std::promise<logos::qt::FileWriteResult>>();
    auto answer = done->get_future();
    conn.writeFile(fileId,
                   std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                                 static_cast<std::size_t>(bytes.size())),
                   false, [done](logos::qt::FileWriteResult r) { done->set_value(std::move(r)); });
    if (answer.wait_for(std::chrono::seconds(20)) != std::future_status::ready) {
        logos::qt::FileWriteResult none;
        none.code = 0xff;
        none.message = "no answer in 20 s";
        return none;
    }
    return answer.get();
}

QByteArray fileBytes(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

logos::qt::FileReadResult readOn(uv::Connection& conn, std::uint64_t fileId, std::uint32_t length) {
    auto done = std::make_shared<std::promise<logos::qt::FileReadResult>>();
    auto answer = done->get_future();
    conn.readFile(fileId, 0, length, [done](logos::qt::FileReadResult r) { done->set_value(std::move(r)); });
    if (answer.wait_for(std::chrono::seconds(20)) != std::future_status::ready) {
        logos::qt::FileReadResult none;
        none.code = 0xff;
        none.message = "no answer in 20 s";
        return none;
    }
    return answer.get();
}

}  // namespace

class LiveDaemonTest : public QObject {
    Q_OBJECT
private slots:
    void managedSpawnExternalAttachAndCleanShutdown()
    {
        const QString logosdPath = qEnvironmentVariable("TEST_LOGOSD_BIN");
        const QString moduleHostPath = qEnvironmentVariable("TEST_MODULE_HOST_BIN");
        const QString viewLib = qEnvironmentVariable("TEST_VIEW_LIB");
        const QString pmLib = qEnvironmentVariable("TEST_PM_LIB");
        const QString localStoreLib = qEnvironmentVariable("TEST_LOCAL_STORE_LIB");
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

        const NodeConnectionConfig cfg = managedConfig(dataDir);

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
        // With intents_module's description staged, managed mode names the intents instance in
        // `ui_views.intents` (G985), so the shell has both targets; without it, the PM's only.
        QStringList targets = managed.shellClient()->targetNames();
        targets.sort();
        const bool intentsDescribed = !qEnvironmentVariable("TEST_INTENTS_LCNBD").isEmpty();
        QCOMPARE(targets, intentsDescribed
                              ? QStringList({QStringLiteral("intents"), QStringLiteral("package_manager")})
                              : QStringList({QStringLiteral("package_manager")}));
        QCOMPARE(managed.shellHasTarget(QStringLiteral("intents")), intentsDescribed);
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
        // G968), which `list_grants` does not list. That the listing answers at all is logosd's
        // rule S15 (G978) letting lcn_call ask, and the inspect rule Basecamp's config gives it.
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

            // With `ui_views.intents` naming it, logosd's S21 (G985) keeps intents_module's
            // configuration and permission settings offline: logosctl's change is refused and the
            // revision stays. Without it, the operator rule lets logosctl change them.
            QString updErr;
            const bool updated = managed.updatePermissionSettings(
                QStringLiteral("intents"), rev0, {}, &updErr);
            if (intentsDescribed) {
                QVERIFY2(!updated, "logosctl changed the intents presenter's permission settings (S21)");
                QVERIFY2(updErr.contains(QStringLiteral("not authorised")), qUtf8Printable(updErr));
            } else {
                QVERIFY2(updated, qUtf8Printable(updErr));
            }

            const QVariantMap permAfter =
                managed.getPermissionSettings(QStringLiteral("intents"), &permErr);
            QVERIFY2(permErr.isEmpty(), qUtf8Printable(permErr));
            const quint64 rev1 =
                permAfter.value(QStringLiteral("state")).toMap().value(QStringLiteral("revision")).toULongLong();
            QCOMPARE(rev1, intentsDescribed ? rev0 : rev0 + 1);
            qInfo() << "Live updatePermissionSettings revision:" << rev0 << "->" << rev1;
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
            QStringList extTargets = external.shellClient()->targetNames();
            extTargets.sort();
            QCOMPARE(extTargets, targets);  // the same basecamp_shell, the same targets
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

    // [G967 on; G980-G983] Two UI apps, each installed by package and paired by logosd with a view
    // instance of its own. A's view host reaches A's backend and nothing else (not B's backend, not
    // basecamp_shell's targets); a file goes to A's view by id, only A's view can read it, and the id
    // is dead once A's view connection ends. A view answering with another contract is refused, and
    // Basecamp's uninstall leaves the other app's pair alone. What this cannot show: that A's view
    // host process cannot open B's socket (confinement, Track B).
    // G984: Basecamp's built-in apps are configured pairs that its managed config states. logosd reports
    // them marked; Package Manager's view opens as PluginLoader opens it (backend, then view) and reaches
    // only its own backend; intents_module starts with its G985 settings; Basecamp does not uninstall a
    // built-in app; a restart keeps the pairs, and the view opens again.
    void builtInAppsAreConfiguredPairs()
    {
        const QStringList bundles = qEnvironmentVariable("TEST_BUILTIN_APPS").split(QLatin1Char(':'), Qt::SkipEmptyParts);
        QVERIFY2(!bundles.isEmpty(), "TEST_BUILTIN_APPS missing");
#ifdef Q_OS_MACOS
        const QString ext = QStringLiteral(".dylib");
#else
        const QString ext = QStringLiteral(".so");
#endif
        QTemporaryDir sessionTmp(QStringLiteral("/tmp/bct-XXXXXX"));
        QVERIFY(sessionTmp.isValid());
        const QString dataDir = QDir(sessionTmp.path()).canonicalPath();
        NodeConnectionConfig cfg = managedConfig(dataDir);
        for (const QString& app : logos::defaultapps::apps()) {
            const QString backend = logos::defaultapps::backendOf(app);
            std::optional<BuiltInAppSpec> spec;
            QString why;
            for (const QString& b : bundles) {
                spec = builtInAppFromBundle(
                    app, QDir(b).filePath(QStringLiteral("lib/logos-core/lib") + backend + ext),
                    QDir(b).filePath(QStringLiteral("plugins/") + app + QStringLiteral("/ui/") + backend + QStringLiteral(".lcnbd")),
                    &why);
                if (spec) break;
            }
            QVERIFY2(spec.has_value(), qUtf8Printable(why));
            cfg.builtInApps.push_back(*spec);
        }
        const QString node = dataDir + QStringLiteral("/node");
        const BuiltInAppSpec* pm = nullptr;
        for (const BuiltInAppSpec& s : cfg.builtInApps)
            if (s.app == QLatin1String("package_manager_ui")) pm = &s;
        QVERIFY(pm);
        const QByteArray pmRoot(reinterpret_cast<const char*>(pm->contractRoot.data()),
                                static_cast<qsizetype>(pm->contractRoot.size()));

        // The view's own method, by the wire name its contract description gives.
        QFile lcnbd(QDir(bundles.first()).filePath(QStringLiteral("plugins/package_manager_ui/ui/package_manager_ui_backend.lcnbd")));
        for (const QString& b : bundles) {
            if (lcnbd.exists()) break;
            lcnbd.setFileName(QDir(b).filePath(QStringLiteral("plugins/package_manager_ui/ui/package_manager_ui_backend.lcnbd")));
        }
        QVERIFY(lcnbd.open(QIODevice::ReadOnly));
        const QByteArray raw = lcnbd.readAll();
        auto parsed = logos::qt::ContractDescription::parse_lcnbd(std::vector<std::uint8_t>(raw.begin(), raw.end()));
        QVERIFY(parsed);
        const auto* viewState = (*parsed)->find_method("get_view_state");
        QVERIFY(viewState);
        const std::string viewStateMethod = viewState->bare;

        auto opensAndReachesOnlyItsBackend = [&](LcnCoreRuntime& rt) {
            QString err;
            const auto snapshot = rt.viewPairs(&err);
            QVERIFY2(snapshot.has_value(), qUtf8Printable(err));
            QCOMPARE(snapshot->pairs.size(), cfg.builtInApps.size());
            for (const BuiltInAppSpec& s : cfg.builtInApps) {
                const auto pair = rt.viewPairFor(s.app, &err);
                QVERIFY2(pair.has_value(), qUtf8Printable(err));
                QVERIFY(pair->configured);
                QVERIFY2(pair->available(), qUtf8Printable(pair->reason));
                QCOMPARE(pair->backend, s.backend);
                QCOMPARE(pair->view, QStringLiteral("basecamp_view_") + pair->pair);
            }
            // As PluginLoader opens it: the backend (a core dependency), then the view.
            QVERIFY2(rt.loadModule(pm->backend), qUtf8Printable(stateOf(node, pm->backend)));
            QVERIFY2(reaches(node, pm->backend, QStringLiteral("ready")), qUtf8Printable(stateOf(node, pm->backend)));
            const auto view = rt.openAppView(pm->app, &err);
            QVERIFY2(view, qUtf8Printable(err));
            auto conn = viewHostConnection(*view, pmRoot, &err);
            QVERIFY2(conn, qUtf8Printable(err));
            const auto own = callOn(*conn, std::nullopt, viewStateMethod.c_str());
            QVERIFY2(own.code == 0, own.message.c_str());
            const auto pmsMethod = callOn(*conn, std::nullopt, "list_installed_packages");  // the Package Manager's
            QVERIFY(pmsMethod.code != 0);
            QVERIFY2(QString::fromStdString(pmsMethod.message).contains(QStringLiteral("is not in")),
                     pmsMethod.message.c_str());
            const auto second = callOn(*conn, std::uint8_t{1}, viewStateMethod.c_str());
            QVERIFY2(second.code != 0, "a built-in view answered a second target");
            conn->close();
            rt.closeAppView(pm->app);
        };

        {
            LcnCoreRuntime managed(cfg);
            managed.start();
            QVERIFY2(managed.isConnected(), qUtf8Printable(managed.lastError()));
            opensAndReachesOnlyItsBackend(managed);
            if (QTest::currentTestFailed()) return;

            // G985: intents_module starts with the settings managed mode wrote (its declaration, the
            // presenter and both backends as requesters, the launch restriction).
            QVERIFY2(managed.loadModule(QStringLiteral("intents")), qUtf8Printable(stateOf(node, QStringLiteral("intents"))));
            QVERIFY2(reaches(node, QStringLiteral("intents"), QStringLiteral("ready")),
                     qUtf8Printable(stateOf(node, QStringLiteral("intents"))));

            // basecamp_shell's intents target (ui_views.intents, roots from the module's description):
            // the configured presenter claims through it; a method of the module outside the presenter's
            // is refused as a call (the grant's scope), not answered with the module's own `failure`.
            QVERIFY2(!qEnvironmentVariable("TEST_INTENTS_LCNBD").isEmpty() && !qEnvironmentVariable("TEST_INTENTS_ROOT").isEmpty(),
                     "TEST_INTENTS_LCNBD or TEST_INTENTS_ROOT missing");
            QVERIFY(managed.shellHasTarget(QLatin1String(kShellTargetIntents)));
            QString callErr;
            QVariantMap claimed;
            // A provider that answered ready may not be routable at once: how long it takes is
            // reported, and past 10 s it fails with the instance's record and the root asked for.
            QElapsedTimer claiming;
            claiming.start();
            QStringList errors;
            do {
                callErr.clear();
                // The shell provides basecamp.apps.open and uses it and a confirmation, for
                // Fable's condition 4 below.
                claimed = managed.callShellTarget(
                    QLatin1String(kShellTargetIntents), QStringLiteral("register_presenter"),
                    {{QStringLiteral("display_name"), QStringLiteral("Logos Basecamp")},
                     {QStringLiteral("reserved_prefix"), QStringLiteral("basecamp.")},
                     {QStringLiteral("provides"), QVariantList{QStringLiteral("basecamp.apps.open")}},
                     {QStringLiteral("uses"), QVariantList{QStringLiteral("basecamp.apps.open"),
                                                          QStringLiteral("basecamp.confirm_install")}}},
                    &callErr);
                if (callErr.isEmpty()) break;
                if (errors.isEmpty() || errors.last() != callErr) errors << callErr;
                QThread::msleep(250);
            } while (claiming.elapsed() < 10000);
            if (!errors.isEmpty())
                qWarning().noquote() << "register_presenter through basecamp_shell took" << claiming.elapsed()
                                     << "ms; refused first with:" << errors.join(QStringLiteral(" | "));
            QFile rootFile(qEnvironmentVariable("TEST_INTENTS_ROOT"));
            const QString rootText = rootFile.open(QIODevice::ReadOnly) ? QString::fromLatin1(rootFile.readAll().trimmed())
                                                                        : QStringLiteral("(unreadable)");
            QVERIFY2(callErr.isEmpty() && !claimed.value(QStringLiteral("secret")).toString().isEmpty(),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(claimed).toJson())
                                    + QStringLiteral(" root ") + rootText + QStringLiteral(" intents ")
                                    + recordOf(node, QStringLiteral("intents"))));
            const QVariantMap pending = managed.callShellTarget(
                QLatin1String(kShellTargetIntents), QStringLiteral("list_pending_intents"),
                {{QStringLiteral("secret"), claimed.value(QStringLiteral("secret"))}}, &callErr);
            QVERIFY2(callErr.isEmpty() && !pending.contains(QStringLiteral("failure")), qUtf8Printable(callErr));
            callErr.clear();
            const QVariantMap notThePresenters = managed.callShellTarget(
                QLatin1String(kShellTargetIntents), QStringLiteral("confirm_install"),
                {{QStringLiteral("package_name"), QStringLiteral("x")}}, &callErr);
            QVERIFY2(notThePresenters.isEmpty() && !callErr.isEmpty() && !callErr.contains(QStringLiteral("timed out")),
                     qUtf8Printable(callErr + QLatin1Char(' ') +
                                    QString::fromUtf8(QJsonDocument::fromVariant(notThePresenters).toJson())));
            qInfo() << "confirm_install from basecamp_shell:" << callErr;
            // Fable's condition 4, with requester_methods (G1032): the shell's own invoke_intent of
            // a declared intent is accepted, an undeclared one is not-declared, and a confirmation
            // is unauthorised (the presenter never asks one). Its outcome and its cancel go by
            // handle and receipt. The control, without the list, is the third run below.
            const QVariantMap accepted = invokeAsShell(managed, QStringLiteral("basecamp.apps.open"), &callErr);
            QVERIFY2(callErr.isEmpty() && !accepted.contains(QStringLiteral("failure"))
                         && !accepted.value(QStringLiteral("handle")).toString().isEmpty()
                         && !accepted.value(QStringLiteral("receipt")).toString().isEmpty(),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(accepted).toJson())));
            const QVariantMap byReceipt{{QStringLiteral("handle"), accepted.value(QStringLiteral("handle"))},
                                        {QStringLiteral("receipt"), accepted.value(QStringLiteral("receipt"))}};
            const QVariantMap waiting = managed.callShellTarget(QLatin1String(kShellTargetIntents),
                                                                QStringLiteral("get_intent_result"), byReceipt, &callErr);
            QVERIFY2(callErr.isEmpty() && waiting.value(QStringLiteral("state")).toString() == QLatin1String("pending"),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(waiting).toJson())));
            const QVariantMap cancelled = managed.callShellTarget(QLatin1String(kShellTargetIntents),
                                                                  QStringLiteral("cancel_intent"), byReceipt, &callErr);
            QVERIFY2(callErr.isEmpty() && cancelled.value(QStringLiteral("cancelled")).toBool(),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(cancelled).toJson())));
            // A request its requester cancelled is dropped, not kept as an outcome (intents_module's
            // cancel_intent): its handle is unknown afterwards, and a second cancel cancels nothing.
            const QVariantMap ended = managed.callShellTarget(QLatin1String(kShellTargetIntents),
                                                              QStringLiteral("get_intent_result"), byReceipt, &callErr);
            QVERIFY2(callErr.isEmpty() && failureCode(ended) == QLatin1String("unknown-handle"),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(ended).toJson())));
            const QVariantMap secondCancel = managed.callShellTarget(QLatin1String(kShellTargetIntents),
                                                              QStringLiteral("cancel_intent"), byReceipt, &callErr);
            QVERIFY2(callErr.isEmpty() && secondCancel.contains(QStringLiteral("cancelled"))
                         && !secondCancel.value(QStringLiteral("cancelled")).toBool(),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(secondCancel).toJson())));
            const QVariantMap undeclared = invokeAsShell(managed, QStringLiteral("basecamp.apps.search"), &callErr);
            QVERIFY2(callErr.isEmpty() && failureCode(undeclared) == QLatin1String("not-declared"),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(undeclared).toJson())));
            const QVariantMap confirmation = invokeAsShell(managed, QStringLiteral("basecamp.confirm_install"), &callErr);
            QVERIFY2(callErr.isEmpty() && failureCode(confirmation) == QLatin1String("unauthorised"),
                     qUtf8Printable(callErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(confirmation).toJson())));

            // Basecamp does not uninstall a built-in app; it changes with the bundle.
            QString err;
            QVERIFY(!managed.uninstallModuleCleanup(pm->backend, pm->backend, pm->app, {}, &err));
            QVERIFY2(err.contains(QStringLiteral("comes with Logos Basecamp")), qUtf8Printable(err));
            QVERIFY(managed.viewPairFor(pm->app).has_value());

            // A start logosd refuses keeps its message for the load-failed dialog; none before it.
            const QString absent = QStringLiteral("bc_live_no_such_module");
            QVERIFY(managed.lastStartError(absent).isEmpty());
            QVERIFY(!managed.loadModule(absent));
            QVERIFY2(!managed.lastStartError(absent).isEmpty(), "a refused start left no message");
            qInfo() << "logosd's refusal:" << managed.lastStartError(absent);
            QVERIFY(managed.lastStartError(pm->backend).isEmpty());
            QVERIFY(!managed.wasHeldBack(absent));

            // A rule of the person's holds an app back: each of the three starts says so, without a word to logosd.
            managed.setStartGuard([](const QString&, const QString&, const QString&, const QString&) {
                return std::optional(StartHeld{QStringLiteral("chess"), QStringLiteral("Not %1.")});
            });
            QVERIFY(!managed.loadModule(absent));
            QCOMPARE(managed.lastStartError(absent), QStringLiteral("Not chess."));
            QVERIFY(managed.wasHeldBack(absent));
            QVERIFY(!managed.recoverModule(absent, &err));
            QCOMPARE(err, QStringLiteral("Not chess."));
            QVERIFY(!managed.openAppView(pm->app, &err));
            QVERIFY2(err.contains(QStringLiteral("Not chess.")), qUtf8Printable(err));
            managed.setStartGuard({});
            QVERIFY(!managed.loadModule(absent));
            QVERIFY(!managed.wasHeldBack(absent));
            managed.stop();
        }

        // A restart: Basecamp's start sweep stops what views were left; the pairs stay, and the view
        // opens again.
        LcnCoreRuntime again(cfg);
        for (int i = 0; i < 100 && !again.isConnected(); ++i) {  // until the stopped logosd let go
            again.start();
            if (!again.isConnected()) QThread::msleep(100);
        }
        QVERIFY2(again.isConnected(), qUtf8Printable(again.lastError()));
        opensAndReachesOnlyItsBackend(again);
        again.stop();

        // The control for condition 4: a node whose settings give the shell no requester_methods.
        // The presenter still claims; the shell's own invoke_intent is refused by the Capability
        // Authority as a call (no answer of the module's), whatever the intent.
        QTemporaryDir controlTmp(QStringLiteral("/tmp/bct-XXXXXX"));
        QVERIFY(controlTmp.isValid());
        const QString controlDir = QDir(controlTmp.path()).canonicalPath();
        NodeConnectionConfig withoutRequests = cfg;
        withoutRequests.sessionDir = controlDir;
        withoutRequests.shellIntentRequests = false;
        LcnCoreRuntime control(withoutRequests);
        control.start();
        QVERIFY2(control.isConnected(), qUtf8Printable(control.lastError()));
        const QString controlNode = controlDir + QStringLiteral("/node");
        QVERIFY2(control.loadModule(QStringLiteral("intents")), qUtf8Printable(stateOf(controlNode, QStringLiteral("intents"))));
        QVERIFY(reaches(controlNode, QStringLiteral("intents"), QStringLiteral("ready")));
        QString controlErr;
        QVariantMap controlClaim;
        for (int i = 0; i < 40; ++i) {
            controlClaim = control.callShellTarget(
                QLatin1String(kShellTargetIntents), QStringLiteral("register_presenter"),
                {{QStringLiteral("display_name"), QStringLiteral("Logos Basecamp")},
                 {QStringLiteral("reserved_prefix"), QStringLiteral("basecamp.")},
                 {QStringLiteral("provides"), QVariantList{QStringLiteral("basecamp.apps.open")}},
                 {QStringLiteral("uses"), QVariantList{QStringLiteral("basecamp.apps.open")}}},
                &controlErr);
            if (controlErr.isEmpty()) break;
            QThread::msleep(250);
        }
        QVERIFY2(controlErr.isEmpty() && !controlClaim.value(QStringLiteral("secret")).toString().isEmpty(),
                 qUtf8Printable(controlErr));
        const QVariantMap refused = invokeAsShell(control, QStringLiteral("basecamp.apps.open"), &controlErr);
        QVERIFY2(refused.isEmpty() && !controlErr.isEmpty() && !controlErr.contains(QStringLiteral("timed out")),
                 qUtf8Printable(controlErr + QLatin1Char(' ') + QString::fromUtf8(QJsonDocument::fromVariant(refused).toJson())));
        qInfo() << "invoke_intent from basecamp_shell without requester_methods:" << controlErr;
        control.stop();
    }

    void twoAppsStaySeparate()
    {
        const QString objectsDir = qEnvironmentVariable("TEST_APPS_OBJECTS");
        const QString catalogHex = qEnvironmentVariable("TEST_APPS_CATALOG_HEX");
        const QString kid = qEnvironmentVariable("TEST_APPS_SIGNER_KID");
        const QString pub = qEnvironmentVariable("TEST_APPS_SIGNER_PUB");
        struct App {
            QString name, version, module, lcnbd;
            QByteArray root;
            QString instance;
        };
        App a{qEnvironmentVariable("TEST_APP_A"), qEnvironmentVariable("TEST_APP_A_VERSION"),
              qEnvironmentVariable("TEST_APP_A_MODULE"), qEnvironmentVariable("TEST_APP_A_LCNBD"), {}, {}};
        App b{qEnvironmentVariable("TEST_APP_B"), qEnvironmentVariable("TEST_APP_B_VERSION"),
              qEnvironmentVariable("TEST_APP_B_MODULE"), qEnvironmentVariable("TEST_APP_B_LCNBD"), {}, {}};
        QVERIFY2(!objectsDir.isEmpty() && QDir(objectsDir).exists(), "TEST_APPS_OBJECTS missing");
        QCOMPARE(catalogHex.size(), 64);
        QVERIFY2(!kid.isEmpty() && !pub.isEmpty(), "TEST_APPS_SIGNER_KID/PUB missing");
        for (App* x : {&a, &b}) {
            QVERIFY2(!x->name.isEmpty() && !x->version.isEmpty() && !x->module.isEmpty(), "TEST_APP_* missing");
            x->root = rootOf(x->lcnbd);
            QVERIFY2(x->root.size() == 32, qUtf8Printable(x->lcnbd));
        }
        QVERIFY(a.root != b.root);

        QTemporaryDir sessionTmp(QStringLiteral("/tmp/bct-XXXXXX"));
        QVERIFY(sessionTmp.isValid());
        const QString dataDir = QDir(sessionTmp.path()).canonicalPath();
        const NodeConnectionConfig cfg = managedConfig(dataDir);
        const QString node = dataDir + QStringLiteral("/node");

        // 1. The first start makes the session. The test publisher's anchor is added offline, as an
        //    operator adds one (logosd refuses offline writes while it runs).
        {
            LcnCoreRuntime first(cfg);
            first.start();
            QVERIFY2(first.isConnected(), qUtf8Printable(first.lastError()));
            first.stop();
        }
        Ctl anchor;
        for (int i = 0; i < 100; ++i) {  // until the stopped logosd has let go of the session's lock
            anchor = runCtl(node, {QStringLiteral("trust"), QStringLiteral("anchor"), QStringLiteral("add"),
                                   QStringLiteral("--kid"), kid, QStringLiteral("--key"), pub, a.name, b.name});
            if (anchor.code == 0) break;
            QThread::msleep(100);
        }
        QVERIFY2(anchor.code == 0, qUtf8Printable(anchor.raw));

        // 2. Basecamp starts the node again. The two packages and a catalog of them go into its local
        //    store, and the Package Manager takes the catalog (reload-package-catalog).
        LcnCoreRuntime managed(cfg);
        managed.start();
        QVERIFY2(managed.isConnected(), qUtf8Printable(managed.lastError()));
        const QString store = node + QStringLiteral("/state/local-store");
        for (const QFileInfo& fi : QDir(objectsDir).entryInfoList(QDir::Files)) {
            const QString dst = QDir(store).filePath(fi.fileName());
            QVERIFY2(QFile::copy(fi.filePath(), dst), qUtf8Printable(dst));
            QVERIFY(QFile::setPermissions(dst, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        }
        const QByteArray digest = QByteArray::fromHex(catalogHex.toLatin1());
        const std::span<const std::uint8_t> digestSpan(reinterpret_cast<const std::uint8_t*>(digest.constData()),
                                                       static_cast<std::size_t>(digest.size()));
        const CtlReply reload = managed.ctlClient()->reloadPackageCatalog("local", digestSpan, digestSpan);
        QVERIFY2(reload.ok, reload.error_message.c_str());
        for (App* x : {&a, &b}) {
            Ctl seen;
            for (int i = 0; i < 300 && !ctlOk(seen); ++i) {
                seen = runCtl(node, {QStringLiteral("package"), QStringLiteral("inspect"), x->name, x->version});
                if (!ctlOk(seen)) QThread::msleep(200);
            }
            QVERIFY2(ctlOk(seen), qUtf8Printable(seen.raw));
        }

        // 3. A through Basecamp's own store step (Fable's (b); StoreOrder.h): install through
        //    lcn_call, compare with what the sheet was shown for, pin with that root, create. B
        //    through logosctl, as an operator does. logosd pairs a view instance with each (G975).
        auto installedNames = [&]() {
            QStringList names;
            const Ctl listed = runCtl(node, {QStringLiteral("package"), QStringLiteral("list")});
            for (const QJsonValue& v : listed.json.value(QStringLiteral("result")).toObject()
                                           .value(QStringLiteral("packages")).toArray())
                names << v.toObject().value(QStringLiteral("identity")).toObject().value(QStringLiteral("package")).toString();
            return names;
        };
        auto hasInstanceOf = [&](const QString& module) {
            for (const ModuleRecordInfo& r : managed.listModuleRecords())
                if (r.module == module) return true;
            return false;
        };
        {
            QString why;
            const auto seenA = managed.inspectPackage(a.name, a.version, std::nullopt, &why);
            QVERIFY2(seenA, qUtf8Printable(why));
            QCOMPARE(seenA->commitment.valueRoot.size(), 32);

            // Planted: approved for a manifest the package no longer has. Nothing is created and
            //    what was installed for it is removed again.
            InstallPlan stale;
            stale.package = a.name;
            stale.version = a.version;
            stale.approved = seenA->commitment;
            stale.approved.valueRoot[0] = static_cast<char>(stale.approved.valueRoot[0] ^ 0x01);
            stale.requestKey = QStringLiteral("two-apps-stale-") + a.module;
            const InstallOutcome refused = managed.runApprovedInstall(stale);
            QVERIFY(!refused.ok);
            QVERIFY2(refused.changedSinceApproval, qUtf8Printable(refused.message));
            QVERIFY(refused.removedAgain);
            QVERIFY2(!installedNames().contains(a.name), qUtf8Printable(installedNames().join(QLatin1Char(' '))));
            QVERIFY(!hasInstanceOf(a.module));
            const auto noPairs = managed.viewPairs(&why);
            QVERIFY2(noPairs.has_value(), qUtf8Printable(why));
            QCOMPARE(noPairs->pairs.size(), std::size_t(0));

            // basecamp_shell's Package Manager target only reads: its install is refused.
            QString shellErr;
            const QVariantMap viaShell = managed.callShellTarget(
                QStringLiteral("package_manager"), QStringLiteral("install_package"),
                {{QStringLiteral("package"), a.name}, {QStringLiteral("version"), a.version}}, &shellErr);
            QVERIFY2(!shellErr.isEmpty() || viaShell.contains(QStringLiteral("error"))
                         || viaShell.contains(QStringLiteral("failure")),
                     "basecamp_shell installed a package");
            qInfo().noquote() << "basecamp_shell's install_package:" << shellErr;
            QVERIFY(!installedNames().contains(a.name));

            // As approved: installed, pinned with that root, created.
            InstallPlan approved = stale;
            approved.approved = seenA->commitment;
            approved.requestKey = QStringLiteral("two-apps-") + a.module;
            const InstallOutcome made = managed.runApprovedInstall(approved);
            QVERIFY2(made.ok, qUtf8Printable(made.message));
            QCOMPARE(made.module, a.module);
            QVERIFY(!made.instance.isEmpty());
            a.instance = made.instance;
            QVERIFY(installedNames().contains(a.name));
        }
        for (App* x : {&b}) {
            const Ctl installed =
                runCtl(node, {QStringLiteral("package"), QStringLiteral("install"), x->name, x->version}, 300000);
            QVERIFY2(ctlOk(installed), qUtf8Printable(installed.raw));
            const Ctl inspected = runCtl(node, {QStringLiteral("package"), QStringLiteral("inspect"), x->name, x->version});
            const QString root = inspected.json.value(QStringLiteral("result")).toObject()
                                     .value(QStringLiteral("inspection")).toObject()
                                     .value(QStringLiteral("manifest_commitment")).toObject()
                                     .value(QStringLiteral("value_root")).toString();
            QVERIFY2(root.size() == 64, qUtf8Printable(inspected.raw));
            const Ctl created = runCtl(node, {QStringLiteral("module"), QStringLiteral("create"), x->module,
                                              QStringLiteral("--package"), x->name + QLatin1Char('@') + x->version,
                                              QStringLiteral("--expect-commitment"), root,
                                              QStringLiteral("--request-key"), QStringLiteral("two-apps-") + x->module});
            QVERIFY2(created.code == 0, qUtf8Printable(created.raw));
            x->instance = created.json.value(QStringLiteral("result")).toObject().value(QStringLiteral("instance")).toString();
            QVERIFY2(!x->instance.isEmpty(), qUtf8Printable(created.raw));
        }
        QString err;
        const auto snapshot = managed.viewPairs(&err);
        QVERIFY2(snapshot.has_value(), qUtf8Printable(err));
        QCOMPARE(snapshot->pairs.size(), std::size_t(2));
        ViewPair pa, pb;
        for (const ViewPair& p : snapshot->pairs) {
            if (p.app == a.name) pa = p;
            if (p.app == b.name) pb = p;
        }
        QVERIFY2(pa.available() && pb.available(), qUtf8Printable(pa.reason + QLatin1Char(' ') + pb.reason));
        QCOMPARE(pa.backend, a.instance);
        QCOMPARE(pb.backend, b.instance);
        QVERIFY(pa.view != pb.view && pa.socket != pb.socket);
        QVERIFY(pa.view != QLatin1String("basecamp_shell") && pb.view != QLatin1String("basecamp_shell"));
        // Neither may open inside Basecamp's process (Q-C (a): only its own apps).
        QVERIFY(!snapshot->inProcess.contains(a.name) && !snapshot->inProcess.contains(b.name));
        for (App* x : {&a, &b}) {
            const Ctl started = runCtl(node, {QStringLiteral("module"), QStringLiteral("start"), x->module,
                                              QStringLiteral("--instance"), x->instance});
            QVERIFY2(started.code == 0, qUtf8Printable(started.raw));
            QVERIFY2(reaches(node, x->instance, QStringLiteral("ready")),
                     qUtf8Printable(x->instance + QStringLiteral(": ") + stateOf(node, x->instance)));
        }

        // 4. Each app's view: Basecamp starts its view instance once and greets it; the view host's
        //    connection is the one it would hand on.
        const auto va = managed.openAppView(a.name, &err);
        QVERIFY2(va, qUtf8Printable(err));
        const auto vb = managed.openAppView(b.name, &err);
        QVERIFY2(vb, qUtf8Printable(err));
        QCOMPARE(va->viewInstance(), pa.view);
        QCOMPARE(vb->viewInstance(), pb.view);
        auto ca = viewHostConnection(*va, a.root, &err);
        QVERIFY2(ca, qUtf8Printable(err));
        auto cb = viewHostConnection(*vb, b.root, &err);
        QVERIFY2(cb, qUtf8Printable(err));

        // 5. A's view host reaches A's backend, and nothing else.
        const auto own = callOn(*ca, std::nullopt, "get_view_state");
        QVERIFY2(own.code == 0, own.message.c_str());
        const auto othersMethod = callOn(*ca, std::nullopt, "channel_create");  // B's backend's
        QVERIFY(othersMethod.code != 0);
        QVERIFY2(QString::fromStdString(othersMethod.message).contains(QStringLiteral("is not in")),
                 othersMethod.message.c_str());
        const auto shellsMethod = callOn(*ca, std::nullopt, "list_installed_packages");  // basecamp_shell's PM
        QVERIFY(shellsMethod.code != 0);
        QVERIFY2(QString::fromStdString(shellsMethod.message).contains(QStringLiteral("is not in")),
                 shellsMethod.message.c_str());
        const auto secondTarget = callOn(*ca, std::uint8_t{1}, "get_view_state");
        QVERIFY2(secondTarget.code != 0, "a view instance answered a second target");
        const auto bOwn = callOn(*cb, std::nullopt, "get_view_state");
        QVERIFY2(bOwn.code == 0, bOwn.message.c_str());

        // 5b. A view's call reaches its backend through `Backend` (QML surface design §7, live): A's
        //     contract made into Logos.View over A's view connection, mounted as the shell mounts a view.
        //     `ready` comes from get_view_state, and a plain method of A's is answered by A's backend:
        //     a value, or A's own failure arm, which the view runtime gives kind "domain" (§3.6), never a
        //     "runtime" or "schema" error. (openmetrics-ui answers not-authorised here: its own call to the
        //     metrics module has no grant in this harness.)
        {
            QTemporaryDir viewDir;
            QVERIFY(viewDir.isValid());
            const QString qml = viewDir.filePath(QStringLiteral("Main.qml"));
            {
                QFile f(qml);
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write("import QtQuick\nimport Logos.View 1.0\n"
                        "Item { id: root; property bool up: Backend.ready; property string got: ''\n"
                        "  function go() { Backend.refreshInfo().then(v => root.got = 'answered', "
                        "e => root.got = e.kind + ' ' + e.code) } }\n");
            }
            QFile lf(a.lcnbd);
            QVERIFY(lf.open(QIODevice::ReadOnly));
            const QByteArray raw = lf.readAll();
            auto parsed = logos::qt::ContractDescription::parse_lcnbd(std::vector<std::uint8_t>(raw.begin(), raw.end()));
            QVERIFY(parsed);
            logos::views::InProcessQmlSurface surface;
            QSignalSpy failed(&surface, &logos::views::IViewSurfaceHost::surfaceFailed);
            logos::views::ViewSurfaceSpec spec;
            spec.appName = a.name;
            spec.backendModule = a.module;
            spec.installDir = viewDir.path();
            spec.qmlViewPath = qml;
            spec.viewConnection = va;
            spec.routeSession = std::make_shared<uv::RouteSession>(ca, std::nullopt);
            spec.contractDesc = *parsed;
            surface.load(spec);
            QTRY_VERIFY(surface.isLoaded() || failed.count() > 0);
            QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
            QVERIFY(surface.viewContext());
            QObject* root = surface.quickWidget()->rootObject();
            QVERIFY(root);
            QTRY_VERIFY_WITH_TIMEOUT(root->property("up").toBool(), 20000);
            QMetaObject::invokeMethod(root, "go");
            QTRY_VERIFY_WITH_TIMEOUT(!root->property("got").toString().isEmpty(), 20000);
            const QString got = root->property("got").toString();
            qInfo().noquote() << "A's refresh_info through Backend:" << got;
            QVERIFY2(got == QLatin1String("answered") || got.startsWith(QLatin1String("domain ")), qUtf8Printable(got));
            surface.unload();
        }

        // 6. A file goes to A's view by id; only A's view can read it.
        QByteArray content;
        for (int i = 0; i < 3000; ++i) content.append(static_cast<char>(i * 7));
        const QString picked = dataDir + QStringLiteral("/picked.bin");
        {
            QFile f(picked);
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(content) == content.size());
        }
        const QVariantMap given = va->passPickedFile(picked, &err);
        QVERIFY2(!given.isEmpty(), qUtf8Printable(err));
        const std::uint64_t fileId = given.value(QStringLiteral("fileId")).toString().toULongLong();
        QVERIFY(fileId != 0);
        QCOMPARE(given.value(QStringLiteral("totalBytes")).toULongLong(), qulonglong(content.size()));
        const auto read = readOn(*ca, fileId, 4096);
        QVERIFY2(read.code == 0, read.message.c_str());
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(read.data.data()), static_cast<qsizetype>(read.data.size())),
                 content);
        const auto readByB = readOn(*cb, fileId, 4096);
        QVERIFY(readByB.code != 0);
        QVERIFY2(QString::fromStdString(readByB.message).contains(QStringLiteral("unknown file_id")),
                 readByB.message.c_str());

        // 6b. A save through the relay's write frame (G1051) lands in the chosen file (QML surface design
        //     §7, live). The shell makes the new file and passes it as a file to write; A's view
        //     connection writes into it; the shell renames it once file_closed says it is whole (W2).
        //     B's view cannot write it, and until the commit the chosen file is as it was.
        {
            namespace qv = logos::qt::view;
            using logos::views::SaveRecords;
            using logos::views::ShellFileDialogs;
            using logos::views::ShellViewHost;
            const QString chosen = dataDir + QStringLiteral("/saved.bin");
            {
                QFile f(chosen);
                QVERIFY(f.open(QIODevice::WriteOnly) && f.write("old") == 3);
            }
            SaveRecords records(dataDir + QStringLiteral("/view-saves.json"));
            ShellFileDialogs dialogs;
            dialogs.save = [chosen](QWidget*, const qv::SaveRequest&, ShellFileDialogs::Chosen c) {
                c(chosen);
                return ShellFileDialogs::Close();  // answered at once: nothing to close
            };
            ShellViewHost host(a.name, va, &records, dialogs);
            host.setActive(true);
            qv::SaveRequest req;
            req.name = QStringLiteral("saved.bin");
            std::optional<qv::SaveTargetInfo> target;
            qv::HostError se;
            bool saved = false;
            host.saveFile(req, [&](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
                saved = true;
                target = t;
                se = e;
            });
            // The answer comes on the window's thread once the instance has the new file (Q7).
            QTRY_VERIFY_WITH_TIMEOUT(saved, 15000);
            QVERIFY2(target, qUtf8Printable(se.code + QLatin1Char(' ') + se.message));
            const QString temp = host.pendingSavePath(target->id);
            QVERIFY(QFile::exists(temp));
            QCOMPARE(QFileInfo(temp).permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());

            const auto byB = writeOn(*cb, target->id, content.left(10));
            QVERIFY(byB.code != 0);
            QVERIFY2(QString::fromStdString(byB.message).contains(QStringLiteral("unknown file_id")), byB.message.c_str());
            logos::qt::FileWriteResult last;
            for (qsizetype at = 0; at < content.size(); at += 1000) {
                last = writeOn(*ca, target->id, content.mid(at, 1000));
                QVERIFY2(last.code == 0, last.message.c_str());
            }
            QVERIFY(last.has_written);
            QCOMPARE(last.written, std::uint64_t(content.size()));
            QCOMPARE(fileBytes(chosen), QByteArray("old"));

            bool committed = false;
            qv::HostError ce;
            host.commitSave(target->id, [&](qv::HostError e) {
                committed = true;
                ce = e;
            });
            QTRY_VERIFY_WITH_TIMEOUT(committed, 15000);
            QVERIFY2(!ce.isError(), qUtf8Printable(ce.code + QLatin1Char(' ') + ce.message));
            QCOMPARE(fileBytes(chosen), content);
            QVERIFY(!QFile::exists(temp));
            QVERIFY(records.recorded().isEmpty());
        }

        // 7. The id is dead once A's view connection ends. (logosd closes the instance's files as it
        //    tears the connection down, so the next connection may come in just before that.)
        ca->close();
        ca.reset();
        logos::qt::FileReadResult afterEnd;
        for (int i = 0; i < 20; ++i) {
            auto again = viewHostConnection(*va, a.root, &err);
            QVERIFY2(again, qUtf8Printable(err));
            afterEnd = readOn(*again, fileId, 16);
            if (afterEnd.code != 0) {
                ca = std::move(again);
                break;
            }
            again->close();
            QThread::msleep(100);
        }
        QVERIFY2(afterEnd.code != 0, "the file id outlived the view connection");
        QVERIFY2(QString::fromStdString(afterEnd.message).contains(QStringLiteral("unknown file_id")),
                 afterEnd.message.c_str());

        // 8. A view that answers with another contract than its app's is refused, with both of its
        //    connections; the app opens again only through a new view connection.
        cb->close();
        cb.reset();
        // B's view role is still taken while logosd tears cb down: the hello is retried until then.
        const int wrong = vb->greetedViewFd(a.root, ViewConnection::kRoleFreeMs, &err);
        QCOMPARE(wrong, -1);
        QVERIFY2(err.contains(QStringLiteral("another contract")), qUtf8Printable(err));
        QVERIFY(!vb->isOpen());
        const auto vb2 = managed.openAppView(b.name, &err);
        QVERIFY2(vb2 && vb2 != vb, qUtf8Printable(err));
        cb = viewHostConnection(*vb2, b.root, &err);
        QVERIFY2(cb, qUtf8Printable(err));
        QCOMPARE(callOn(*cb, std::nullopt, "get_view_state").code, std::uint8_t{0});

        // 9. Basecamp's uninstall of A (revoke-auto-grants first: logosd retires A's view, revokes the
        //    grants it issued and removes A's pair; lcn_call revokes only what it issued). B's pair and
        //    view stay.
        auto activeGrants = [&](const QString& target, int* protectedOut) {
            QString listErr;
            const QVariantList grants = managed.listGrants(target, &listErr);
            int active = 0;
            for (const QVariant& g : grants) {
                const QVariantMap gm = g.toMap();
                const QString kind = gm.value(QStringLiteral("issuer")).toMap().value(QStringLiteral("kind")).toString();
                if (kind.isEmpty()) qWarning() << "a grant without an issuer kind:" << gm;
                if (gm.value(QStringLiteral("status")).toString() != QLatin1String("active")) continue;
                ++active;
                if (protectedOut && kind == QLatin1String("protected-policy")) ++*protectedOut;
            }
            if (!listErr.isEmpty()) return -1;
            return active;
        };
        int protectedBefore = 0;
        const int activeBefore = activeGrants(a.instance, &protectedBefore);
        qInfo() << "A's backend's active grants before the uninstall:" << activeBefore << "of them logosd's:"
                << protectedBefore;
        QVERIFY(protectedBefore >= 1);
        // What an opening of A reads first, and what A's open view was opened on (f2feba2; Fable's
        // "re-check open views").
        const auto openedOn = managed.viewPairs(&err);
        QVERIFY2(openedOn.has_value(), qUtf8Printable(err));
        OpenViewDecisions openViews;
        openViews.opened(a.name, *openedOn);
        openViews.opened(b.name, *openedOn);
        ca->close();
        // The shell's uninstall by package: it finds A's instance (its pair's backend) itself.
        QVERIFY2(managed.uninstallPackage(a.name, a.version, &err), qUtf8Printable(err));
        QVERIFY(!installedNames().contains(a.name));
        QCOMPARE(activeGrants(a.instance, nullptr), 0);
        const auto after = managed.viewPairs(&err);
        QVERIFY2(after.has_value(), qUtf8Printable(err));
        QCOMPARE(after->pairs.size(), std::size_t(1));
        QCOMPARE(after->pairs.front().app, b.name);
        QVERIFY(after->pairs.front().available());
        QVERIFY(!managed.viewPairFor(a.name).has_value());
        QCOMPARE(callOn(*cb, std::nullopt, "get_view_state").code, std::uint8_t{0});

        // 10. Removed and installed again while A opens (Fable, 2026-12-10): A again through the
        //     store step. The pair logosd makes for it is not the one the opening was decided on, so
        //     the opening stops, and A's open view is closed; B's stands. The reads are logosd's own.
        {
            QString why;
            const auto seenAgain = managed.inspectPackage(a.name, a.version, std::nullopt, &why);
            QVERIFY2(seenAgain, qUtf8Printable(why));
            InstallPlan again;
            again.package = a.name;
            again.version = a.version;
            again.approved = seenAgain->commitment;
            again.requestKey = QStringLiteral("two-apps-again-") + a.module;
            const InstallOutcome made = managed.runApprovedInstall(again);
            QVERIFY2(made.ok, qUtf8Printable(made.message));
            QVERIFY(installedNames().contains(a.name));
        }
        const auto reinstalled = managed.viewPairs(&err);
        QVERIFY2(reinstalled.has_value(), qUtf8Printable(err));
        QVERIFY(reinstalled->revision != openedOn->revision);
        const ViewPair* pairNow = nullptr;
        for (const ViewPair& p : reinstalled->pairs)
            if (p.app == a.name) pairNow = &p;
        QVERIFY2(pairNow, "logosd made no pair for A installed again");
        qInfo().noquote() << "A's pair before:" << pa.pair << pa.backend << pa.view << "after:" << pairNow->pair
                          << pairNow->backend << pairNow->view;
        const QString opening = openingStillHolds(*openedOn, *reinstalled, a.name);
        QVERIFY2(opening == a.name + QStringLiteral(" was removed or installed again while it was opening."),
                 qUtf8Printable(opening));
        QVERIFY(openingStillHolds(*openedOn, *reinstalled, b.name).isEmpty());
        const auto closing = openViews.noLongerHolding(*reinstalled);
        QCOMPARE(closing.size(), std::size_t(1));
        QCOMPARE(closing.front().first, a.name);
        QCOMPARE(closing.front().second, a.name + QStringLiteral(" was removed or installed again while it was open."));
        QCOMPARE(callOn(*cb, std::nullopt, "get_view_state").code, std::uint8_t{0});
        cb->close();

        managed.stop();
    }
};

QTEST_MAIN(LiveDaemonTest)
#include "live_daemon_test.moc"
