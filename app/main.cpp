#include "window.h"
#include "logos_api.h"
#include "logos_api_client.h"
#include "logos_mode.h"
#include "token_manager.h"
#include "LogosBasecampPaths.h"
#include "utils/BuiltInApps.h"
#include "utils/CatalogNames.h"
#include "utils/InstalledIntegrity.h"
#include "utils/InstallTrust.h"
#include "LogSink.h"
#include "LoggingConfig.h"
#include "AccessPolicyOption.h"
#include "StandaloneMode.h"
#include "links/LinkUrl.h"
#include "links/LinkUrlInbox.h"
#include "links/SchemeRegistrar.h"
#include "links/SingleInstanceGuard.h"
#include "intents/IntentsModuleHost.h"
#ifdef ENABLE_QML_INSPECTOR
#include "inspectorserver.h"
#endif
#include <QAccessible>
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QEvent>
#include <QEventLoop>
#include <QFileInfo>
#include <QIcon>
#include <QDir>
#include <QStyleHints>
#include <QStandardPaths>
#include <iostream>
#include <memory>
#include <optional>
#include <QStringList>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QFile>
#ifdef Q_OS_MAC
    #include "macWindowStyle.h"
#endif
#include "ICoreRuntime.h"
#ifndef LOGOS_MOCK_BACKEND
#include "QtLogosCoreRuntime.h"
#endif
#include "logos_provider_object.h"
#include "qt_provider_object.h"
#include "BuildInfo.h"
#ifdef LOGOS_MOCK_BACKEND
#include "FixtureCoreRuntime.h"
#include "MockBackendFixture.h"
#endif
#ifdef Q_OS_UNIX
#include <QSocketNotifier>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifdef Q_OS_UNIX
// Self-pipe pattern for SIGTERM/SIGINT: the signal handler writes one byte
// to a socketpair; a QSocketNotifier on the main thread wakes the event loop
// and calls QApplication::quit(), which lets the orderly teardown below
// (~Window, logos_core_cleanup, log flush) run. Doing anything Qt-related
// directly from a signal handler is undefined behaviour.
static int gSignalFd[2] = {-1, -1};

static void unixSignalHandler(int)
{
    char a = 1;
    ::write(gSignalFd[0], &a, sizeof(a));
}

static void installUnixSignalHandlers(QApplication& app)
{
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, gSignalFd) != 0) {
        qWarning() << "Failed to create signal socketpair; SIGTERM/SIGINT will not trigger graceful shutdown";
        return;
    }
    auto* notifier = new QSocketNotifier(gSignalFd[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier]() {
        notifier->setEnabled(false);
        char tmp;
        ::read(gSignalFd[1], &tmp, sizeof(tmp));
        QApplication::quit();
    });

    struct sigaction sa {};
    sa.sa_handler = unixSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGINT, &sa, nullptr);
}
#endif

// package_manager holds the keyring and installs packages, and
// package_downloader fetches them: only Basecamp and the Package Manager's
// backend may call them, never a module installed later. One installed
// "anyway" could otherwise trust its own key, or install with no dialog.
static const QStringList kPackageModules{QStringLiteral("package_manager"),
                                         QStringLiteral("package_downloader")};
static const QStringList kPackageModuleCallers = logos::trust::packageModuleCallers();

// capability_module takes rules only over this host's core channel, and
// restricts nothing else: everything not named here stays open to every module.
// Returns the package modules it could not restrict.
static QStringList restrictPackageModules(LogosAPI& api)
{
    LogosAPIClient* cap = api.getClient(QStringLiteral("capability_module"));
    const QString capToken = api.getTokenManager()->getToken(QStringLiteral("capability_module"));
    QStringList open;
    for (const QString& target : kPackageModules) {
        const QVariant ok = cap
            ? cap->invokeRemoteMethod(QStringLiteral("capability_module"), QStringLiteral("registerRestriction"),
                                      QVariantList{capToken, target, kPackageModuleCallers})
            : QVariant();
        if (ok.toBool())
            qInfo().noquote() << "Restricted" << target << "to" << kPackageModuleCallers.join(QStringLiteral(", "));
        else
            open << target;
    }
    return open;
}

int main(int argc, char *argv[])
{
    // Set logos mode to Local for testing
    //LogosModeConfig::setMode(LogosMode::Local);

    // Kill the per-file .qmlc disk cache under QStandardPaths::CacheLocation
    // for every QQmlEngine in this process. It must be set before Qt is up:
    // Qt reads the env var when the first engine is constructed, and no later.
    //
    // Rationale: basecamp's own QML modules and the design system are STATIC-
    // embedded via qt_add_qml_module — nothing on disk to cache, so this flag
    // is a no-op for them. The load-bearing effect is on plugin QML under
    // Contents/plugins/<name>/qml/, which ships with nix-frozen mtimes; Qt's
    // (path, mtime + content-hash) cache key can reuse stale .qmlc across app
    // upgrades when a bundled plugin's Q_PROPERTY / signal signatures change
    // between releases. Disabling disk cache costs ~30-100ms of QML parse on
    // the first activation of each plugin per session and makes cross-version
    // plugin upgrades physically immune to that class of staleness
    qputenv("QML_DISABLE_DISK_CACHE", "1");

    // Keep Qt's own messages on stderr, where LogSink can capture them.
    //
    // nixpkgs' qtbase links libsystemd, and with journald support compiled in
    // the default message handler routes to the journal INSTEAD of stderr
    // whenever stderr is not a tty — i.e. every launch that is not from a
    // terminal. LogSink captures fd 1 and fd 2, so the session log then holds
    // only what liblogos and the module hosts write directly, with every
    // qInfo/qWarning from the app itself missing and nothing anywhere saying so.
    //
    // Set before Qt logs anything: the tty check behind this is memoised on
    // first use. Left alone if the environment already has an opinion.
    if (!qEnvironmentVariableIsSet("QT_FORCE_STDERR_LOGGING"))
        qputenv("QT_FORCE_STDERR_LOGGING", "1");

    // Create QApplication first
    QApplication app(argc, argv);

    // BEFORE ANYTHING ELSE that can take time. On macOS a `basecamp://` click
    // that launches the app delivers the URL as a QFileOpenEvent very early;
    // a filter installed after the core is up misses it, and then the macOS
    // cold path needs a second mechanism the other platforms do not have.
    // Installing here is what lets every source — this filter, argv, and the
    // single-instance socket — funnel into one inbox.
    LinkUrlInbox::installEventFilter(&app);

    app.setOrganizationName("Logos");
    app.setApplicationName("LogosBasecamp");
    app.styleHints()->setTabFocusBehavior(Qt::TabFocusAllControls);

    // Inter-module access policy, resolved from the CLI below. Empty ⇒ install
    // nothing (enforcement off) — Basecamp's default, unchanged. See the
    // logos_core_set_access_policy call further down.
    QByteArray accessPolicyJson;

    // A `basecamp://` URL this process was launched with, read out of the
    // parser block below. Empty for an ordinary launch.
    QString launchUri;

    // Read out of the parser block below; see the guard for what it gives up.
    bool forceNewInstance = false;

    // What this process hosts and offers; the desktop app unless --module.
    LogosBasecamp::HostProfile hostProfile;

    // Window size (--width/--height); 0 = Basecamp's default.
    int windowWidth = 0;
    int windowHeight = 0;

    // Parse --user-dir / -u and set LOGOS_USER_DIR before anything else resolves
    // a path. This lets multiple Basecamp instances run side-by-side against
    // isolated data trees (plugins, modules, module_data, logs). LOGOS_USER_DIR
    // overrides baseDirectory() as-is (no "Dev" suffix), so the user gets the
    // exact path they asked for. parse() rather than process() so unrecognised
    // flags (e.g. Qt's own -platform, -style) don't abort startup.
    {
        QCommandLineParser parser;
        QCommandLineOption userDirOption({"u", "user-dir"},
            QStringLiteral("Override the data directory (isolates plugins, "
                           "modules, module_data, logs for this instance)."),
            QStringLiteral("path"));
        parser.addOption(userDirOption);
        QCommandLineOption accessPolicyOption(QStringLiteral("access-policy"),
            QStringLiteral("Inter-module access policy (default: none, no "
                           "enforcement). 'enforce' turns on deny-by-default: a "
                           "module may only call the modules it declares as "
                           "dependencies. Also accepts a path to a JSON policy "
                           "file, or inline JSON."),
            QStringLiteral("enforce|path|json"));
        parser.addOption(accessPolicyOption);
        // An explicit option, not a bare positional: the value comes from a
        // scheme handler and is attacker-influenced, and one that happened to
        // look like a flag must not be read as one. Matches what the Windows
        // registry command and the Linux desktop entry pass.
        QCommandLineOption uriOption(QStringLiteral("uri"),
            QStringLiteral("A basecamp:// URL to open. Set by the OS scheme "
                           "handler; not normally typed by hand."),
            QStringLiteral("url"));
        parser.addOption(uriOption);
        // Deliberately not wired into the .desktop entry or the Windows
        // registry command: a scheme handler that skipped the guard would start
        // a runtime per link click.
        QCommandLineOption newInstanceOption(QStringLiteral("new-instance"),
            QStringLiteral("Start even if another instance already owns this "
                           "data directory. Two runtimes then share one "
                           "plugins/ and module_data/ — use --user-dir instead "
                           "if they must not interfere."));
        parser.addOption(newInstanceOption);
        QCommandLineOption intentsAttentionOption(QStringLiteral("intents-attention"),
            QStringLiteral("How intents_module's requests reach the person: \"bundled\" "
                           "(default) opens one from what ships with Basecamp at once, and any "
                           "other only after a click in the asking app's screen; \"interactive\" "
                           "always waits for that click; \"immediate\" opens every request at "
                           "once, in developer builds only. Also LOGOS_INTENTS_ATTENTION."),
            QStringLiteral("bundled|interactive|immediate"));
        parser.addOption(intentsAttentionOption);
        // Standalone mode: host exactly these apps, one tab each, for
        // developing them. See utils/StandaloneMode.h.
        QCommandLineOption moduleOption(QStringLiteral("module"),
            QStringLiteral("Run standalone with the apps in this install root "
                           "(modules/ and/or plugins/, e.g. `nix build .#install`). "
                           "Repeatable; each app opens as a tab. Implies "
                           "--new-instance and, unless --user-dir is given, "
                           "./.logos-basecamp-dev."),
            QStringLiteral("path"));
        parser.addOption(moduleOption);
        QCommandLineOption modulesDirOption(QStringLiteral("modules-dir"),
            QStringLiteral("Standalone mode: extra modules (dependencies, intent "
                           "providers) that are available but not opened. "
                           "Repeatable."),
            QStringLiteral("dir"));
        parser.addOption(modulesDirOption);
        QCommandLineOption qmlSourceOption(QStringLiteral("qml-source"),
            QStringLiteral("Standalone mode: load <app>'s view from <dir> (the dir "
                           "holding its view entry file) and rebuild it on save. "
                           "Repeatable."),
            QStringLiteral("app=dir"));
        parser.addOption(qmlSourceOption);
        QCommandLineOption darkThemeOption(QStringLiteral("dark-theme"),
            QStringLiteral("Start in Dark, keeping the saved theme: for a theme that "
                           "keeps Basecamp from starting. Settings → Appearance offers "
                           "it again. Also LOGOS_DARK_THEME=1."));
        parser.addOption(darkThemeOption);
        QCommandLineOption widthOption(QStringLiteral("width"),
            QStringLiteral("Initial window width."), QStringLiteral("px"));
        parser.addOption(widthOption);
        QCommandLineOption heightOption(QStringLiteral("height"),
            QStringLiteral("Initial window height."), QStringLiteral("px"));
        parser.addOption(heightOption);
        // Acted on below rather than by process(): parse() is what keeps an
        // unrecognised flag from aborting startup, and it does not handle
        // --help itself.
        const QCommandLineOption helpOption = parser.addHelpOption();
        if (!parser.parse(app.arguments())) {
            std::cerr << parser.errorText().toStdString() << std::endl;
            return 1;
        }
        if (parser.isSet(helpOption))
            parser.showHelp(0);   // exits

        // The flag wins; LOGOS_ACCESS_POLICY is the way in for a launch that
        // has no argv to speak of (double-clicked bundle, desktop entry).
        // Neither present ⇒ stays empty ⇒ enforcement off.
        const QString accessPolicyArg = parser.isSet(accessPolicyOption)
            ? parser.value(accessPolicyOption)
            : QString::fromUtf8(qgetenv("LOGOS_ACCESS_POLICY"));
        if (!accessPolicyArg.trimmed().isEmpty()) {
            const auto resolved = LogosBasecamp::resolveAccessPolicy(accessPolicyArg);
            if (!resolved.ok) {
                // Abort rather than boot: the operator explicitly asked to lock
                // this runtime down, and starting anyway would hand them a
                // wide-open one that looks like it obeyed.
                std::cerr << resolved.error.toStdString() << std::endl;
                return 1;
            }
            accessPolicyJson = LogosBasecamp::withRestrictions(resolved.policyJson, kPackageModules,
                                                               kPackageModuleCallers).toUtf8();
        }

        if (parser.isSet(userDirOption)) {
            const QString absUserDir =
                QFileInfo(parser.value(userDirOption)).absoluteFilePath();
            QFileInfo userDirInfo(absUserDir);
            if (userDirInfo.exists() && !userDirInfo.isDir()) {
                qCritical() << "The --user-dir path exists but is not a directory:"
                            << absUserDir;
                return 1;
            }
            if (!userDirInfo.exists() && !QDir().mkpath(absUserDir)) {
                qCritical() << "Failed to create --user-dir directory:"
                            << absUserDir;
                return 1;
            }
            qputenv("LOGOS_USER_DIR", absUserDir.toUtf8());
        }

        // The shell reads it when it makes its theme manager (ThemeSafeStart).
        if (parser.isSet(darkThemeOption))
            qputenv("LOGOS_DARK_THEME", "1");

        launchUri = parser.value(uriOption);
        forceNewInstance = parser.isSet(newInstanceOption);
        // Developer builds are the ones with the QML inspector; no release has it.
#ifdef ENABLE_QML_INSPECTOR
        constexpr bool developerBuild = true;
#else
        constexpr bool developerBuild = false;
#endif
        QString attentionWarning;
        hostProfile.intentsAttention = LogosBasecamp::intentsAttentionFor(
            parser.isSet(intentsAttentionOption) ? parser.value(intentsAttentionOption)
                                                 : qEnvironmentVariable("LOGOS_INTENTS_ATTENTION"),
            developerBuild, &attentionWarning);
        if (!attentionWarning.isEmpty()) qWarning().noquote() << attentionWarning;
        if (hostProfile.intentsAttention == QStringLiteral("immediate"))
            qWarning() << "--intents-attention immediate: every module's requests open at once";
        windowWidth = parser.value(widthOption).toInt();
        windowHeight = parser.value(heightOption).toInt();

        const auto failStandalone = [](const LogosBasecamp::StandaloneResolution& r) {
            if (r.ok) return false;
            std::cerr << r.error.toStdString() << std::endl;
            return true;
        };
        if (!parser.isSet(moduleOption)
            && (parser.isSet(modulesDirOption) || parser.isSet(qmlSourceOption))) {
            std::cerr << "--modules-dir and --qml-source need --module." << std::endl;
            return 1;
        }
        // --module last: a later scan dir wins a name clash, and the apps being
        // developed must win over a stale copy in a dependency dir.
        for (const QString& path : parser.values(modulesDirOption))
            if (failStandalone(LogosBasecamp::addStandaloneModulesDir(hostProfile, path))) return 1;
        for (const QString& path : parser.values(moduleOption))
            if (failStandalone(LogosBasecamp::addStandaloneModule(hostProfile, path))) return 1;
        for (const QString& arg : parser.values(qmlSourceOption))
            if (failStandalone(LogosBasecamp::addStandaloneQmlSource(hostProfile, arg))) return 1;

        if (parser.isSet(moduleOption)) {
            LogosBasecamp::applyStandaloneCapabilities(hostProfile);
            qInfo().noquote() << "Standalone mode — apps:" << hostProfile.appsToOpen.join(", ");
        }

        // A dev host keeps its data and QSettings (QML Settings included) out
        // of the real install, and never takes over its socket or links.
        if (!hostProfile.singleInstance)
            forceNewInstance = true;
        if (!hostProfile.applicationName.isEmpty())
            app.setApplicationName(hostProfile.applicationName);
        if (!hostProfile.defaultUserDir.isEmpty() && !parser.isSet(userDirOption)
            && qEnvironmentVariableIsEmpty("LOGOS_USER_DIR")) {
            if (!QDir().mkpath(hostProfile.defaultUserDir)) {
                qCritical() << "Failed to create data directory:" << hostProfile.defaultUserDir;
                return 1;
            }
            qputenv("LOGOS_USER_DIR", hostProfile.defaultUserDir.toUtf8());
        }
    }

    // Without the guard below, another instance may share the user directory:
    // the shell's ThemeSafeStart and Window's ShellStart then keep no marker,
    // as they would read that one's. Never inherited from a process this
    // one's environment reached.
    if (forceNewInstance)
        qputenv("LOGOS_NEW_INSTANCE", "1");
    else
        qunsetenv("LOGOS_NEW_INSTANCE");

    // The resolved session directory. Read once, here, because two separate
    // things key off it and they must agree: the single-instance socket name
    // below, and the logs the sink writes underneath it.
    const QString sessionDir = LogosBasecampPaths::baseDirectory();

    // ── Single instance, per user directory ─────────────────────────────
    //
    // AFTER the --user-dir block, because the socket name is derived from the
    // RESOLVED base directory: --user-dir exists so instances can run side by
    // side deliberately, and a global lock would break exactly that.
    //
    // BEFORE the log sink starts, because a secondary instance lives for about
    // twenty milliseconds and should not leave a rotated per-session log file
    // behind for every link the user clicks.
    //
    // One call, two outcomes. Nobody listening ⇒ this process is the app and
    // starts listening. Someone answers ⇒ the URL has been handed over and
    // there is nothing left to do.
    //
    // --new-instance skips the call rather than ignoring its answer: probing
    // would hand `launchUri` to the running instance, which would then act on a
    // URL this process was asked to open. It does not listen either, so it is
    // link-deaf — the first instance keeps the socket.
    auto guard = std::make_unique<SingleInstanceGuard>();
    if (!forceNewInstance
        && guard->acquire(sessionDir, launchUri) == SingleInstanceGuard::Secondary) {
#ifdef Q_OS_MAC
        // The primary cannot front itself from the background; this process
        // can give it the foreground. See macWindowStyle.h.
        macYieldActivationTo(guard->primaryPid());
#endif
        // Exiting 0 in silence reads as a broken build when the window that
        // came forward is on another desktop.
        std::cerr << "Basecamp is already running for "
                  << sessionDir.toStdString()
                  << "; asked it to come forward."
                  << (launchUri.isEmpty() ? "" : " The URL was handed over.")
                  << "\nUse --new-instance to start a second one anyway, or"
                     " --user-dir <path> for an isolated instance."
                  << std::endl;
        return 0;
    }

    // This process owns the socket, so it owns the URL it was launched with.
    // Into the inbox rather than acted on: the registry does not know what any
    // app provides until PackageCoordinator's first refresh, seconds from now.
    if (!launchUri.isEmpty())
        LinkUrlInbox::instance().post(launchUri);

    QObject::connect(guard.get(), &SingleInstanceGuard::urlReceived,
                     &app, [](const QString& url) {
                         LinkUrlInbox::instance().post(url);
                     });

    // Capture stdout/stderr — this process's and its module hosts' — into a
    // rotating per-session log file, configured by <session>/config.yaml. Must
    // happen after setOrganizationName/setApplicationName and after the
    // --user-dir override is applied, so the session directory resolves to the
    // right place. Terminal output is preserved by mirroring to the original
    // stdout.
    const LogosBasecampLog::ConfigLoad config = LogosBasecampLog::loadConfig(sessionDir);

    LogosBasecampLog::LogSink::Options logOptions;
    logOptions.enabled   = config.logging.enabled;
    logOptions.dir       = config.logging.dir;
    logOptions.file      = config.logging.file;
    logOptions.maxSizeMb = config.logging.maxSizeMb;
    logOptions.maxFiles  = config.logging.maxFiles;
    logOptions.console   = config.logging.console;
    const bool logStarted = LogosBasecampLog::LogSink::instance().start(logOptions);

    // Reported only now, so anything wrong with the document lands in the log
    // file it configures rather than only on a terminal nobody attached.
    for (const QString& diagnostic : config.diagnostics)
        qWarning().noquote() << "Logging config:" << diagnostic;
    if (!logStarted) {
        qWarning().noquote() << "Could not open a log file under"
                             << config.logging.dir
                             << "— continuing without file logs.";
    }

    // Print build metadata (version, dev/portable, commit hashes) so the
    // per-session log captures exactly which sources produced this binary.
    LogosBasecampBuildInfo::logStartupBanner();
    qInfo().noquote() << "Base data directory:" << LogosBasecampPaths::baseDirectory();
    // Whether Basecamp holds Logos's names, for the installer apps' backends it
    // starts, so their details say what its dialog will. Standalone mode reads
    // no catalogue (PackageCoordinator::officialNames()).
    logos::trust::setHostReservesLogosNames(logos::trust::reservesCatalogNames() && hostProfile.packageCatalog);

#ifdef LOGOS_MOCK_BACKEND
    MockBackendFixture::install();
    {
        const LogosMode mode = LogosModeConfig::getMode();
        if (mode == LogosMode::Mock) {
            qInfo().noquote() << "MockBackendFixture: SDK mode is Mock — no IPC will be attempted.";
        } else {
            qWarning().noquote()
                << "MockBackendFixture: SDK mode is"
                << (mode == LogosMode::Local ? "Local" : "Remote")
                << "but this is a MOCK build. Every module call will attempt real IPC"
                   " and time out. This means logos-protocol did not see"
                   " LOGOS_MOCK_FIXTURE — check that the build picked up the"
                   " logos-protocol you expected.";
        }
    }
#endif

    // Everything liblogos requires BEFORE start() is a constructor argument of
    // the facade, so the ordering constraint below is enforced by the shape of
    // the type rather than by this comment. Applied in the order set here.
    ICoreRuntime::Config coreConfig;

    // Set up module directories for logos core.
    // 1. Embedded modules directory (pre-installed at build time, read-only)
    QString embeddedModulesDir = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../modules");
    coreConfig.modulesDirs.push_back(embeddedModulesDir.toStdString());

    // 2. User-writable modules directory (for runtime installs via the package store).
    //    The core starts capability_module and modules_state itself, inside
    //    start(), before any load this app could check -- so the copy of each
    //    that will run is checked here when it is a user-installed one, and if
    //    it fails the whole dir stays out for this session rather than let it
    //    run. The user is told once the window is up.
    if (hostProfile.useUserModules) {
        const QString userModulesDir = LogosBasecampPaths::modulesDirectory();
        QStringList searched{embeddedModulesDir, userModulesDir};
        for (const QString& dir : hostProfile.coreModuleRoots)
            searched << dir;
        QString culprit;
        logos::integrity::Problem problem;
        for (const QString& name : {QStringLiteral("capability_module"),
                                    QStringLiteral("modules_state")}) {
            const QString runs = logos::integrity::copyThatRuns(name, searched);
            if (!logos::integrity::placementUnder(runs + QStringLiteral("/manifest.json"),
                                                  userModulesDir).inside)
                continue;
            problem = logos::integrity::examine(runs);
            if (!problem.isEmpty()) {
                culprit = name;
                break;
            }
        }
        if (culprit.isEmpty()) {
            coreConfig.modulesDirs.push_back(userModulesDir.toStdString());
        } else {
            qWarning().noquote() << "Not using the installed modules in" << userModulesDir
                                 << "this session -" << culprit + QStringLiteral(": ") + problem.what;
            logos::integrity::addStartupNotice(
                {QStringLiteral("Installed Modules Not Used"), culprit,
                 logos::integrity::installedModulesSkippedMessage(culprit, problem)});
        }
    }
    // 3. The profile's own roots, last so they win a name clash.
    for (const QString& dir : hostProfile.coreModuleRoots)
        coreConfig.modulesDirs.push_back(dir.toStdString());

    // Set persistence base path for core modules
    coreConfig.persistenceBasePath =
        LogosBasecampPaths::moduleDataDirectory().toStdString();

    // Inter-module access policy. DEFAULT: none — passing NULL clears any
    // policy so no enforcement runs, and any loaded module may call any other.
    //
    // Why off by default: enforce mode's derived deny-by-default gates every
    // ui_qml app's calls to its own backend module, because UI plugins are
    // loaded out-of-process and aren't tracked as dependents in the core
    // ModuleRegistry — so they're never in a module's derived allowed-caller
    // set and get denied (e.g. accounts_ui -> accounts_module). Until the
    // derivation accounts for ui_qml callers, turning this on by default would
    // break the app.
    //
    // Operators can still opt IN per launch with `--access-policy enforce`
    // (or LOGOS_ACCESS_POLICY), and name the ui_qml callers explicitly via a
    // policy document's `restrictions` — see the README.
    // (Must be set before logos_core_start() — see the Config note above.)
    if (accessPolicyJson.isEmpty()) {
        // nullopt, NOT an empty string. The old call passed NULL explicitly,
        // which liblogos turns into "clear the policy"; at startup there is no
        // policy to clear, so declining to set one is the same thing and says
        // what is meant. An empty std::string would take the clearing path.
        coreConfig.accessPolicyJson = std::nullopt;
    } else {
        qInfo().noquote() << "Installing inter-module access policy:" << accessPolicyJson;
        coreConfig.accessPolicyJson = std::string(accessPolicyJson.constData(),
                                                  accessPolicyJson.size());
    }

    // Heap-allocated deliberately. ~LogosCore is what calls
    // logos_core_cleanup(), and it has to run at the explicit reset() during
    // teardown below. A stack object declared here would instead run at the
    // closing brace of main() — silently moving cleanup to AFTER ~LogosAPI,
    // which is destroyed on the same unwind.
    // The ONE place the two backends diverge. Everything downstream —
    // CoreModuleManager, MainUIBackend, the QML — sees only ICoreRuntime and
    // cannot tell which it got.
    std::unique_ptr<ICoreRuntime> core;
#ifdef LOGOS_MOCK_BACKEND
    // install() already ran above — it has to, because exporting
    // LOGOS_MOCK_FIXTURE is what puts logos-protocol's LogosMode into Mock and
    // seeds MockStore, in THIS image and in every child process and plugin
    // image, each of which holds its own copy of those statics.
    core = std::make_unique<FixtureCoreRuntime>(MockBackendFixture::resolvedFixturePath());
    // Built above either way so the two paths differ in one place; a fixture
    // has no directories to load from.
    (void)coreConfig;
#else
    core = std::make_unique<QtLogosCoreRuntime>(argc, argv, std::move(coreConfig));
#endif

    // Start the core
    core->start();
    std::cout << "Logos Core started successfully!" << std::endl;

    // Basecamp's own apps run only from its bundle (utils/BuiltInApps.h): a
    // copy the core found where the user installs moves aside before anything
    // loads, and one that cannot move is refused when it would load.
    if (hostProfile.useUserModules) {
        for (const auto& copy : logos::builtin::setAsideFromCore(
                 *core, LogosBasecampPaths::modulesDirectory(), LogosBasecampPaths::setAsideDirectory())) {
            qWarning().noquote() << logos::builtin::setAsideMessage(copy);
            logos::integrity::addStartupNotice({logos::builtin::setAsideTitle(copy), copy.name,
                                                logos::builtin::setAsideMessage(copy)});
        }
    }

    LogosAPI logosAPI("core", nullptr);

    // Before they load, so no other module holds a token for them first.
    const QStringList unrestricted = restrictPackageModules(logosAPI);

    // Explicit, not the interface default: this path bypasses
    // CoreModuleManager, so nothing else would widen it -- or run its
    // launch-time integrity check, which a user-installed copy (it wins over
    // the bundled one when newer) needs as much as any other module.
    const QString installedModulesRoot = hostProfile.useUserModules
        ? LogosBasecampPaths::modulesDirectory() : QString();
    auto loadChecked = [&](const QString& name) {
        if (unrestricted.contains(name)) {
            qWarning().noquote() << "Refusing to load" << name << "- could not restrict who may call it";
            logos::integrity::addStartupNotice(
                {QStringLiteral("Couldn't Load Module"), name,
                 QStringLiteral("It was not started because Basecamp could not stop other modules "
                                "from calling it.")});
            return false;
        }
        const auto check = logos::integrity::preflight(*core, name, installedModulesRoot);
        if (!check.refusal.isEmpty()) {
            qWarning().noquote() << "Refusing to load" << name << "-" << check.refusal;
            logos::integrity::addStartupNotice(
                {QStringLiteral("Couldn't Load Module"), name,
                 logos::integrity::refusalMessage(name, check.culprit, check.culpritDir,
                                                  check.problem)});
            return false;
        }
        if (!check.withoutOptional.isEmpty()) {
            qWarning().noquote() << "Loading" << name << "without its optional dependencies -"
                                 << check.withoutOptional;
            return core->loadModule(name, LoadPolicy::RequiredDeps);
        }
        return core->loadModule(name, LoadPolicy::RequiredAndOptional);
    };
    // First, and claimed as soon as it is up, before anything else could
    // call it. One Basecamp can't claim is unloaded: someone else may hold it.
    std::unique_ptr<IntentsModuleHost> intentsHost;
    if (hostProfile.intentsModule) {
        if (!loadChecked(QStringLiteral("intents_module"))) {
            qWarning() << "intents_module did not load; intents through it are off this session";
        } else {
            intentsHost = std::make_unique<IntentsModuleHost>(
                [api = &logosAPI](const QString& method, const QVariantList& args, IntentsModuleHost::Reply reply) {
                    LogosAPIClient* client = api->getClient(QStringLiteral("intents_module"));
                    if (!client) {
                        reply(QString());
                        return;
                    }
                    client->invokeRemoteMethodAsync(QStringLiteral("intents_module"), method, args,
                        LogosAPIClient::AsyncResultErrorCallback(
                            [reply](QVariant value, const logos::CallError& error) {
                                reply(error.ok() ? value.toString() : QString());
                            }),
                        Timeout(3000));
                });
            // The one wait on the module, before any window exists: what is
            // set up next depends on whether Basecamp is its presenter.
            auto claimed = std::make_shared<std::optional<bool>>();
            QEventLoop claiming;
            QPointer<QEventLoop> waiting(&claiming);
            intentsHost->claim([claimed, waiting](bool ok) {
                *claimed = ok;
                if (waiting) waiting->quit();
            });
            if (!claimed->has_value()) {
                QTimer::singleShot(10 * 1000, &claiming, &QEventLoop::quit);
                claiming.exec();
            }
            if (!claimed->value_or(false)) {
                qWarning() << "intents_module could not be claimed; unloading it, so intents "
                              "through it are off this session";
                core->unloadModule(QStringLiteral("intents_module"), /*withDependents=*/true);
                intentsHost.reset();
            }
        }
        hostProfile.intentsModule = intentsHost != nullptr;
    }

    bool loaded = loadChecked(QStringLiteral("package_manager"));

    if (loaded) {
        qInfo() << "package_manager module loaded by default.";
    } else {
        qWarning() << "Failed to load package_manager module by default.";
    }

    if (hostProfile.packageCatalog) {
        bool downloaderLoaded = loadChecked(QStringLiteral("package_downloader"));
        if (downloaderLoaded) {
            qInfo() << "package_downloader module loaded by default.";
        } else {
            qWarning() << "Failed to load package_downloader module by default.";
        }
    }

    // Log the initial loaded-module list.
    const QStringList modules = core->loadedModules();

    if (modules.isEmpty()) {
        qInfo() << "No modules loaded.";
    } else {
        qInfo() << "Currently loaded modules:";
        for (const QString& name : modules) {
            qInfo() << "  -" << name;
        }
        qInfo() << "Total modules:" << modules.size();
    }

    // Set application icon.
#ifdef Q_OS_LINUX
    // setDesktopFileName is required for Wayland compositors, which look up the
    // icon via the .desktop file name rather than honouring setWindowIcon().
    app.setDesktopFileName("logos-basecamp");
#endif
    app.setWindowIcon(QIcon(":/icons/logos.png"));

    // Don't quit when last window is closed (for system tray support)
    app.setQuitOnLastWindowClosed(false);

#ifdef Q_OS_UNIX
    installUnixSignalHandlers(app);
#endif

    // Create and show the main window. Heap-allocated so we can control
    // destruction ordering explicitly during shutdown (see below).
    auto mainWindow = std::make_unique<Window>(&logosAPI, core.get(), hostProfile, intentsHost.release());
    if (windowWidth > 0 || windowHeight > 0)
        mainWindow->setLaunchSize(windowWidth, windowHeight);
    mainWindow->show();

    // Tell the OS that `basecamp://` means this executable. This is what makes
    // the COLD path work — with nothing running, the OS looks up a command line
    // and launches it; the single-instance socket only ever covers the warm
    // path. A no-op on macOS, where Info.plist's CFBundleURLTypes does it.
    //
    // After show() so a first run does not pay for it before anything is on
    // screen, and because a failure here must not stop the app starting.
    if (hostProfile.registerUrlScheme && !SchemeRegistrar::registerScheme()) {
        qWarning() << "Failed to register the" << LinkUrl::scheme()
                   << "URL scheme; links will not open this app.";
    }

    // A second launch — with a URL or not — brings this window forward, so a
    // click that appears to do nothing at least produces motion. Same reason
    // Status calls makeStatusAppActive() on secondInstanceDetected.
    QObject::connect(guard.get(), &SingleInstanceGuard::secondInstanceDetected,
                     mainWindow.get(), [w = mainWindow.get()]() {
                         w->restoreWindow();
                     });

    // Bare `basecamp://` raises and nothing else, and a link that DOES carry an
    // intent raises before the consent dialog — the user clicked in a browser
    // and is looking at it, so a dialog on a window that never came forward is
    // worse than a window that then asks.
    mainWindow->setLinkRaiseHandler([w = mainWindow.get()]() {
        w->restoreWindow();
    });

#ifdef ENABLE_QML_INSPECTOR
    // Start QML Inspector server (controlled by QML_INSPECTOR_PORT env var, default 3768)
    InspectorServer::attach(mainWindow.get());
#endif

    // Run the application
    int result = app.exec();

    // Graceful teardown of the UI before QApplication is destroyed.
    //
    // On macOS, tearing down a QQuickWidget hierarchy crashes inside
    // QCocoaAccessibility::notifyAccessibilityUpdate: QQuickItem destructors
    // call setParentItem(nullptr) which triggers setEffectiveVisibleRecur(false),
    // which notifies the accessibility bridge about items whose backing
    // QObjects are already half-destroyed (null d_ptr → SIGSEGV).
    //
    // Hiding the window alone is insufficient — ~QQuickItem() unconditionally
    // calls setParentItem(nullptr), bypassing the widget visibility state.
    // The fix is to install a no-op accessibility update handler before
    // destroying the widget hierarchy, so the platform bridge is never invoked
    // on partially-destroyed objects.
    if (mainWindow) {
        mainWindow->hide();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();

        // Suppress accessibility notifications during destruction and the
        // subsequent deferred-delete drain. QQuickItem::~QQuickItem() →
        // setParentItem(nullptr) → setEffectiveVisibleRecur →
        // notifyAccessibilityUpdate will hit this no-op instead of the
        // Cocoa bridge. The handler stays suppressed through processEvents()
        // because deleteLater() work queued during destruction can also
        // trigger the same crash path.
        auto previousHandler = QAccessible::installUpdateHandler(
            [](QAccessibleEvent*) {});

        mainWindow.reset();

        // Drain remaining deferred work while the no-op handler is still active.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();

        // Restore the original handler now that all deferred work is done.
        QAccessible::installUpdateHandler(previousHandler);
    }

    // Cleanup logos core (plugins, modules, etc.). ~QtLogosCore calls
    // logos_core_cleanup(); this reset() is what pins it to exactly here,
    // before logosAPI is destroyed on the stack unwind.
    core.reset();

    // Flush final output, restore original stdout/stderr, and close the log file.
    LogosBasecampLog::LogSink::instance().stop();

    return result;
}
