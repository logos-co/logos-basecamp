#include "window.h"
#include "AccessPolicyOption.h"
#include "BuildInfo.h"
#include "ICoreRuntime.h"
#include "LogSink.h"
#include "LoggingConfig.h"
#include "LogosBasecampPaths.h"
#include "StandaloneMode.h"
#include "intents/IntentsModuleHost.h"
#include "intents/PresenterAnswer.h"
#include "links/LinkUrl.h"
#include "links/LinkUrlInbox.h"
#include "lcn/WorkerThreads.h"
#include "links/SchemeRegistrar.h"
#include "links/SingleInstanceGuard.h"
#include "BasecampEmbedder.h"
#include <lcn/qt/QmlOpenUrlRefusal.h>
#include <lcn/qt/TrustedDialog.h>
#include <lcn/qt/ViewLog.h>
#include "dialogs/TrustedDialogUtil.h"
#include <lcn/qt/ViewShortcuts.h>
#include <lcn/qt/ViewWindows.h>
#include <lcn/qt/ViewEnvironment.h>
#include <logos/installer/core/Trust.hpp>
#include "utils/BuiltInApps.h"
#include "utils/InstallTrust.h"
#include "utils/InstalledIntegrity.h"
#include "views/ShellViewHost.h"

#ifdef ENABLE_QML_INSPECTOR
#include "inspectorserver.h"
#endif

#ifdef Q_OS_MAC
#include "macWindowStyle.h"
#endif

#ifdef LOGOS_MOCK_BACKEND
#include "FixtureCoreRuntime.h"
#include "MockBackendFixture.h"
#else
#include "lcn/LcnCoreRuntime.h"
#endif

#include <QAccessible>
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QStyleHints>
#include <QTimer>

#include <iostream>
#include <memory>
#include <optional>

#ifdef Q_OS_UNIX
#include <QSocketNotifier>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifdef Q_OS_UNIX
static int gSignalFd[2] = {-1, -1};

static void unixSignalHandler(int)
{
    char a = 1;
    [[maybe_unused]] const ssize_t n = ::write(gSignalFd[0], &a, sizeof(a));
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
        [[maybe_unused]] const ssize_t n = ::read(gSignalFd[1], &tmp, sizeof(tmp));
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

namespace {
// Qt closes every window before it quits, and drops the Quit when one stays visible. The window takes a close for the X, which
// hides it or asks first [G1483]. So a Quit ends the event loop here, whoever sent it: a menu, a key, a signal, the system.
class QuitsWithoutClosing final : public QObject {
public:
    explicit QuitsWithoutClosing(Window* window) : QObject(window), m_window(window) { qApp->installEventFilter(this); }
    bool eventFilter(QObject* to, QEvent* event) override
    {
        if (to != qApp || event->type() != QEvent::Quit) return false;
        m_window->endForQuit();
        QCoreApplication::exit(0);
        return true;
    }

private:
    Window* const m_window;
};

// How long a quit waits for the threads beside the window (WorkerThreads.h): a package change, or a list that is being read.
constexpr int kQuitWorkerWaitMs = 120000;
}  // namespace

int main(int argc, char* argv[])
{
#ifdef Q_OS_UNIX
    // Prevent SIGPIPE termination when a daemon socket closes during shutdown or crash ([BC-C1], R1).
    ::signal(SIGPIPE, SIG_IGN);
#endif

    // First, before anything else of the guard library's: Basecamp's names (BasecampEmbedder.h).
    // The names freeze at their first read: a false here means the library read them first, and its lines
    // and refusals would name "this program" (Fable's review of the Q1 leftovers plan, section 3).
    if (!::lcn::qt::setEmbedderNames(basecampEmbedderNames()))
        qFatal("setEmbedderNames refused Basecamp's names: the library read its names before main set them");
    // Before any engine: nothing a person's shell carries widens what a view's QML reaches.
    ::lcn::qt::clearViewWideningVariables();
    // Before any engine: Qt.openUrlExternally answers false in every engine and thread (probe 2).
    ::lcn::qt::installQmlOpenUrlRefusal();

    // Disable on-disk QML bytecode cache so cross-version plugin upgrades never reuse stale .qmlc.
    qputenv("QML_DISABLE_DISK_CACHE", "1");

    if (!qEnvironmentVariableIsSet("QT_FORCE_STDERR_LOGGING"))
        qputenv("QT_FORCE_STDERR_LOGGING", "1");

    // Before anything uses ICU, and while there is one thread: it reads no table from a file, so no variable of the person's shell
    // can make two names look different that look alike (logos/installer/core/Trust.hpp). An archive in the folder that ICU_DATA
    // names still counts for a table that is not linked in; each ICU that Basecamp is given out with has them linked in.
    logos::trust::takeLinkedTables();

    // Before the application: a view's native menu would be an AppKit menu, which the window guard
    // below cannot see (lcn/qt/ViewWindows.h).
    ::lcn::qt::sandbox::refuseNativeMenus();

    QApplication app(argc, argv);
    // Before the first view: no view shows a window of its own over the shell's confirmations (design
    // note O13). The shell's windows are Qt Widgets, so it names none (lcn/qt/ViewWindows.h).
    ::lcn::qt::sandbox::refuseViewWindows();
    // Bind Stage-2's trusted-dialog hook to this process's LcnQt::guard_widgets image.
    logos::dialogs::setDefaultTrustDialogHook([](QDialog* dlg) -> void* {
        return ::lcn::qt::trustDialog(dlg);
    });
    // Right after the application: what a view logs is named, one line each, bounded, and never reads as
    // the shell's line (lcn/qt/ViewLog.h).
    ::lcn::qt::sandbox::installViewLog();
    // Before any QML loads: a view's QML shortcuts take no key from the shell's prompts, whatever their
    // context (lcn/qt/ViewShortcuts.h).
    if (!::lcn::qt::sandbox::installCombinedShortcutMatcher())
        qCritical() << "Basecamp: the shortcut matcher that keeps a view's shortcuts off the shell's prompts"
                       " is not in place (QtQuick.Templates loaded before it, or not at all)";

    LinkUrlInbox::installEventFilter(&app);

    app.setOrganizationName(QStringLiteral("Logos"));
    app.setApplicationName(QStringLiteral("LogosBasecamp"));
    app.styleHints()->setTabFocusBehavior(Qt::TabFocusAllControls);

    QString launchUri;
    bool forceNewInstance = false;
    LogosBasecamp::HostProfile hostProfile;
    int windowWidth = 0;
    int windowHeight = 0;

    // Node connection options (Managed Local / External Local / Remote Facades)
    QString externalSessionDir;
    QString nodeModeArg;
    QString remoteEndpointArg;
    QString remoteNodeNameArg;
    QString remoteRuntimeIdArg;
    bool developmentTrustArg = false;

    {
        QCommandLineParser parser;
        QCommandLineOption userDirOption({"u", "user-dir"},
            QStringLiteral("Override the data directory (isolates plugins, modules, module_data, logs)."),
            QStringLiteral("path"));
        parser.addOption(userDirOption);

        QCommandLineOption sessionDirOption(QStringLiteral("session-dir"),
            QStringLiteral("Attach to an already running local logosd session directory (External Local mode)."),
            QStringLiteral("path"));
        parser.addOption(sessionDirOption);

        QCommandLineOption nodeModeOption(QStringLiteral("node-mode"),
            QStringLiteral("Node connection mode: managed (default), external, or remote."),
            QStringLiteral("managed|external|remote"));
        parser.addOption(nodeModeOption);

        QCommandLineOption remoteEndpointOption(QStringLiteral("remote-endpoint"),
            QStringLiteral("Remote logosd endpoint host:port (when --node-mode remote)."),
            QStringLiteral("host:port"));
        parser.addOption(remoteEndpointOption);

        QCommandLineOption remoteNodeNameOption(QStringLiteral("remote-node-name"),
            QStringLiteral("Friendly name for the remote logosd node."),
            QStringLiteral("name"));
        parser.addOption(remoteNodeNameOption);

        QCommandLineOption remoteRuntimeIdOption(QStringLiteral("remote-runtime-id"),
            QStringLiteral("Remote logosd runtime instance UUID v4."),
            QStringLiteral("uuid"));
        parser.addOption(remoteRuntimeIdOption);

        QCommandLineOption developmentTrustOption(QStringLiteral("development-trust"),
            QStringLiteral("When Basecamp initializes a new node session, turn development trust on "
                           "(logosctl init --development). The node is then NON-PRODUCTION: packages "
                           "signed with development keys verify on it. Off unless given."));
        parser.addOption(developmentTrustOption);

        QCommandLineOption uriOption(QStringLiteral("uri"),
            QStringLiteral("A basecamp:// URL to open."),
            QStringLiteral("url"));
        parser.addOption(uriOption);

        QCommandLineOption newInstanceOption(QStringLiteral("new-instance"),
            QStringLiteral("Start even if another instance already owns this data directory."));
        parser.addOption(newInstanceOption);

        QCommandLineOption intentsAttentionOption(QStringLiteral("intents-attention"),
            QStringLiteral("How intents_module requests reach the user: bundled, interactive, or immediate."),
            QStringLiteral("bundled|interactive|immediate"));
        parser.addOption(intentsAttentionOption);

        QCommandLineOption moduleOption(QStringLiteral("module"),
            QStringLiteral("Run standalone with the apps in this install root."),
            QStringLiteral("path"));
        parser.addOption(moduleOption);

        QCommandLineOption modulesDirOption(QStringLiteral("modules-dir"),
            QStringLiteral("Standalone mode: extra modules directory."),
            QStringLiteral("dir"));
        parser.addOption(modulesDirOption);

        QCommandLineOption qmlSourceOption(QStringLiteral("qml-source"),
            QStringLiteral("Standalone mode: load <app>'s view from <dir> and hot-reload on save."),
            QStringLiteral("app=dir"));
        parser.addOption(qmlSourceOption);

        QCommandLineOption widthOption(QStringLiteral("width"),
            QStringLiteral("Initial window width."), QStringLiteral("px"));
        parser.addOption(widthOption);

        QCommandLineOption heightOption(QStringLiteral("height"),
            QStringLiteral("Initial window height."), QStringLiteral("px"));
        parser.addOption(heightOption);

        const QCommandLineOption helpOption = parser.addHelpOption();
        if (!parser.parse(app.arguments())) {
            std::cerr << parser.errorText().toStdString() << std::endl;
            return 1;
        }
        if (parser.isSet(helpOption))
            parser.showHelp(0);

        if (parser.isSet(userDirOption)) {
            const QString absUserDir = QFileInfo(parser.value(userDirOption)).absoluteFilePath();
            QFileInfo userDirInfo(absUserDir);
            if (userDirInfo.exists() && !userDirInfo.isDir()) {
                qCritical() << "The --user-dir path exists but is not a directory:" << absUserDir;
                return 1;
            }
            if (!userDirInfo.exists() && !QDir().mkpath(absUserDir)) {
                qCritical() << "Failed to create --user-dir directory:" << absUserDir;
                return 1;
            }
            qputenv("LOGOS_USER_DIR", absUserDir.toUtf8());
        }

        externalSessionDir = parser.value(sessionDirOption);
        nodeModeArg = parser.value(nodeModeOption);
        remoteEndpointArg = parser.value(remoteEndpointOption);
        remoteNodeNameArg = parser.value(remoteNodeNameOption);
        remoteRuntimeIdArg = parser.value(remoteRuntimeIdOption);
        developmentTrustArg = parser.isSet(developmentTrustOption);
        launchUri = parser.value(uriOption);
        forceNewInstance = parser.isSet(newInstanceOption);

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
        for (const QString& path : parser.values(modulesDirOption))
            if (failStandalone(LogosBasecamp::addStandaloneModulesDir(hostProfile, path))) return 1;
        for (const QString& path : parser.values(moduleOption))
            if (failStandalone(LogosBasecamp::addStandaloneModule(hostProfile, path))) return 1;
        for (const QString& arg : parser.values(qmlSourceOption))
            if (failStandalone(LogosBasecamp::addStandaloneQmlSource(hostProfile, arg))) return 1;

        if (parser.isSet(moduleOption)) {
            LogosBasecamp::applyStandaloneCapabilities(hostProfile);
            qInfo().noquote() << "Standalone mode — apps:" << hostProfile.appsToOpen.join(QStringLiteral(", "));
        }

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

    const QString sessionDir = LogosBasecampPaths::baseDirectory();

    auto guard = std::make_unique<SingleInstanceGuard>();
    if (!forceNewInstance
        && guard->acquire(sessionDir, launchUri) == SingleInstanceGuard::Secondary) {
#ifdef Q_OS_MAC
        macYieldActivationTo(guard->primaryPid());
#endif
        std::cerr << "Logos Basecamp is already running for "
                  << sessionDir.toStdString()
                  << "; asked it to come forward."
                  << (launchUri.isEmpty() ? "" : " The URL was handed over.")
                  << "\nUse --new-instance to start a second one anyway, or"
                     " --user-dir <path> for an isolated instance."
                  << std::endl;
        return 0;
    }

    if (!launchUri.isEmpty())
        LinkUrlInbox::instance().post(launchUri);

    QObject::connect(guard.get(), &SingleInstanceGuard::urlReceived,
                     &app, [](const QString& url) {
                         LinkUrlInbox::instance().post(url);
                     });

    const LogosBasecampLog::ConfigLoad config = LogosBasecampLog::loadConfig(sessionDir);

    LogosBasecampLog::LogSink::Options logOptions;
    logOptions.enabled = config.logging.enabled;
    logOptions.dir = config.logging.dir;
    logOptions.file = config.logging.file;
    logOptions.maxSizeMb = config.logging.maxSizeMb;
    logOptions.maxFiles = config.logging.maxFiles;
    logOptions.console = config.logging.console;
    const bool logStarted = LogosBasecampLog::LogSink::instance().start(logOptions);

    for (const QString& diagnostic : config.diagnostics)
        qWarning().noquote() << "Logging config:" << diagnostic;
    if (!logStarted) {
        qWarning().noquote() << "Could not open a log file under" << config.logging.dir
                             << "— continuing without file logs.";
    }

    LogosBasecampBuildInfo::logStartupBanner();
    qInfo().noquote() << "Base data directory:" << LogosBasecampPaths::baseDirectory();

    // The new files of views' saves that a crash left (QML surface design §3.8): only an instance that
    // holds the session directory (the single-instance guard) removes them. One started with
    // --new-instance, or a standalone run (several may share its folder), may be beside another that is
    // still saving, so it leaves them for the next start that holds the directory.
    static logos::views::SaveRecords saveRecords(sessionDir + QStringLiteral("/view-saves.json"));
    logos::views::SaveRecords::setShared(&saveRecords);
    if (!forceNewInstance) {
        for (const QString& removed : saveRecords.cleanupAtStart())
            qInfo().noquote() << "Removed the unfinished save" << removed;
    }

    std::unique_ptr<ICoreRuntime> core;
#ifdef LOGOS_MOCK_BACKEND
    MockBackendFixture::install();
    core = std::make_unique<FixtureCoreRuntime>(MockBackendFixture::resolvedFixturePath());
    (void)externalSessionDir;
    (void)nodeModeArg;
    (void)remoteEndpointArg;
    (void)remoteNodeNameArg;
    (void)remoteRuntimeIdArg;
    (void)developmentTrustArg;
#else
    logos::lcn::NodeConnectionConfig nodeConfig;
    nodeConfig.allowDevTrust = developmentTrustArg;
    if (!externalSessionDir.isEmpty()
        || nodeModeArg.compare(QLatin1String("external"), Qt::CaseInsensitive) == 0) {
        nodeConfig.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        nodeConfig.sessionDir = externalSessionDir.isEmpty() ? sessionDir : externalSessionDir;
    } else if (nodeModeArg.compare(QLatin1String("remote"), Qt::CaseInsensitive) == 0
               || !remoteEndpointArg.isEmpty()) {
        nodeConfig.mode = logos::lcn::NodeConnectionMode::RemoteFacades;
        nodeConfig.sessionDir = sessionDir;
        nodeConfig.remoteEndpoint = remoteEndpointArg;
        nodeConfig.remoteNodeName = remoteNodeNameArg;
        nodeConfig.remoteRuntimeId = remoteRuntimeIdArg;
    } else {
        nodeConfig.mode = logos::lcn::NodeConnectionMode::ManagedLocal;
        nodeConfig.sessionDir = sessionDir;
    }
    core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(nodeConfig));
#endif

    core->start();
    qInfo() << "Logos Core runtime started.";

    if (hostProfile.useUserModules) {
        for (const auto& copy : logos::builtin::setAsideFromCore(
                 *core, LogosBasecampPaths::modulesDirectory(), LogosBasecampPaths::setAsideDirectory())) {
            qWarning().noquote() << logos::builtin::setAsideMessage(copy);
            logos::integrity::addStartupNotice({logos::builtin::setAsideTitle(copy), copy.name,
                                                logos::builtin::setAsideMessage(copy)});
        }
    }

    std::unique_ptr<IntentsModuleHost> intentsHost;
#ifndef LOGOS_MOCK_BACKEND
    if (hostProfile.intentsModule) {
        auto* lcn = dynamic_cast<logos::lcn::LcnCoreRuntime*>(core.get());
        // [G967 on] The presenter's calls go to basecamp_shell's `intents` target, which daemon-config
        // `ui_views.intents` names; a node without it has no presenter here.
        if (lcn && lcn->shellHasTarget(QLatin1String(logos::lcn::kShellTargetIntents))) {
            intentsHost = std::make_unique<IntentsModuleHost>(
                [lcn](const QString& method, const QVariantList& args, IntentsModuleHost::Reply reply) {
                    auto finishJson = [&reply](const QVariantMap& map) {
                        reply(QString::fromUtf8(
                            QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact)));
                    };

                    // basecamp_shell's `ui_views.intents` grant names BuiltInPairs.h's kPresenterMethods
                    // (G985) and, with Fable's yes to the shell asking as itself, the requester
                    // methods invoke_intent and get_intent_result (S17, logosd's `requester_methods`).
                    // Without that grant the route refuses them, and the shell's asks fall back.
                    QString rpcMethod = method;
                    QVariantMap params;
                    if (method == QLatin1String("claim")) {
                        rpcMethod = QStringLiteral("register_presenter");
                        params.insert(QStringLiteral("display_name"), QStringLiteral("Logos Basecamp"));
                        params.insert(QStringLiteral("reserved_prefix"), QStringLiteral("basecamp."));
                    } else if (method == QLatin1String("declare_shell")) {
                        rpcMethod = QStringLiteral("register_presenter");
                        params.insert(QStringLiteral("display_name"), QStringLiteral("Logos Basecamp"));
                        params.insert(QStringLiteral("reserved_prefix"), QStringLiteral("basecamp."));
                        if (!args.isEmpty())
                            params.insert(QStringLiteral("secret"), args.at(0).toString());
                        if (args.size() > 1) {
                            const QJsonObject shell = QJsonDocument::fromJson(args.at(1).toString().toUtf8()).object();
                            QVariantList provides;
                            for (const QJsonValue& v : shell.value(QStringLiteral("provides")).toArray()) {
                                const QString n = v.isObject() ? v.toObject().value(QStringLiteral("intent")).toString()
                                                               : v.toString();
                                if (!n.isEmpty()) provides.append(n);
                            }
                            if (!provides.isEmpty()) params.insert(QStringLiteral("provides"), provides);
                            QVariantList uses;
                            for (const QJsonValue& v : shell.value(QStringLiteral("uses")).toArray()) {
                                const QString n = v.toString();
                                if (!n.isEmpty()) uses.append(n);
                            }
                            if (!uses.isEmpty()) params.insert(QStringLiteral("uses"), uses);
                        }
                    } else if (method == QLatin1String("set_installed")) {
                        // Packages in the LCN runtime register their own intent handlers; acknowledge shell sync cleanly.
                        finishJson({{QStringLiteral("ok"), true}});
                        return;
                    } else if (method == QLatin1String("next_work")) {
                        rpcMethod = QStringLiteral("list_pending_intents");
                        if (!args.isEmpty())
                            params.insert(QStringLiteral("secret"), args.at(0).toString());
                    } else if (method == QLatin1String("answer")) {
                        // An approval's data as `result_cbor`; a refusal's code and message
                        // (PresenterAnswer.h).
                        rpcMethod = QStringLiteral("respond_intent");
                        const QJsonObject ans = args.size() > 2
                            ? QJsonDocument::fromJson(args.at(2).toString().toUtf8()).object()
                            : QJsonObject{};
                        params = logos::intents::respondIntentParams(
                            args.size() > 1 ? args.at(1).toString() : QString(), ans);
                        if (!args.isEmpty())
                            params.insert(QStringLiteral("secret"), args.at(0).toString());
                    } else if (method == QLatin1String("shell_request")) {
                        // The shell's own request: the intent and its params (PresenterAnswer.h).
                        rpcMethod = QStringLiteral("invoke_intent");
                        const QVariantMap asked = args.size() > 2
                            ? QJsonDocument::fromJson(args.at(2).toString().toUtf8()).object().toVariantMap()
                            : QVariantMap{};
                        const auto p = logos::intents::invokeIntentParams(
                            args.size() > 1 ? args.at(1).toString() : QString(), asked);
                        if (!p) {
                            finishJson({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("bad_request")}});
                            return;
                        }
                        params = *p;
                    } else if (method == QLatin1String("link_request")) {
                        // A link (G1039): the shell's form with `from_link`, the only call that sets
                        // it (IntentsModuleHost::linkRequest, Fable's K3).
                        rpcMethod = QStringLiteral("invoke_intent");
                        const QVariantMap asked = args.size() > 2
                            ? QJsonDocument::fromJson(args.at(2).toString().toUtf8()).object().toVariantMap()
                            : QVariantMap{};
                        const auto p = logos::intents::invokeLinkParams(
                            args.size() > 1 ? args.at(1).toString() : QString(), asked);
                        if (!p) {
                            finishJson({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("bad_request")}});
                            return;
                        }
                        params = *p;
                    } else if (method == QLatin1String("request_result")) {
                        // Whether one of the shell's own requests is resolved yet, and its outcome.
                        rpcMethod = QStringLiteral("get_intent_result");
                        params.insert(QStringLiteral("handle"), args.value(0).toString());
                        params.insert(QStringLiteral("receipt"), args.value(1).toString());
                    } else if (method == QLatin1String("cancel_request")) {
                        // One of the shell's own requests, still pending as Basecamp quits.
                        rpcMethod = QStringLiteral("cancel_intent");
                        params.insert(QStringLiteral("handle"), args.value(0).toString());
                        params.insert(QStringLiteral("receipt"), args.value(1).toString());
                    } else {
                        for (int i = 0; i < args.size(); ++i)
                            params.insert(QStringLiteral("arg%1").arg(i), args.at(i));
                    }

                    QString err;
                    QVariantMap res = lcn->callShellTarget(
                        QLatin1String(logos::lcn::kShellTargetIntents), rpcMethod, params, &err);
                    const bool asking = method == QLatin1String("shell_request")
                        || method == QLatin1String("link_request")
                        || method == QLatin1String("request_result");
                    // No answer of the module's, a route's refusal (no grant) included: what asked falls back.
                    if (!err.isEmpty()) {
                        if (asking)
                            qWarning().noquote() << "intents_module:" << rpcMethod << "got no answer:" << err;
                        reply(QString());
                        return;
                    }
                    if (res.contains(QStringLiteral("failure"))) {
                        reply(logos::intents::refusalJson(res.value(QStringLiteral("failure")).toMap()));
                        return;
                    }
                    if (method == QLatin1String("next_work")) {
                        // Its records with their byte strings as text (PresenterAnswer.h).
                        QJsonObject out{{QStringLiteral("ok"), true},
                                        {QStringLiteral("items"),
                                         logos::intents::pendingItemsJson(res.value(QStringLiteral("items")).toList())}};
                        reply(QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact)));
                        return;
                    }
                    if (method == QLatin1String("request_result")) {
                        QJsonObject out = logos::intents::requestResultJson(res);
                        out.insert(QStringLiteral("ok"), true);
                        reply(QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact)));
                        return;
                    }
                    if ((method == QLatin1String("claim") || method == QLatin1String("declare_shell"))
                        && res.contains(QStringLiteral("secret"))) {
                        res.insert(QStringLiteral("ok"), true);
                    } else if (method == QLatin1String("answer")) {
                        res.insert(QStringLiteral("ok"), res.value(QStringLiteral("accepted"), true).toBool());
                    } else if ((method == QLatin1String("shell_request") || method == QLatin1String("link_request"))
                               && res.contains(QStringLiteral("handle"))) {
                        res.insert(QStringLiteral("ok"), true);
                    }
                    finishJson(res);
                });

            auto claimed = std::make_shared<std::optional<bool>>();
            QEventLoop claiming;
            QPointer<QEventLoop> waiting(&claiming);
            intentsHost->claim([claimed, waiting](bool ok) {
                *claimed = ok;
                if (waiting) waiting->quit();
            });
            if (!claimed->has_value()) {
                QTimer::singleShot(5000, &claiming, &QEventLoop::quit);
                claiming.exec();
            }
            if (!claimed->value_or(false)) {
                qWarning() << "intents_module could not be claimed; disabling intents_module bridge for this session";
                intentsHost.reset();
            }
        }
        hostProfile.intentsModule = intentsHost != nullptr;
    }
#else
    hostProfile.intentsModule = false;
#endif

    const QStringList modules = core->loadedModules();
    if (modules.isEmpty()) {
        qInfo() << "No modules loaded.";
    } else {
        qInfo() << "Currently loaded modules:" << modules.join(QStringLiteral(", "));
    }

#ifdef Q_OS_LINUX
    app.setDesktopFileName(QStringLiteral("logos-basecamp"));
#endif
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/logos.png")));
    app.setQuitOnLastWindowClosed(false);

#ifdef Q_OS_UNIX
    installUnixSignalHandlers(app);
#endif

    auto mainWindow = std::make_unique<Window>(core.get(), hostProfile, intentsHost.release());
    if (windowWidth > 0 || windowHeight > 0)
        mainWindow->setLaunchSize(windowWidth, windowHeight);
    new QuitsWithoutClosing(mainWindow.get());
    mainWindow->show();

    if (hostProfile.registerUrlScheme && !SchemeRegistrar::registerScheme()) {
        qWarning() << "Failed to register the" << LinkUrl::scheme()
                   << "URL scheme; links will not open this app.";
    }

    QObject::connect(guard.get(), &SingleInstanceGuard::secondInstanceDetected,
                     mainWindow.get(), [w = mainWindow.get()]() {
                         w->restoreWindow();
                     });

    mainWindow->setLinkRaiseHandler([w = mainWindow.get()]() {
        w->restoreWindow();
    });

#ifdef ENABLE_QML_INSPECTOR
    InspectorServer::attach(mainWindow.get());
#endif

    const int result = app.exec();

    if (mainWindow) mainWindow->hide();
    // A store step or an uninstall the person approved finishes before what it calls goes (Fable's
    // smaller point on 70b4d0a): each step's own deadlines bound it. One still running after the
    // wait keeps the runtime alive (it is not freed under the thread), at the cost of not draining
    // a managed logosd.
    const bool workersEnded = logos::lcn::workers::waitAll(kQuitWorkerWaitMs);
    if (!workersEnded)
        qWarning().noquote() << "Quitting with" << logos::lcn::workers::running()
                             << "package change(s) or reading(s) still running; Logos Core is left as it is";

    if (mainWindow) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();

        auto previousHandler = QAccessible::installUpdateHandler([](QAccessibleEvent*) {});
        mainWindow.reset();

        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
        QAccessible::installUpdateHandler(previousHandler);
    }

    // Drain managed logosd cleanly so zero orphan logos-module-host processes remain.
    if (workersEnded) core.reset();
    else (void)core.release();

    LogosBasecampLog::LogSink::instance().stop();
    return result;
}
