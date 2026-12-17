// basecamp-qml-host — Linux out-of-process QML view host (§1B.2).
//
// Runs a single UI app's pure QML view inside an isolated Qt6 process:
//   - Confines itself for good before Qt starts, through core's entry (`lcn_view_host_confine`,
//     G1060-G1069; view-host confinement plan §2.4): the app root and Basecamp's own install path
//     read only, core's system paths, no network, no process, the inherited sockets only. It tells
//     the shell `CONFINED <abi>` before any QML runs, and exits when it cannot confine. There is no
//     switch (G1066: the old optional Landlock layer and its variable are gone).
//   - Connects to parent Logos Basecamp over an inherited socketless
//     `WAYLAND_SOCKET=<fd>` (`QT_QPA_PLATFORM=wayland`, `wl_shm` software rendering always).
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
//   - Answers parent heartbeat `PING:<seq>:<word>` messages, echoed, directly on the Qt GUI
//     event loop (`--control-fd`) alongside Wayland `xdg_wm_base.ping`, so a
//     hostile QML `while(true){}` freezes only this child process while parent
//     Logos Basecamp detects the hang within ~2 s and recovers cleanly.

#include "LogosIntent.h"
#include "LogosIntentRouter.h"
#include "LogosQmlBridge.h"
#include "qml_host/ControlHostServices.h"
#include "views/HostControlFrames.h"
#include "BasecampEmbedder.h"
#include <lcn/qt/QmlSandbox.h>
#include <lcn/qt/SandboxImages.h>
#include <lcn/qt/QmlOpenUrlRefusal.h>
#include <lcn/qt/ViewEnvironment.h>
#include <lcn/qt/ViewDrops.h>
#include <lcn/qt/ViewLog.h>
#include <lcn/qt/ViewWindows.h>

#include <logos/qt/contract_desc.hpp>
#include <logos/qt/ui_view_client.hpp>
#include <logos/qt/view/context.hpp>
#include <logos/qt/view/surface.hpp>

#include <ThemeStore.h>

#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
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
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef BASECAMP_HAS_VIEW_HOST_SANDBOX
#include <lcn/view_host_sandbox.h>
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

#ifndef BASECAMP_HAS_VIEW_HOST_SANDBOX
#error "basecamp-qml-host confines itself through core's entry (lcn-view-host-sandbox): it is required on Linux"
#endif

int parseFd(const std::optional<std::string>& text) {
    if (!text || text->empty()) return -1;
    char* end = nullptr;
    errno = 0;
    const long v = std::strtol(text->c_str(), &end, 10);
    if (errno != 0 || !end || *end != '\0' || v < 0 || v > INT_MAX) return -1;
    return static_cast<int>(v);
}

void writeAllBlocking(int fd, const std::string& bytes) {
    const char* p = bytes.data();
    std::size_t left = bytes.size();
    while (left > 0) {
        const ssize_t n = ::write(fd, p, left);
        if (n > 0) {
            p += n;
            left -= static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return;
        }
    }
}

// [G1060, G1063; V1 of Fable's confinement review] The few arguments the confinement needs, read by
// hand before Qt starts a thread. QCommandLineParser reads the same arguments later, and the two must
// not differ: a reader that took `--name value` could be handed a value as an option, and the value
// after `--prefetch-model` or `--backend-module` comes from the app's own metadata. So the shell passes
// every option as one argument, `--name=value`, and this reader takes nothing else: each argument is
// `--<name>=<value>` with a name below, `--install-dir` and `--control-fd` appear exactly once and
// `--view-fd` at most once, in any form, or the host refuses to run. main() then compares the parser's
// three values with these before any QML.
constexpr std::string_view kHostOptions[] = {
    "app-name", "install-dir", "qml", "app-lib-dir", "backend-module", "view-fd",
    "schema", "prefetch-model", "width", "height", "control-fd",
};

struct EarlyArgs {
    std::string installDir;
    int controlFd = -1;  // set only when given once: the one the refusal is told on
    int viewFd = -1;
};

// The problem with the command line, or empty.
std::string readEarlyArgs(int argc, char** argv, EarlyArgs& out) {
    std::string problem;
    int installDirs = 0, controlFds = 0, viewFds = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a(argv[i]);
        const bool dashes = a.size() > 2 && a.substr(0, 2) == "--";
        const std::size_t eq = a.find('=');
        const bool shaped = dashes && eq != std::string_view::npos && eq > 2;
        const std::string_view name = shaped ? a.substr(2, eq - 2) : dashes ? a.substr(2) : std::string_view();
        const std::optional<std::string> value =
            shaped ? std::optional<std::string>(std::string(a.substr(eq + 1))) : std::nullopt;
        // Counted in any form, so a bare `--install-dir` is one too.
        if (name == "install-dir") {
            ++installDirs;
            if (value) out.installDir = *value;
        } else if (name == "control-fd") {
            ++controlFds;
            out.controlFd = parseFd(value);
        } else if (name == "view-fd") {
            ++viewFds;
            out.viewFd = parseFd(value);
        }
        if (!problem.empty()) continue;
        if (!shaped) {
            problem = "argument " + std::to_string(i) + " is not --name=value";
        } else if (std::find(std::begin(kHostOptions), std::end(kHostOptions), name) == std::end(kHostOptions)) {
            problem = "argument " + std::to_string(i) + " is not an option the view host takes";
        }
    }
    if (controlFds != 1) out.controlFd = -1;
    if (!problem.empty()) return problem;
    if (installDirs != 1) return "--install-dir is given " + std::to_string(installDirs) + " times, not once";
    if (controlFds != 1) return "--control-fd is given " + std::to_string(controlFds) + " times, not once";
    if (viewFds > 1) return "--view-fd is given " + std::to_string(viewFds) + " times";
    if (out.installDir.empty()) return "no --install-dir (the app root)";
    if (out.controlFd < 0) return "--control-fd is not a descriptor";
    if (viewFds == 1 && out.viewFd < 0) return "--view-fd is not a descriptor";
    return {};
}

// The host cannot run confined: the reason on stderr (the shell's log) and on the control socket (the
// shell shows it), then out, before any QML is loaded. A failure while applying can leave the process
// partly confined, so it exits either way.
[[noreturn]] void refuseToRun(int controlFd, const std::string& why) {
    writeAllBlocking(2, "basecamp-qml-host: the view host cannot confine itself: " + why + "\n");
    if (controlFd >= 0) writeAllBlocking(controlFd, "ERROR:the view host cannot confine itself: " + why + "\n");
    std::_Exit(3);
}

// Where nothing is: the cache and config homes Qt would otherwise look for (§2.4). There is no
// writable directory in this cut (G1067).
constexpr const char* kNoHome = "/nonexistent/basecamp-qml-host";

// [G1060-G1069] Confines this process for good through core's entry, before QGuiApplication and
// before anything under the app root is opened (view-host confinement plan §2.4). The policy is
// core's: the app root and Basecamp's own install path read only, core's system paths, no network,
// no process, the inherited sockets only. There is no switch. Then the Qt variables are set here,
// over whatever the host was given, and the shell is told `CONFINED <abi>` before any QML runs.
EarlyArgs confineBeforeQt(int argc, char** argv) {
    EarlyArgs early;
    if (const std::string problem = readEarlyArgs(argc, argv, early); !problem.empty())
        refuseToRun(early.controlFd, problem);
    const int controlFd = early.controlFd;
    const int viewFd = early.viewFd;
    const std::optional<std::string> appRoot = early.installDir;
    const char* wl = std::getenv("WAYLAND_SOCKET");
    const int waylandFd = parseFd(wl ? std::optional<std::string>(wl) : std::nullopt);
    if (waylandFd < 0) refuseToRun(controlFd, "no WAYLAND_SOCKET descriptor");

    std::vector<int> keep;
    for (const int fd : {controlFd, viewFd, waylandFd}) {
        if (fd >= 0 && std::find(keep.begin(), keep.end(), fd) == keep.end()) keep.push_back(fd);
    }

    // Basecamp's own install path, found from this binary, never from the environment or a package:
    // a portable bundle's lib/ (Qt's libraries, plugins and QML, the vetted Logos.* libraries) beside
    // the host's directory. A host in the Nix store needs none: core grants the store read + execute.
    std::vector<std::string> readOnly;
    char exe[PATH_MAX];
    if (::realpath("/proc/self/exe", exe) && std::string_view(exe).rfind("/nix/store/", 0) != 0) {
        std::string dir(exe);
        dir.erase(dir.rfind('/'));
        char lib[PATH_MAX];
        struct stat st {};
        if (::realpath((dir + "/../lib").c_str(), lib) && ::stat(lib, &st) == 0 && S_ISDIR(st.st_mode))
            readOnly.emplace_back(lib);
    }
    std::vector<const char*> readOnlyPtrs;
    for (const std::string& r : readOnly) readOnlyPtrs.push_back(r.c_str());

#ifdef BASECAMP_QML_HOST_UNCONFINED_CONTROL
    // The gate's control only (wayland_isolation_test, §5.2): this build is never installed.
    (void)viewFd;
    const std::string report = "UNCONFINED-CONTROL\n";
#else
    // Asked before the apply: the filter that follows need not allow the question again.
    const int abi = lcn_view_host_probe();
    lcn_view_host_cfg_t cfg {};
    cfg.app_root = appRoot->c_str();
    cfg.read_only = readOnlyPtrs.empty() ? nullptr : readOnlyPtrs.data();
    cfg.read_only_len = static_cast<int>(readOnlyPtrs.size());
    cfg.runtime_dir = nullptr;
    cfg.keep_fds = keep.data();
    cfg.keep_fds_len = static_cast<int>(keep.size());
    char err[512] = {0};
    if (lcn_view_host_confine(&cfg, err, sizeof err) != 0) refuseToRun(controlFd, err[0] ? err : "refused");
    const std::string report = "CONFINED " + std::to_string(abi) + "\n";
#endif

    // §2.4, §8.2: set by the host itself, over what it was given.
    ::setenv("QML_DISABLE_DISK_CACHE", "1", 1);
    ::setenv("QT_QUICK_BACKEND", "software", 1);
    ::setenv("XDG_CACHE_HOME", kNoHome, 1);
    ::setenv("XDG_CONFIG_HOME", kNoHome, 1);
    ::setenv("XDG_DATA_HOME", kNoHome, 1);
    ::unsetenv("XDG_RUNTIME_DIR");
    ::unsetenv("HOME");
    // V4: the bundle's launcher sets QT_QPA_PLATFORMTHEME=xdgdesktopportal for the shell's dialogs. A
    // view host has no dialogs of its own (a pick or a save goes to the shell), so it chooses its theme
    // as a host run from the store does, not by what its launcher set.
    ::unsetenv("QT_QPA_PLATFORMTHEME");

    if (controlFd >= 0) writeAllBlocking(controlFd, report);
    return early;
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

#ifdef BASECAMP_QML_HOST_UNCONFINED_CONTROL
// wayland_isolation_test's subtest K (Fable's addendum to the confinement plan review, "the host's
// resources hold the design system and nothing else"): the control, which is the host's build but for
// the confinement call and is never shipped, lists the program's resources once a view is up, for the
// app named host_resource_list only.
void listResourcesForTheGate() {
    QStringList paths;
    QDirIterator it(QStringLiteral(":/"), QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) paths << it.next();
    paths.sort();
    for (const QString& p : paths) std::fprintf(stderr, "HOSTRESOURCE %s\n", qPrintable(p));
    std::fprintf(stderr, "HOSTRESOURCE done %lld\n", static_cast<long long>(paths.size()));
    std::fflush(stderr);
}
#endif

int main(int argc, char* argv[]) {
#ifdef Q_OS_LINUX
    ::signal(SIGPIPE, SIG_IGN);
    // Automatically terminate if the parent Logos Basecamp process dies violently.
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    const EarlyArgs early = confineBeforeQt(argc, argv);
#endif
    // First, before anything else of the guard library's: Basecamp's names (BasecampEmbedder.h).
    // The names freeze at their first read: a false here means the library read them first, and its lines
    // and refusals would name "this program" (Fable's review of the Q1 leftovers plan, section 3).
    if (!::lcn::qt::setEmbedderNames(basecampEmbedderNames()))
        qFatal("setEmbedderNames refused Basecamp's names: the library read its names before main set them");
    // Before any engine: nothing the environment carries widens what the view's QML reaches.
    ::lcn::qt::clearViewWideningVariables();
    // Before any engine: Qt.openUrlExternally answers false in every engine and thread (probe 2).
#ifndef BASECAMP_QML_HOST_KEEP_QT_OPENER
    ::lcn::qt::installQmlOpenUrlRefusal();
#else
    // wayland_isolation_test's build only (qml_host/CMakeLists.txt): Qt Quick's own provider, confined.
    std::fputs("QT-OPENER-KEPT: a test build of the view host that keeps Qt's own opener\n", stderr);
#endif

    // Before the application: the view's native menu would be a platform menu, which the window guard
    // below cannot see (lcn/qt/ViewWindows.h).
    ::lcn::qt::sandbox::refuseNativeMenus();

    QGuiApplication app(argc, argv);
    // Right after the application: what the view logs is named, one line each, bounded, and never reads
    // as the host's line (lcn/qt/ViewLog.h).
    ::lcn::qt::sandbox::installViewLog();
    // Before the view: it shows no window of its own, only the QQuickView below (design note O13;
    // lcn/qt/ViewWindows.h). The shell's compositor shows a host's first toplevel only, too.
#ifndef BASECAMP_QML_HOST_NO_WINDOW_GUARD
    ::lcn::qt::sandbox::refuseViewWindows();
#else
    // wayland_isolation_test's build only (qml_host/CMakeLists.txt): a host whose view can open a second
    // toplevel, for the compositor's rule.
    std::fputs("NO-WINDOW-GUARD: a test build of the view host that lets a view show its own windows\n", stderr);
#endif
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
    // Required: the confinement before Qt refused to run without it.
    const QString installDir = parser.value(installDirOpt);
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
    // [V1] Qt's parser read what the reader before Qt read. A difference means one of them took a value
    // for an option: out before any QML, told on the descriptor the confinement was reported on.
    if (installDir != QString::fromLocal8Bit(early.installDir) || controlFd != early.controlFd
        || viewFd != early.viewFd) {
        refuseToRun(early.controlFd, "Qt's parser and the reader before Qt disagree on --install-dir, "
                                     "--control-fd or --view-fd");
    }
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
        if (!schemaPath.isEmpty()) {
            // The shell checked that the schema is a path inside the app root. One the host cannot read
            // ends it, as one that does not parse does (Fable's step-7 review): the view would otherwise
            // load with no contract.
            QFile sf(schemaPath);
            if (!QFileInfo(schemaPath).isFile() || !sf.open(QIODevice::ReadOnly)) {
                return failAndExit(QStringLiteral("Cannot read schema %1: %2")
                                       .arg(schemaPath, QFileInfo(schemaPath).isFile() ? sf.errorString()
                                                                                      : QStringLiteral("not a file")));
            }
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
    // No drops on the view (QML surface design §2 item 3): named outright, as the shell names its
    // QQuickWidget, so it refuses a drag from the start, before the view's root is in it (ViewDrops.h).
    ::lcn::qt::sandbox::refuseDrops(&view);
#ifndef BASECAMP_QML_HOST_NO_WINDOW_GUARD
    // The one window this host shows.
    ::lcn::qt::sandbox::allowWindow(&view);
#endif

    // Control socket reader on the Qt GUI thread: handles PING -> PONG, RESIZE, DENSITY, QUIT.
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
                } else if (line.startsWith(QLatin1String("DENSITY:"))) {
                    // The person's density, from the shell's own setting (planning's ruling on the
                    // theme finding): the design system takes only its names, and saves nothing here.
                    if (!Logos::ThemeStore::instance()->setDensity(line.mid(8)))
                        qWarning().noquote() << "basecamp-qml-host: the shell sent a density the design system"
                                                " does not have; keeping" << Logos::ThemeStore::instance()->density();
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
            // The QML resource checks on the view's folders, before its engine loads anything
            // (lcn/qt/QmlSandbox.h, refuseViewFolders) [G1163].
            if (const QString refused =
                    ::lcn::qt::sandbox::refuseViewFolders(installDir, qmlPath, QString(), false, appName);
                !refused.isEmpty()) {
                sendControlLine(controlFd, QStringLiteral("ERROR:") + refused);
                QTimer::singleShot(0, &app, [&app]() { app.exit(2); });
                return;
            }
            ::lcn::qt::sandbox::configure(engine, installDir, qmlPath, appLibDir, appName);
            engine->setBaseUrl(QUrl::fromLocalFile(installDir + QLatin1Char('/')));
            // The view host's process is the view's alone, but it holds to the same rule
            // (QmlSandbox.h): a refused Qt module already loaded would import past the sandbox.
            if (const QStringList inProcess = ::lcn::qt::sandbox::refusedModulesInProcess(engine);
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
            hostServices.setImages(qobject_cast<::lcn::qt::sandbox::SandboxImages*>(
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
#ifdef BASECAMP_QML_HOST_UNCONFINED_CONTROL
        if (appName == QLatin1String("host_resource_list")) listResourcesForTheGate();
#endif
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
