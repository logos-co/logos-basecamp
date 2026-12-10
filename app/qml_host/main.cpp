// basecamp-qml-host — Linux out-of-process QML view host (§1B.2).
//
// Runs a single UI app's pure QML view inside an isolated Qt6 process:
//   - Connects to parent Logos Basecamp over an inherited socketless
//     `WAYLAND_SOCKET=<fd>` (`QT_QPA_PLATFORM=wayland`, `wl_shm` software mode
//     by default or GPU mode when explicitly enabled).
//   - Instantiates `QmlSandbox` + `LogosQmlBridge` v2 over the inherited view connection
//     (`--view-fd`) to the app's own view instance ([G967 on]): its one
//     target is the app's backend, and it names no app, module or instance. The shell greeted it
//     and checked the instance and its target before this process existed (G974 rule 2), so this
//     process sends no hello and never chooses a role. It is given no socket path and opens none;
//     passive asset packages get no connection.
//   - Asks the shell for a file pick over the control channel (`PICK`); the shell passes the
//     picked file to the view instance and answers with its `file_id` (`PICKED`), which the view
//     reads through its own connection. It never sees a path or a descriptor of the file.
//   - Gives the view `Logos.View` beside the old bridge (QML surface design, step 1). Its `Host`
//     goes to the shell over the same channel (views/HostControlFrames.h); the shell decides whether
//     the view is in front (`ACTIVE`, shown as Host.active) and answers each request.
//   - Applies optional Linux Landlock + `PR_SET_NO_NEW_PRIVS` confinement when
//     `BASECAMP_QML_HOST_SANDBOX=1` (gracefully handling outer container/Nix
//     sandboxes where nested Landlock may return ENOSYS/EOPNOTSUPP/EPERM).
//   - Answers parent heartbeat `PING:<seq>:<word>` messages, echoed, directly on the Qt GUI
//     event loop (`--control-fd`) alongside Wayland `xdg_wm_base.ping`, so a
//     hostile QML `while(true){}` freezes only this child process while parent
//     Logos Basecamp detects the hang within ~2 s and recovers cleanly.

#include "LogosIntent.h"
#include "LogosIntentRouter.h"
#include "LogosQmlBridge.h"
#include "qml_host/ControlHostServices.h"
#include "views/HostControlFrames.h"
#include "restricted/QmlSandbox.h"
#include "restricted/SandboxImages.h"
#include "restricted/QmlOpenUrlRefusal.h"
#include "restricted/ViewEnvironment.h"

#include <logos/qt/contract_desc.hpp>
#include <logos/qt/ui_view_client.hpp>
#include <logos/qt/view/context.hpp>
#include <logos/qt/view/surface.hpp>

#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QPointer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickView>
#include <QSocketNotifier>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#if __has_include(<linux/landlock.h>)
#include <linux/landlock.h>
#define BASECAMP_HAS_LINUX_LANDLOCK 1
#endif
#endif

namespace {

#ifdef Q_OS_LINUX

// Set once a line did not go whole: part of it may be in the socket, so nothing may follow it.
bool g_controlBroken = false;

// The host's one writer of its control descriptor (Fable's Q3/Q9 addendum): it dropped the rest of a
// line on a full socket, so the next line joined the cut one. Now a line goes whole, through the
// shell's own writer (frames::writeWhole), waiting for room up to kWriteWaitMs for that line [IMPL];
// or the channel is broken, nothing more is written, and the host quits (the shell then sees its
// view host go). The host writes little: to fill the socket the shell must stop reading for that long
// while the host writes on.
void sendControlLine(int fd, const QString& line) {
    if (fd < 0 || g_controlBroken) return;
    QString sanitized = line;
    sanitized.replace(QLatin1Char('\r'), QLatin1Char(' '));
    sanitized.replace(QLatin1Char('\n'), QLatin1Char(' '));
    const QByteArray bytes = sanitized.toUtf8() + '\n';
    namespace frames = logos::views::frames;
    int wait = frames::kWriteWaitMs;
    const frames::Write written = frames::writeWhole(fd, reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                                     static_cast<std::size_t>(bytes.size()), wait);
    if (written == frames::Write::Written) return;
    g_controlBroken = true;
    std::fprintf(stderr, "basecamp-qml-host: %s; quitting\n",
                 written == frames::Write::Gone ? "the shell closed the control channel"
                                                : "the shell did not take a control line within 2 s");
    if (QCoreApplication* app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
}

#ifdef BASECAMP_HAS_LINUX_LANDLOCK
int landlockCreateRuleset(const struct landlock_ruleset_attr* attr, std::size_t size, std::uint32_t flags) {
    return static_cast<int>(::syscall(SYS_landlock_create_ruleset, attr, size, flags));
}

int landlockAddRule(int rulesetFd, enum landlock_rule_type type, const void* ruleAttr, std::uint32_t flags) {
    return static_cast<int>(::syscall(SYS_landlock_add_rule, rulesetFd, type, ruleAttr, flags));
}

int landlockRestrictSelf(int rulesetFd, std::uint32_t flags) {
    return static_cast<int>(::syscall(SYS_landlock_restrict_self, rulesetFd, flags));
}

void allowLandlockPath(int rulesetFd, const QString& path, std::uint64_t access) {
    if (path.isEmpty()) return;
    const QByteArray encoded = QFile::encodeName(path);
    const int fd = ::open(encoded.constData(), O_PATH | O_CLOEXEC);
    if (fd < 0) return;
    struct landlock_path_beneath_attr attr {};
    attr.allowed_access = access;
    attr.parent_fd = fd;
    (void)landlockAddRule(rulesetFd, LANDLOCK_RULE_PATH_BENEATH, &attr, 0);
    ::close(fd);
}
#endif  // BASECAMP_HAS_LINUX_LANDLOCK

// [G967 on] The process's own optional Landlock layer. The confinement that makes a view host
// safe for an app the operator did not mark in-process is applied by the shell when it starts
// this process, through core's sandbox library (WaylandProcessQmlSurface::confinementAvailable);
// this layer is no substitute.
void applyOptionalLinuxSandbox(const QString& installDir,
                               const QString& appLibDir,
                               bool gpuMode) {
    if (qEnvironmentVariableIntValue("BASECAMP_QML_HOST_SANDBOX") != 1) {
        return;
    }

    if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        qWarning() << "basecamp-qml-host: PR_SET_NO_NEW_PRIVS failed:" << std::strerror(errno);
    }

#ifdef BASECAMP_HAS_LINUX_LANDLOCK
    const int abi = landlockCreateRuleset(nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 0) {
        qInfo() << "basecamp-qml-host: Landlock unavailable in this environment ("
                << std::strerror(errno) << "); continuing with PR_SET_NO_NEW_PRIVS + QmlSandbox";
        return;
    }

    const std::uint64_t readOnlyAccess =
        LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
    const std::uint64_t rwAccess =
        readOnlyAccess | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_MAKE_REG |
        LANDLOCK_ACCESS_FS_REMOVE_FILE;

    struct landlock_ruleset_attr attr {};
    attr.handled_access_fs =
        LANDLOCK_ACCESS_FS_EXECUTE |
        LANDLOCK_ACCESS_FS_WRITE_FILE |
        LANDLOCK_ACCESS_FS_READ_FILE |
        LANDLOCK_ACCESS_FS_READ_DIR |
        LANDLOCK_ACCESS_FS_REMOVE_DIR |
        LANDLOCK_ACCESS_FS_REMOVE_FILE |
        LANDLOCK_ACCESS_FS_MAKE_CHAR |
        LANDLOCK_ACCESS_FS_MAKE_DIR |
        LANDLOCK_ACCESS_FS_MAKE_REG |
        LANDLOCK_ACCESS_FS_MAKE_SOCK |
        LANDLOCK_ACCESS_FS_MAKE_FIFO |
        LANDLOCK_ACCESS_FS_MAKE_BLOCK |
        LANDLOCK_ACCESS_FS_MAKE_SYM;

    const int rulesetFd = landlockCreateRuleset(&attr, sizeof(attr), 0);
    if (rulesetFd < 0) {
        qInfo() << "basecamp-qml-host: landlock_create_ruleset skipped:" << std::strerror(errno);
        return;
    }

    // Verified read-only QML root & vetted Logos.* QML libs
    allowLandlockPath(rulesetFd, installDir, readOnlyAccess);
    if (!appLibDir.isEmpty()) {
        allowLandlockPath(rulesetFd, appLibDir, readOnlyAccess);
    }
    // System / Nix shared libraries & Qt QML plugins (read-only + execute)
    const std::uint64_t rxAccess = readOnlyAccess | LANDLOCK_ACCESS_FS_EXECUTE;
    for (const char* sysDir : {"/nix/store", "/usr", "/lib", "/lib64", "/etc/fonts", "/etc/ld.so.cache", "/proc/self"}) {
        allowLandlockPath(rulesetFd, QString::fromLatin1(sysDir), rxAccess);
    }
    // Minimal device nodes
    for (const char* devPath : {"/dev/null", "/dev/zero", "/dev/urandom"}) {
        allowLandlockPath(rulesetFd, QString::fromLatin1(devPath), readOnlyAccess | LANDLOCK_ACCESS_FS_WRITE_FILE);
    }
    if (gpuMode) {
        allowLandlockPath(rulesetFd, QStringLiteral("/dev/dri"), readOnlyAccess | LANDLOCK_ACCESS_FS_WRITE_FILE);
    }
    // Optional private XDG_RUNTIME_DIR for wl_shm fallback buffers
    const QString xdgRuntime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!xdgRuntime.isEmpty()) {
        allowLandlockPath(rulesetFd, xdgRuntime, rwAccess);
    }

    if (landlockRestrictSelf(rulesetFd, 0) != 0) {
        qInfo() << "basecamp-qml-host: landlock_restrict_self skipped ("
                << std::strerror(errno) << "); outer sandbox/kernel may restrict nested Landlock";
    } else {
        qInfo() << "basecamp-qml-host: Landlock ABI v" << abi << "+ PR_SET_NO_NEW_PRIVS active";
    }
    ::close(rulesetFd);
#else
    (void)installDir;
    (void)appLibDir;
    (void)gpuMode;
#endif  // BASECAMP_HAS_LINUX_LANDLOCK
}

// The view's intents in this process: the file pick goes to the shell over the control channel
// (`PICK:<seq>:<base64 JSON {title, filter}>`, answered `PICKED:<seq>:<base64 JSON {fileId,
// filename, totalBytes}>` or `PICK_FAILED:<seq>:<code>`); every other intent is unavailable here.
class ControlIntentRouter final : public LogosIntentRouter {
public:
    explicit ControlIntentRouter(int controlFd) : m_fd(controlFd) {}

    void routeIntent(LogosQmlBridge* from, const QString& requestId, const QString& intent,
                     const QVariantMap& params) override {
        if (!from) return;
        if (intent != QLatin1String("pickFile") && intent != QLatin1String("basecamp.files.pick")) {
            from->deliverIntentResult(requestId,
                                      logos::intent::makeEnvelope(false, QVariant(), logos::intent::errUnavailable()));
            return;
        }
        if (m_fd < 0) {
            from->deliverIntentResult(requestId,
                                      logos::intent::makeEnvelope(false, QVariant(), logos::intent::errUnavailable()));
            return;
        }
        const quint64 seq = ++m_seq;
        m_pending.insert(seq, Pending{from, requestId});
        const QJsonObject ask{
            {QStringLiteral("title"), params.value(QStringLiteral("title")).toString()},
            {QStringLiteral("filter"), params.value(QStringLiteral("filter")).toString()},
        };
        sendControlLine(m_fd, QStringLiteral("PICK:%1:%2").arg(seq).arg(QString::fromLatin1(
                                  QJsonDocument(ask).toJson(QJsonDocument::Compact).toBase64())));
    }

    void routeIntentResponse(LogosQmlBridge*, const QString&, bool, const QVariant&, const QString&) override {
        // This host provides no intents; an answer from the view has nobody to reach.
    }

    void intentsAbandoned(LogosQmlBridge* from, const QStringList& requestIds) override {
        for (auto it = m_pending.begin(); it != m_pending.end();) {
            if (it->bridge == from && requestIds.contains(it->requestId))
                it = m_pending.erase(it);
            else
                ++it;
        }
    }

    void bridgeDestroyed(LogosQmlBridge* bridge) override {
        for (auto it = m_pending.begin(); it != m_pending.end();) {
            if (it->bridge == bridge)
                it = m_pending.erase(it);
            else
                ++it;
        }
    }

    // True when `line` was a pick's answer.
    bool handleControlLine(const QString& line) {
        const bool picked = line.startsWith(QLatin1String("PICKED:"));
        const bool failed = line.startsWith(QLatin1String("PICK_FAILED:"));
        if (!picked && !failed) return false;
        const QString rest = line.mid(picked ? 7 : 12);
        const qsizetype colon = rest.indexOf(QLatin1Char(':'));
        bool ok = false;
        const quint64 seq = rest.left(colon < 0 ? rest.size() : colon).toULongLong(&ok);
        if (!ok) return true;
        const auto it = m_pending.find(seq);
        if (it == m_pending.end()) return true;
        const Pending p = it.value();
        m_pending.erase(it);
        if (!p.bridge) return true;
        const QString payload = colon < 0 ? QString() : rest.mid(colon + 1);
        if (picked) {
            const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromBase64(payload.toLatin1()));
            if (doc.isObject()) {
                p.bridge->deliverIntentResult(p.requestId,
                                              logos::intent::makeEnvelope(true, doc.object().toVariantMap(), QString()));
                return true;
            }
            p.bridge->deliverIntentResult(p.requestId,
                                          logos::intent::makeEnvelope(false, QVariant(), logos::intent::errFailed()));
            return true;
        }
        p.bridge->deliverIntentResult(
            p.requestId, logos::intent::makeEnvelope(false, QVariant(), logos::intent::normalizeError(false, payload)));
        return true;
    }

private:
    struct Pending {
        LogosQmlBridge* bridge = nullptr;
        QString requestId;
    };
    int m_fd = -1;
    quint64 m_seq = 0;
    QHash<quint64, Pending> m_pending;
};

#endif  // Q_OS_LINUX

}  // namespace

int main(int argc, char* argv[]) {
#ifdef Q_OS_LINUX
    ::signal(SIGPIPE, SIG_IGN);
    // Automatically terminate if the parent Logos Basecamp process dies violently.
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
    // Before any engine: nothing the environment carries widens what the view's QML reaches.
    logos::restricted::clearViewWideningVariables();
    // Before any engine: Qt.openUrlExternally answers false in every engine and thread (probe 2).
    logos::restricted::installQmlOpenUrlRefusal();

    QGuiApplication app(argc, argv);
    // The style the shell sets (MainContainer), and the one the sandbox's list admits (F10): its folders
    // are on it as QtQuick.Controls' own, a platform style's (Fusion, macOS) are not.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QCoreApplication::setApplicationName(QStringLiteral("basecamp-qml-host"));
    QCoreApplication::setOrganizationName(QStringLiteral("Logos"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Logos Basecamp out-of-process QML view host"));
    parser.addHelpOption();

    QCommandLineOption appNameOpt(QStringLiteral("app-name"), QStringLiteral("UI app identifier"), QStringLiteral("name"));
    QCommandLineOption installDirOpt(QStringLiteral("install-dir"), QStringLiteral("Verified app root dir"), QStringLiteral("dir"));
    QCommandLineOption qmlOpt(QStringLiteral("qml"), QStringLiteral("Entry QML file path"), QStringLiteral("path"));
    QCommandLineOption appLibDirOpt(QStringLiteral("app-lib-dir"), QStringLiteral("Vetted Logos QML lib dir"), QStringLiteral("dir"));
    QCommandLineOption backendOpt(QStringLiteral("backend-module"), QStringLiteral("The backend's module name, as the view's QML names it"), QStringLiteral("module"));
    QCommandLineOption viewFdOpt(QStringLiteral("view-fd"), QStringLiteral("Inherited view connection to the app's view instance"), QStringLiteral("fd"), QStringLiteral("-1"));
    QCommandLineOption schemaOpt(QStringLiteral("schema"), QStringLiteral("Verified .lcnbd schema path"), QStringLiteral("path"));
    QCommandLineOption prefetchOpt(QStringLiteral("prefetch-model"), QStringLiteral("Model to prefetch"), QStringLiteral("model"));
    QCommandLineOption widthOpt(QStringLiteral("width"), QStringLiteral("Initial width"), QStringLiteral("px"), QStringLiteral("800"));
    QCommandLineOption heightOpt(QStringLiteral("height"), QStringLiteral("Initial height"), QStringLiteral("px"), QStringLiteral("600"));
    QCommandLineOption controlFdOpt(QStringLiteral("control-fd"), QStringLiteral("Inherited control socket fd"), QStringLiteral("fd"), QStringLiteral("-1"));

    parser.addOptions({
        appNameOpt, installDirOpt, qmlOpt, appLibDirOpt,
        backendOpt, viewFdOpt, schemaOpt,
        prefetchOpt, widthOpt, heightOpt, controlFdOpt,
    });
    parser.process(app);

    const QString appName = parser.value(appNameOpt);
    const QString qmlPath = parser.value(qmlOpt);
    const QString installDir = parser.isSet(installDirOpt)
                                   ? parser.value(installDirOpt)
                                   : QFileInfo(qmlPath).absolutePath();
    const QString appLibDir = parser.value(appLibDirOpt);
    const QString backendModule = parser.value(backendOpt);
    const int viewFd = parser.value(viewFdOpt).toInt();
    const QString schemaPath = parser.value(schemaOpt);
    const QStringList prefetchModels = parser.values(prefetchOpt);
    const int initWidth = qMax(64, parser.value(widthOpt).toInt());
    const int initHeight = qMax(64, parser.value(heightOpt).toInt());
    const int controlFd = parser.value(controlFdOpt).toInt();

#ifndef Q_OS_LINUX
    Q_UNUSED(controlFd);
    Q_UNUSED(viewFd);
    qCritical() << "basecamp-qml-host is only supported on Linux";
    return 1;
#else
    if (controlFd >= 0) {
        const int fl = ::fcntl(controlFd, F_GETFL, 0);
        if (fl >= 0) ::fcntl(controlFd, F_SETFL, fl | O_NONBLOCK);
    }

    auto failAndExit = [&](const QString& msg) -> int {
        qCritical().noquote() << "basecamp-qml-host:" << msg;
        sendControlLine(controlFd, QStringLiteral("ERROR:") + msg);
        return 1;
    };

    if (appName.isEmpty() || qmlPath.isEmpty() || !QFileInfo::exists(qmlPath)) {
        return failAndExit(QStringLiteral("Missing or invalid --app-name / --qml path"));
    }

    if (viewFd >= 0) ::fcntl(viewFd, F_SETFD, FD_CLOEXEC);
    if (backendModule.isEmpty() && viewFd >= 0) {
        // A passive asset package gets no connection; one it was given anyway is closed unused.
        ::close(viewFd);
    }

    const bool gpuMode = (qEnvironmentVariableIntValue("BASECAMP_QML_HOST_GPU") == 1);

    auto* bridge = new LogosQmlBridge(&app);
    ControlIntentRouter intentRouter(controlFd);
    bridge->setIntentRouter(&intentRouter);
    logos::views::ControlHostServices hostServices(
        [controlFd](const QString& line) { sendControlLine(controlFd, line); });
    std::shared_ptr<const logos::qt::view::Surface> viewSurface;
    QPointer<logos::qt::view::ViewContext> viewContext;
    std::shared_ptr<logos::qt::uiview::RouteSession> routeSession;
    std::shared_ptr<logos::qt::ContractDescription> contractDesc;

    if (!backendModule.isEmpty()) {
        if (viewFd < 0) {
            return failAndExit(QStringLiteral("No view connection (--view-fd) for %1").arg(backendModule));
        }
        std::vector<std::uint8_t> schemaBytes;
        if (!schemaPath.isEmpty() && QFileInfo::exists(schemaPath)) {
            QFile sf(schemaPath);
            if (sf.open(QIODevice::ReadOnly)) {
                const QByteArray raw = sf.readAll();
                schemaBytes.assign(reinterpret_cast<const std::uint8_t*>(raw.constData()),
                                   reinterpret_cast<const std::uint8_t*>(raw.constData()) + raw.size());
                auto parsed = logos::qt::ContractDescription::parse_lcnbd(schemaBytes);
                if (!parsed) {
                    return failAndExit(QStringLiteral("Failed to parse schema %1: %2")
                                           .arg(schemaPath, QString::fromStdString(parsed.error())));
                }
                contractDesc = std::move(*parsed);
            }
        }

        // The shell greeted this connection and checked the instance, its one target and the
        // target's contract root; it is resumed here with no hello.
        std::string err;
        routeSession = logos::qt::uiview::resumeViewSession(viewFd, &err, /*verifyPeer=*/true);
        if (!routeSession) {
            return failAndExit(QStringLiteral("Failed to open the view connection for %1: %2")
                                   .arg(backendModule, QString::fromStdString(err)));
        }

        if (contractDesc) {
            bridge->registerViewModule(backendModule, routeSession, contractDesc, prefetchModels);
            if (appName != backendModule) {
                bridge->registerViewModuleAlias(appName, backendModule);
            }
            auto built = logos::qt::view::Surface::build(contractDesc);
            if (built) {
                viewSurface = *built;
            } else {
                qWarning().noquote() << "basecamp-qml-host:" << appName
                                     << "has no Logos.View: its contract has no surface:"
                                     << QString::fromStdString(built.error());
            }
        }
    }

    // Optional Landlock + PR_SET_NO_NEW_PRIVS (applied after the view connection is greeted and
    // before any untrusted QML is parsed; the connection was inherited, so no socket directory is
    // in the ruleset).
    applyOptionalLinuxSandbox(installDir, appLibDir, gpuMode);

    // Q1 (Fable's QML step 1 review): the view host takes the route session's end itself, as the
    // in-process surface does: `Backend.stopped` in the view's context, the old bridge told, and
    // BACKEND_CRASHED once. The session has one end callback; the old bridge took it in
    // registerViewModule, and this replaces it.
    bool backendGoneReported = false;
    const auto reportBackendGone = [&backendGoneReported, controlFd] {
        if (backendGoneReported) return;
        backendGoneReported = true;
        sendControlLine(controlFd, QStringLiteral("BACKEND_CRASHED"));
    };
    QObject::connect(bridge, &LogosQmlBridge::viewModuleCrashed, &app, [&reportBackendGone](const QString&) {
        reportBackendGone();
    });
    if (routeSession) {
        routeSession->setSessionEndedCallback([&](std::uint8_t code, std::string_view msg) {
            const QString message = QString::fromUtf8(msg.data(), qsizetype(msg.size()));
            // From the connection's thread; the callback is cleared before main's locals go.
            QMetaObject::invokeMethod(
                &app,
                [&, code, message] {
                    // [IMPL] UNAVAILABLE, as in InProcessQmlSurface::backendSessionEnded.
                    const QString text = QStringLiteral("the backend stopped (its route ended, code %1%2)")
                                             .arg(code)
                                             .arg(message.isEmpty() ? QString() : QStringLiteral(": ") + message);
                    if (viewContext) viewContext->backendStopped(QStringLiteral("UNAVAILABLE"), text);
                    if (bridge->hasViewModule(backendModule)) bridge->notifyViewModuleCrashed(backendModule);
                    reportBackendGone();
                },
                Qt::QueuedConnection);
        });
    }

    QQuickView view;
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.setTitle(appName);
    view.resize(initWidth, initHeight);

    // Control socket reader on the Qt GUI thread: handles PING -> PONG, RESIZE, QUIT.
    // Because this runs strictly on the main GUI thread, a hostile QML `while(true){}`
    // wedges this notifier immediately and triggers parent Basecamp's 2-second watchdog.
    // Read into a buffer the reader owns, so a `HOST_SECRET` frame is never copied into a Qt string
    // and is wiped where it lies (views/HostControlFrames.h; §3.9 point 4).
    logos::views::ControlReader ctrlReader;
    std::unique_ptr<QSocketNotifier> ctrlNotifier;
    if (controlFd >= 0) {
        ctrlNotifier = std::make_unique<QSocketNotifier>(controlFd, QSocketNotifier::Read);
        QObject::connect(ctrlNotifier.get(), &QSocketNotifier::activated, &app, [&]() {
            bool quit = false;
            const auto onLine = [&](const QString& line) {
                if (quit) return;
                if (intentRouter.handleControlLine(line) || hostServices.handleLine(line)) {
                    return;
                } else if (line.startsWith(QLatin1String("ACTIVE:"))) {
                    // Shown as Host.active only: the shell answers each request itself.
                    if (viewContext) viewContext->setActive(line.mid(7) == QLatin1String("1"));
                } else if (line.startsWith(QLatin1String("PING:"))) {
                    // Echoed as sent: the shell's number and random word (`PING:<seq>:<word>`).
                    sendControlLine(controlFd, QStringLiteral("PONG:") + line.mid(5));
                } else if (line.startsWith(QLatin1String("RESIZE:"))) {
                    const QStringList parts = line.mid(7).split(QLatin1Char(':'));
                    if (parts.size() == 2) {
                        const int w = parts[0].toInt();
                        const int h = parts[1].toInt();
                        if (w >= 16 && h >= 16) view.resize(w, h);
                    }
                } else if (line == QLatin1String("QUIT")) {
                    quit = true;
                }
            };
            const auto onSecret = [&](quint64 seq, const std::uint8_t* data, std::size_t size) {
                hostServices.takeSecret(seq, data, size);
            };
            const auto broken = [&](const QString& why) {
                ctrlNotifier->setEnabled(false);
                hostServices.failPending(why);
                qCritical().noquote() << "basecamp-qml-host:" << why;
                app.exit(4);
            };
            while (!quit) {
                const auto got = ctrlReader.readFrom(controlFd);
                if (got == logos::views::ControlReader::Read::Some) {
                    if (!ctrlReader.drain(onLine, onSecret))
                        return broken(QStringLiteral("the shell sent a secret frame that cannot be taken"));
                    continue;
                }
                if (got == logos::views::ControlReader::Read::End) {
                    // Parent closed control pipe -> exit cleanly with zero orphans.
                    ctrlNotifier->setEnabled(false);
                    hostServices.failPending(QStringLiteral("the shell closed the control channel"));
                    app.quit();
                    return;
                }
                if (got == logos::views::ControlReader::Read::Overflow)
                    return broken(QStringLiteral("the shell sent more than a control frame holds"));
                break;  // nothing more to read now
            }
            if (quit) app.quit();
        });
    }

    auto mountQml = [&]() {
        if (QQmlEngine* engine = view.engine()) {
            ::QmlSandbox::configure(engine, installDir, qmlPath, appLibDir, appName);
            engine->setBaseUrl(QUrl::fromLocalFile(installDir + QLatin1Char('/')));
            // The view host's process is the view's alone, but it holds to the same rule
            // (QmlSandbox.h): a refused Qt module already loaded would import past the sandbox.
            if (const QStringList inProcess = ::QmlSandbox::refusedModulesInProcess(engine);
                !inProcess.isEmpty()) {
                sendControlLine(controlFd, QStringLiteral("ERROR:the view host has loaded %1, which no view may use")
                                               .arg(inProcess.join(QStringLiteral(", "))));
                QTimer::singleShot(0, &app, [&app]() { app.exit(2); });
                return;
            }
        }
        QQmlEngine::setObjectOwnership(bridge, QQmlEngine::CppOwnership);
        view.rootContext()->setContextProperty(QStringLiteral("logos"), bridge);
        view.rootContext()->setContextProperty(QStringLiteral("isActiveTab"), true);
        if (viewSurface && routeSession) {
            QQmlEngine* engine = view.engine();
            hostServices.setImages(qobject_cast<SandboxImages*>(
                engine->rootContext()->contextProperty(QStringLiteral("SandboxImages")).value<QObject*>()));
            logos::qt::view::registerLogosView();
            viewContext = new logos::qt::view::ViewContext(engine, viewSurface, routeSession, &hostServices, &view);
            // Not in front until the shell says so.
            viewContext->setActive(false);
            viewContext->start();
        }

        view.setSource(QUrl::fromLocalFile(qmlPath));
        if (view.status() == QQuickView::Error) {
            QStringList errs;
            for (const QQmlError& e : view.errors()) errs.append(e.toString());
            sendControlLine(controlFd, QStringLiteral("ERROR:") + errs.join(QStringLiteral("; ")));
            QTimer::singleShot(0, &app, [&app]() { app.exit(2); });
            return;
        }
        bridge->replayViewModuleState();
        view.show();
        sendControlLine(controlFd, QStringLiteral("READY"));
    };

    if (!backendModule.isEmpty() && contractDesc && routeSession) {
        bridge->prepareViewModule(backendModule, 30000, [&](bool ok, const QString& errMsg) {
            if (!ok) {
                sendControlLine(controlFd,
                                QStringLiteral("ERROR:") +
                                    (errMsg.isEmpty() ? QStringLiteral("Backend init failed") : errMsg));
                app.exit(3);
                return;
            }
            mountQml();
        });
    } else {
        QTimer::singleShot(0, &app, mountQml);
    }

    const int rc = app.exec();
    // The end callback refers to main's locals.
    if (routeSession) routeSession->setSessionEndedCallback({});
    // The view's files and saves go back through the host before the channel closes.
    delete viewContext.data();
    bridge->setIntentRouter(nullptr);
    if (routeSession) routeSession->close();
    if (controlFd >= 0) ::close(controlFd);
    return rc;
#endif
}
