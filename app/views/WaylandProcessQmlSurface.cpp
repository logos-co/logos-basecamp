#include "WaylandProcessQmlSurface.h"

#ifdef Q_OS_LINUX

#include "lcn/ViewConnection.h"
#include "InProcessQmlSurface.h"
#include "views/HostControlFrames.h"
#include "views/ShellFileFrames.h"
#include "views/ShellViewHost.h"
#include <lcn/qt/Embedder.h>
#include <lcn/qt/RefusedModulesInterceptor.h>
#include <lcn/qt/ViewDrops.h>
#include "views/ViewHostConfinement.h"
#include "views/ViewHostEnvironment.h"


#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QList>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSet>
#include <QStackedWidget>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QVBoxLayout>

#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
#include <QtWaylandCompositor/QWaylandClient>
#include <QtWaylandCompositor/QWaylandQuickCompositor>
#include <QtWaylandCompositor/QWaylandQuickOutput>
#include <QtWaylandCompositor/QWaylandQuickShellSurfaceItem>
#include <QtWaylandCompositor/QWaylandSeat>
#include <QtWaylandCompositor/QWaylandSurface>
#include <QtWaylandCompositor/QWaylandXdgShell>
#include <wayland-server-core.h>
#endif

#include <cerrno>
#include <cstring>
#include <algorithm>
#include <utility>

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace logos::views {

namespace {

constexpr int kPageSurface = 0;
constexpr int kPageHung = 1;
constexpr int kPageCrashed = 2;

void closeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void setCloExec(int fd, bool enable) {
    if (fd < 0) return;
    int flags = ::fcntl(fd, F_GETFD, 0);
    if (flags < 0) return;
    if (enable)
        flags |= FD_CLOEXEC;
    else
        flags &= ~FD_CLOEXEC;
    ::fcntl(fd, F_SETFD, flags);
}

void setNonBlocking(int fd) {
    if (fd < 0) return;
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

// [V1 of Fable's confinement review] A backend name and a prefetch model come from the app's own
// metadata and are put on the view host's command line, so each must be a name. A backend is a module:
// the Module Runtime's rule, `[a-z][a-z0-9_]*`, at most 64 bytes (spec-module-runtime §1.3). A model is
// a schema name: the interface's rule, lowercase snake_case segments joined by dots. Its 128 bytes are
// the interface's limit for a schema namespace (spec-module-interface l.273 at 6cac8335); a model's full
// name may be longer, and is then refused, which is safe. [IMPL] It widens if a real app's model is
// refused. Neither starts with `-`.
bool isModuleName(const QString& s) {
    static const QRegularExpression re(QStringLiteral("\\A[a-z][a-z0-9_]*\\z"));
    return s.size() <= 64 && re.match(s).hasMatch();
}

bool isModelName(const QString& s) {
    static const QRegularExpression re(
        QStringLiteral("\\A[a-z](?:[a-z0-9]|_(?=[a-z0-9]))*(?:\\.[a-z](?:[a-z0-9]|_(?=[a-z0-9]))*)*\\z"));
    return s.size() <= 128 && re.match(s).hasMatch();
}

// How long a started host has to report `CONFINED` (G1063). It confines before Qt starts, so this is
// far more than it needs, even on a loaded machine.
constexpr int kConfinedReportMs = 10000;

// The plan's optional second check (§2.4): the kernel shows the host under no_new_privs and a seccomp
// filter. Empty when it does; otherwise what it shows.
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
// [§6, G1068] What the view hosts' compositor offers a client: the globals a view needs to draw and
// take input, nothing else. No clipboard or drop object (`wl_data_device_manager`), no primary
// selection, no other extension: a confined host's way out is this server, so it shows little.
bool isViewGlobal(const char* name)
{
    static constexpr const char* kViewGlobals[] = {
        "wl_compositor", "wl_subcompositor", "wl_shm", "wl_seat", "wl_output", "xdg_wm_base",
    };
    for (const char* g : kViewGlobals)
        if (std::strcmp(g, name) == 0) return true;
    return false;
}

bool viewGlobalFilter(const wl_client*, const wl_global* global, void*)
{
    const wl_interface* iface = wl_global_get_interface(global);
    if (!iface || !iface->name) return false;
    const bool offered = isViewGlobal(iface->name);
    static QSet<QByteArray> said;  // the compositor's thread only; one line per global
    const QByteArray name(iface->name);
    if (!said.contains(name)) {
        said.insert(name);
        qInfo().noquote() << "WaylandProcessQmlSurface: the view hosts' compositor"
                          << (offered ? "offers" : "does not offer") << name;
    }
    return offered;
}
#endif

QString kernelConfinementProblem(qint64 pid) {
    QFile f(QStringLiteral("/proc/%1/status").arg(pid));
    if (pid <= 0 || !f.open(QIODevice::ReadOnly)) return QStringLiteral("its status cannot be read");
    QByteArray noNewPrivs, seccomp;
    for (const QByteArray& l : f.readAll().split('\n')) {
        if (l.startsWith("NoNewPrivs:")) noNewPrivs = l.mid(11).trimmed();
        else if (l.startsWith("Seccomp:")) seccomp = l.mid(8).trimmed();
    }
    if (noNewPrivs == "1" && seccomp == "2") return {};
    return QStringLiteral("the kernel shows NoNewPrivs %1 and Seccomp %2")
        .arg(QString::fromLatin1(noNewPrivs.isEmpty() ? QByteArray("?") : noNewPrivs),
             QString::fromLatin1(seccomp.isEmpty() ? QByteArray("?") : seccomp));
}

}  // namespace

QString WaylandProcessQmlSurface::resolveHostExecutable(const QString& overridePath) {
    if (!overridePath.isEmpty() && QFileInfo::exists(overridePath)) {
        return overridePath;
    }
    // V3 (Fable's code review of the confinement branch): the shipped shell runs only the host
    // installed beside it. The variable and the PATH come from the person's environment, not from a
    // package, but what the shell's checks on a host prove rests on the binary being Basecamp's own.
    // Test builds keep both (BASECAMP_VIEW_HOST_TESTING: wayland_isolation_test and its harness).
#ifdef BASECAMP_VIEW_HOST_TESTING
    const QString envOverride = qEnvironmentVariable("BASECAMP_QML_HOST_BIN");
    if (!envOverride.isEmpty() && QFileInfo::exists(envOverride)) {
        return envOverride;
    }
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    // V4 (Fable's confinement review): the order picks the host's Compose tables in the portable
    // bundle. There the shell's own folder is bin/, and bin/basecamp-qml-host is the bundler's
    // /bin/sh launcher over bin/.basecamp-qml-host.elf: it exports XLOCALEDIR (the bundle's
    // lib/X11/locale, G1054) and XKB_CONFIG_ROOT, worked out from its own place, then execs the host
    // (the pid the kernel check reads is the host's). libexec/basecamp-qml-host has no launcher: if it
    // came first, a dead key would not compose in the bundle, and nothing would say so. The shell
    // passes neither variable itself.
    const QStringList candidates = {
        QDir(appDir).filePath(QStringLiteral("basecamp-qml-host")),
        QDir::cleanPath(appDir + QStringLiteral("/../libexec/basecamp-qml-host")),
        QDir::cleanPath(appDir + QStringLiteral("/../bin/basecamp-qml-host")),
#ifdef BASECAMP_VIEW_HOST_TESTING
        QStandardPaths::findExecutable(QStringLiteral("basecamp-qml-host")),
#endif
    };
    for (const QString& c : candidates) {
        if (!c.isEmpty() && QFileInfo::exists(c)) {
            return c;
        }
    }
    return {};
}

bool WaylandProcessQmlSurface::confinementAvailable() {
    // The gate (Fable's ruling on A3, planning workspace tier5-plans/fable-checks/
    // qml-textdocument-write.md; view-host confinement plan §5.2, G1065): this stays false until
    // evil_app/FileReach.qml's writes fail inside the host confined by core's entry, in
    // wayland_isolation_test, with the same host unconfined as the control. A skip of that probe is a
    // failure. True here makes PluginLoader open any app's view in a view host, unmarked, so the
    // probe is what stands behind it.
    //
    // Passed: subtests D (the writes refused in the confined host, Landlock ABI 8) and E (the same
    // host unconfined writes them all), Linux (Linux 7.0, Qt 6.10.2), 2026-12-10, on the
    // tree just below this line's commit, over core's view-host-confine 90e15715. Where core's probe
    // is below the floor there is still no host (ViewHostFacts::canRun).
    return true;
}

#ifdef BASECAMP_VIEW_HOST_TESTING
QWaylandSeat* WaylandProcessQmlSurface::seatForTesting() const {
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    return m_compositor ? m_compositor->defaultSeat() : nullptr;
#else
    return nullptr;
#endif
}

QWaylandSurface* WaylandProcessQmlSurface::viewSurfaceForTesting() const {
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    return m_shellItem ? m_shellItem->surface() : nullptr;
#else
    return nullptr;
#endif
}
#endif

bool WaylandProcessQmlSurface::isAvailable(const QString& hostExecutableOverride) {
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    return !resolveHostExecutable(hostExecutableOverride).isEmpty();
#else
    Q_UNUSED(hostExecutableOverride);
    return false;
#endif
}

namespace {
// The person's density for every surface (setPersonsDensity), and the surfaces alive to tell. GUI
// thread only, like the surfaces themselves.
struct PersonsDensity {
    bool set = false;
    QString value;
    QList<WaylandProcessQmlSurface*> surfaces;
};
PersonsDensity& personsDensity() {
    static PersonsDensity d;
    return d;
}
}  // namespace

void WaylandProcessQmlSurface::setPersonsDensity(const QString& density) {
    auto& d = personsDensity();
    d.set = true;
    d.value = density;
    for (WaylandProcessQmlSurface* s : std::as_const(d.surfaces)) s->setDensity(density);
}

WaylandProcessQmlSurface::WaylandProcessQmlSurface(QObject* parent)
    : IViewSurfaceHost(parent) {
    personsDensity().surfaces.append(this);
    if (personsDensity().set) setDensity(personsDensity().value);
    m_watchdogTimer.setSingleShot(false);
    connect(&m_watchdogTimer, &QTimer::timeout, this, &WaylandProcessQmlSurface::onWatchdogTick);
    m_confinedTimer.setSingleShot(true);
    connect(&m_confinedTimer, &QTimer::timeout, this, [this]() {
        if (!m_confined && isChildRunning())
            refuseUnconfinedHost(QStringLiteral("it did not report its confinement within %1 s").arg(kConfinedReportMs / 1000));
    });
}

WaylandProcessQmlSurface::~WaylandProcessQmlSurface() {
    personsDensity().surfaces.removeAll(this);
    teardownAll();
}

QWidget* WaylandProcessQmlSurface::widget() const {
    return m_container.data();
}

QQuickWidget* WaylandProcessQmlSurface::quickWidget() const {
    return m_hostQuickWidget.data();
}

qint64 WaylandProcessQmlSurface::childPid() const {
    return (m_childProcess && m_childProcess->state() != QProcess::NotRunning)
               ? m_childProcess->processId()
               : 0;
}

bool WaylandProcessQmlSurface::isChildRunning() const {
    return m_childProcess && m_childProcess->state() != QProcess::NotRunning;
}

void WaylandProcessQmlSurface::buildContainerWidget() {
    if (m_container) return;

    m_container = new QStackedWidget();
    m_container->setObjectName(QStringLiteral("waylandSurface.") + m_spec.appName);

    // Page 0: QQuickWidget hosting the WaylandQuickItem / QWaylandQuickShellSurfaceItem.
    m_hostQuickWidget = new QQuickWidget(m_container);
    // An engine of the shell's process: it refuses the six modules too (A4 on 8d64782).
    ::lcn::qt::sandbox::refuseHandingModules(m_hostQuickWidget->engine(), ::lcn::qt::embedderNames().displayName);
    // No drops reach the view host (QmlSandbox.h): the compositor's widget takes none to forward, and
    // the host's own window refuses them too (configure()).
    m_container->setAcceptDrops(false);
    m_hostQuickWidget->setAcceptDrops(false);
    ::lcn::qt::sandbox::refuseDrops(m_hostQuickWidget);
    m_hostQuickWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    m_hostQuickWidget->setObjectName(QStringLiteral("waylandQuickHost.") + m_spec.appName);
    m_hostQuickWidget->resize(800, 600);
    // Minimal empty root Item so QWaylandQuickShellSurfaceItem can parent directly to rootObject().
    m_hostQuickWidget->setSource(QUrl(QStringLiteral("data:text/plain,import QtQuick; Item {}")));
    m_container->addWidget(m_hostQuickWidget);
    // The workspace says whether this tab is in front on the widget it knows (appQuickWidget): the
    // shell's Host follows it, and the view host is told only so that Host.active shows it.
    m_hostQuickWidget->installEventFilter(this);

    // Page 1: Unresponsive view overlay banner (§1B.2).
    auto* hungPage = new QWidget(m_container);
    auto* hungLayout = new QVBoxLayout(hungPage);
    hungLayout->setAlignment(Qt::AlignCenter);
    m_hungLabel = new QLabel(
        QStringLiteral("App Unresponsive — %1 did not answer heartbeat").arg(m_spec.appName),
        hungPage);
    m_hungLabel->setAlignment(Qt::AlignCenter);
    hungLayout->addWidget(m_hungLabel);
    auto* hungButtons = new QHBoxLayout();
    auto* waitBtn = new QPushButton(QStringLiteral("Wait"), hungPage);
    auto* restartHungBtn = new QPushButton(QStringLiteral("Restart View"), hungPage);
    hungButtons->addWidget(waitBtn);
    hungButtons->addWidget(restartHungBtn);
    hungLayout->addLayout(hungButtons);
    connect(waitBtn, &QPushButton::clicked, this, [this]() {
        m_hung = false;
        m_awaitingPong = false;
        if (m_container) m_container->setCurrentIndex(kPageSurface);
        if (isChildRunning()) m_watchdogTimer.start(qMax(100, m_watchdogIntervalMs / 4));
    });
    connect(restartHungBtn, &QPushButton::clicked, this, [this]() {
        killAndRecover();
    });
    m_container->addWidget(hungPage);

    // Page 2: Crashed view overlay banner (§1B.2).
    auto* crashedPage = new QWidget(m_container);
    auto* crashedLayout = new QVBoxLayout(crashedPage);
    crashedLayout->setAlignment(Qt::AlignCenter);
    m_crashedLabel = new QLabel(
        QStringLiteral("View Process Stopped — %1 exited unexpectedly").arg(m_spec.appName),
        crashedPage);
    m_crashedLabel->setAlignment(Qt::AlignCenter);
    crashedLayout->addWidget(m_crashedLabel);
    auto* restartCrashedBtn = new QPushButton(QStringLiteral("Restart View"), crashedPage);
    crashedLayout->addWidget(restartCrashedBtn, 0, Qt::AlignCenter);
    connect(restartCrashedBtn, &QPushButton::clicked, this, [this]() {
        recover();
    });
    m_container->addWidget(crashedPage);

    m_container->setCurrentIndex(kPageSurface);
}

bool WaylandProcessQmlSurface::ensureCompositor() {
#ifndef LOGOS_HAS_WAYLAND_COMPOSITOR
    return false;
#else
    if (m_compositor && m_compositor->isCreated()) return true;

    buildContainerWidget();

    // Socketless compositor setup (§1B.2):
    // QtWayland's QWaylandCompositor::create() unconditionally calls either
    // wl_display_add_socket_auto() (when socketName is empty) or
    // wl_display_add_socket(display, socketName). Pass an absolute socket path
    // inside a private 0700 temporary directory (never touching $XDG_RUNTIME_DIR),
    // then immediately unlink the socket, its .lock file, and the temp dir as soon
    // as create() returns. Every child basecamp-qml-host connects strictly via an
    // anonymous socketpair passed through wl_client_create() + WAYLAND_SOCKET=<fd>,
    // so zero filesystem Wayland sockets ever exist in $XDG_RUNTIME_DIR or on disk.
    QString baseTmp = QDir::tempPath();
    if (baseTmp.toUtf8().size() > 70) {
        baseTmp = QStringLiteral("/tmp");
    }
    QTemporaryDir ephemeralSocketDir(baseTmp + QStringLiteral("/bcwl-XXXXXX"));
    if (!ephemeralSocketDir.isValid()) {
        qWarning() << "WaylandProcessQmlSurface: failed to create ephemeral socket dir";
        return false;
    }
    const QByteArray ephemeralSockPath =
        (ephemeralSocketDir.path() + QStringLiteral("/s")).toUtf8();

    m_compositor = new QWaylandQuickCompositor(this);
    // wl_shm software buffers only: a confined host has no /dev/dri (G1066, G1068).
    m_compositor->setUseHardwareIntegrationExtension(false);

    m_compositor->setSocketName(ephemeralSockPath);

    m_xdgShell = new QWaylandXdgShell(m_compositor);
    m_compositor->create();

    // Immediately unlink the dummy listening socket & lock file so zero filesystem
    // Wayland sockets remain accessible anywhere on disk.
    ::unlink(ephemeralSockPath.constData());
    const QByteArray ephemeralLockPath = ephemeralSockPath + ".lock";
    ::unlink(ephemeralLockPath.constData());
    ephemeralSocketDir.remove();

    if (!m_compositor->isCreated() || !m_compositor->display()) {
        qWarning() << "WaylandProcessQmlSurface: QWaylandQuickCompositor::create() failed";
        return false;
    }
    // Before any host connects: every client of this display is a view host.
    wl_display_set_global_filter(m_compositor->display(), &viewGlobalFilter, nullptr);

    if (m_hostQuickWidget && m_hostQuickWidget->quickWindow()) {
        m_output = new QWaylandQuickOutput(m_compositor, m_hostQuickWidget->quickWindow());
        m_output->setSizeFollowsWindow(true);
        m_compositor->setDefaultOutput(m_output);
    }

    connect(m_xdgShell, &QWaylandXdgShell::toplevelCreated, this,
            [this](QWaylandXdgToplevel* toplevel, QWaylandXdgSurface* xdgSurface) {
                if (!xdgSurface || !xdgSurface->surface()) return;
                // Nothing a host draws is shown before it reported its confinement (G1063). The
                // report may still wait on the control socket: read it first.
                if (!m_confined) onControlReadable();
                if (!m_confined) {
                    refuseUnconfinedHost(QStringLiteral("it drew before it reported its confinement"));
                    return;
                }
                // [Fable's covering-windows note §4] The host's first toplevel only, for its run: any
                // other (a view's own `Window`, which the host's guard refuses already) is asked to
                // close and never drawn, so it neither replaces the view nor leaves its area blank.
                if (m_toplevelTaken && !m_showEveryToplevel) {
                    ++m_closedToplevels;
                    if (toplevel) toplevel->sendClose();
                    if (!m_toplevelClosedSaid) {
                        m_toplevelClosedSaid = true;
                        qWarning().noquote()
                            << QStringLiteral("WaylandProcessQmlSurface: %1's view host opened a second window; "
                                              "closed it, the view shows one")
                                   .arg(m_spec.appName);
                    }
                    return;
                }
                m_toplevelTaken = true;
                m_xdgToplevel = toplevel;
                m_waylandClient = xdgSurface->surface()->client();
                m_waylandSurfaceMapped = true;

                const QSize sz = (m_hostQuickWidget && !m_hostQuickWidget->size().isEmpty())
                                     ? m_hostQuickWidget->size()
                                     : QSize(800, 600);
                if (toplevel) {
                    toplevel->sendConfigure(
                        sz, QList<QWaylandXdgToplevel::State>{QWaylandXdgToplevel::ActivatedState});
                }

                if (m_shellItem) {
                    m_shellItem->setShellSurface(nullptr);
                    delete m_shellItem;
                    m_shellItem = nullptr;
                }
                if (m_hostQuickWidget && m_hostQuickWidget->rootObject()) {
                    m_shellItem = new QWaylandQuickShellSurfaceItem(m_hostQuickWidget->rootObject());
                    m_shellItem->setShellSurface(xdgSurface);
                    if (m_output) m_shellItem->setOutput(m_output);
                    m_shellItem->setSize(sz);
                }
                // Clear shell item & client pointers immediately if the Wayland client disconnects/crashes.
                connect(xdgSurface, &QObject::destroyed, this, [this]() {
                    if (m_shellItem) {
                        m_shellItem->setShellSurface(nullptr);
                        delete m_shellItem;
                        m_shellItem = nullptr;
                    }
                    m_waylandClient = nullptr;
                    m_xdgToplevel = nullptr;
                    m_waylandSurfaceMapped = false;
                });
                emit waylandSurfaceMapped(m_spec.appName);
            });

    connect(m_xdgShell, &QWaylandXdgShell::pong, this, [this](uint serial) {
        if (serial != 0 && serial == m_lastWaylandPingSerial) {
            m_lastWaylandPingSerial = 0;
        }
    });

    return true;
#endif
}

bool WaylandProcessQmlSurface::spawnHostProcess() {
#ifndef LOGOS_HAS_WAYLAND_COMPOSITOR
    return false;
#else
    m_backendGoneReported = false;
    const QString hostExe = resolveHostExecutable(m_hostExecutableOverride);
    if (hostExe.isEmpty()) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("basecamp-qml-host executable not found"));
        return false;
    }
    if (!ensureCompositor()) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("Failed to initialize Wayland compositor"));
        return false;
    }

    // 0. [G1069, F3] The app root is the one grant of the app's the host gets, read only, and core
    //    takes it only canonical: the entry file and the schema must be inside it. `--schema` can
    //    come from the app's own metadata, so a path a package named is never granted.
    const QString appRoot = m_spec.installDir.isEmpty() ? QString() : QFileInfo(m_spec.installDir).canonicalFilePath();
    if (appRoot.isEmpty() || !QFileInfo(appRoot).isDir()) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("%1 has no app root to run its view in").arg(m_spec.appName));
        return false;
    }
    const auto insideRoot = [&appRoot](const QString& path) {
        const QString c = QFileInfo(path).canonicalFilePath();
        return !c.isEmpty() && c.startsWith(appRoot + QLatin1Char('/'));
    };
    if (!insideRoot(m_spec.qmlViewPath)) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("%1's view entry file is outside its app root").arg(m_spec.appName));
        return false;
    }
    if (!m_spec.schemaPath.isEmpty() && !insideRoot(m_spec.schemaPath)) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("%1's schema is outside its app root").arg(m_spec.appName));
        return false;
    }
    // 0b. [V1] The app's own texts that go on the command line are names, or no view opens.
    if (!m_spec.backendModule.isEmpty() && !isModuleName(m_spec.backendModule)) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("%1's backend is not a module name").arg(m_spec.appName));
        return false;
    }
    for (const QString& model : m_spec.prefetchModels) {
        if (!isModelName(model)) {
            emit surfaceFailed(m_spec.appName,
                               QStringLiteral("%1 names a prefetch model that is not a model name").arg(m_spec.appName));
            return false;
        }
    }
    const QString qmlPath = QFileInfo(m_spec.qmlViewPath).canonicalFilePath();
    const QString schemaPath = m_spec.schemaPath.isEmpty() ? QString() : QFileInfo(m_spec.schemaPath).canonicalFilePath();

    //    [G967 on] The view connection, fresh for each start (the previous one ended with the
    //    previous child, and every file id with it). There is no runtime directory (G1067).
    int viewFd = -1;
    if (!m_spec.backendModule.isEmpty()) {
        if (!m_spec.viewConnection) {
            emit surfaceFailed(m_spec.appName, QStringLiteral("%1 has no view instance").arg(m_spec.appName));
            return false;
        }
        QString viewErr;
        // Greeted and checked here, so the view host never sends a hello (G974 rule 2). A restart
        // ("Restart View") greets right after the old host was killed, while the relay may still
        // hold the view role for that connection's calls: the hello is retried for kRoleFreeMs.
        viewFd = m_spec.viewConnection->greetedViewFd(m_spec.expectedTargetRoot,
                                                      logos::lcn::ViewConnection::kRoleFreeMs, &viewErr);
        if (viewFd < 0) {
            emit surfaceFailed(m_spec.appName, viewErr);
            return false;
        }
        setCloExec(viewFd, true);
    }

    // 1. Anonymous Wayland socketpair: sv[0] -> wl_client_create, sv[1] -> child WAYLAND_SOCKET.
    int wlSv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, wlSv) != 0) {
        closeFd(viewFd);
        emit surfaceFailed(m_spec.appName,
                           QStringLiteral("Wayland socketpair failed: %1")
                               .arg(QString::fromLocal8Bit(std::strerror(errno))));
        return false;
    }
    setCloExec(wlSv[0], true);
    setCloExec(wlSv[1], false);

    // 2. Anonymous control socketpair: parent monitors heartbeats & lifecycle without polling.
    int ctrlSv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, ctrlSv) != 0) {
        closeFd(viewFd);
        ::close(wlSv[0]);
        ::close(wlSv[1]);
        emit surfaceFailed(m_spec.appName,
                           QStringLiteral("Control socketpair failed: %1")
                               .arg(QString::fromLocal8Bit(std::strerror(errno))));
        return false;
    }
    setCloExec(ctrlSv[0], true);
    setNonBlocking(ctrlSv[0]);
    setCloExec(ctrlSv[1], false);

    // 3. The host's stdout and stderr: one connected socket pair read into the shell's log. A confined
    //    host keeps only connected local stream sockets on 1 and 2 (G1062), never QProcess's pipes.
    int outSv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, outSv) != 0) {
        closeFd(viewFd);
        ::close(wlSv[0]);
        ::close(wlSv[1]);
        ::close(ctrlSv[0]);
        ::close(ctrlSv[1]);
        emit surfaceFailed(m_spec.appName,
                           QStringLiteral("Output socketpair failed: %1")
                               .arg(QString::fromLocal8Bit(std::strerror(errno))));
        return false;
    }
    setCloExec(outSv[0], true);
    setNonBlocking(outSv[0]);
    setCloExec(outSv[1], true);  // dup2'd onto 1 and 2 in the child, which clears the flag there

    // Register parent end of Wayland socketpair with libwayland-server (`wl_client_create`
    // takes ownership of `wlSv[0]`).
    ::wl_client* rawClient = ::wl_client_create(m_compositor->display(), wlSv[0]);
    if (!rawClient) {
        closeFd(viewFd);
        ::close(wlSv[0]);
        ::close(wlSv[1]);
        ::close(ctrlSv[0]);
        ::close(ctrlSv[1]);
        ::close(outSv[0]);
        ::close(outSv[1]);
        emit surfaceFailed(m_spec.appName, QStringLiteral("wl_client_create failed"));
        return false;
    }

    m_controlFd = ctrlSv[0];
    m_controlReadBuf.clear();
    m_controlNotifier = std::make_unique<QSocketNotifier>(m_controlFd, QSocketNotifier::Read, this);
    connect(m_controlNotifier.get(), &QSocketNotifier::activated,
            this, &WaylandProcessQmlSurface::onControlReadable);

    m_outputFd = outSv[0];
    m_outputNotifier = std::make_unique<QSocketNotifier>(m_outputFd, QSocketNotifier::Read, this);
    connect(m_outputNotifier.get(), &QSocketNotifier::activated, this, &WaylandProcessQmlSurface::onChildOutput);

    m_childProcess = std::make_unique<QProcess>();
    m_childProcess->setProgram(hostExe);
    // Its output goes to the socket pair read into Basecamp's log, line by line and bounded, never to
    // an inherited terminal (per-app plan §2.5, "Output"): QProcess makes no pipe, and the modifier
    // below puts the pair on 1 and 2. Its input is the null device, as core requires (G1062).
    m_childProcess->setProcessChannelMode(QProcess::ForwardedChannels);
    m_childProcess->setStandardInputFile(QProcess::nullDevice());
    m_childOutputLogged = 0;
    m_childOutputBuf.clear();

    const QString appLibDir =
        QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/../lib")).canonicalPath();
    const QSize sz = (m_hostQuickWidget && !m_hostQuickWidget->size().isEmpty())
                         ? m_hostQuickWidget->size()
                         : QSize(800, 600);

    // [V1] One argument per option, `--name=value`, the only form the host reads: no reader of the
    // command line, however it scans (Qt's parser, the host's own before Qt, QGuiApplication's), can
    // take a value for an option.
    QStringList args;
    const auto opt = [&args](const char* name, const QString& value) {
        args << QStringLiteral("--") + QLatin1String(name) + QLatin1Char('=') + value;
    };
    opt("app-name", m_spec.appName);
    opt("qml", qmlPath);
    opt("width", QString::number(sz.width()));
    opt("height", QString::number(sz.height()));
    opt("control-fd", QString::number(ctrlSv[1]));
    opt("install-dir", appRoot);
    if (!appLibDir.isEmpty()) opt("app-lib-dir", appLibDir);
    if (!m_spec.backendModule.isEmpty()) opt("backend-module", m_spec.backendModule);
    if (viewFd >= 0) opt("view-fd", QString::number(viewFd));
    if (!schemaPath.isEmpty()) opt("schema", schemaPath);
    for (const QString& model : m_spec.prefetchModels) opt("prefetch-model", model);
#ifdef BASECAMP_VIEW_HOST_TESTING
    args << m_plantedHostArguments;
#endif
    m_childProcess->setArguments(args);

    // Build a restricted environment for basecamp-qml-host:
    //   - Strip $HOME, DISPLAY, WAYLAND_DISPLAY, SSH_AUTH_SOCK, DBUS_SESSION_BUS_ADDRESS, and
    //     XDG_RUNTIME_DIR: there is no runtime directory (G1067)
    //   - Qt's path variables with only the entries the confined host reads (ViewHostEnvironment.h);
    //     the others are named in the log; the person's locale, for the compose rules and QLocale
    //   - Force QT_QPA_PLATFORM=wayland + inherited WAYLAND_SOCKET=<wlSv[1]>
    //   - wl_shm software rendering always (G1066). The host sets its Qt variables again itself,
    //     over these, once it is confined.
    QStringList notPassed;
    QProcessEnvironment childEnv = viewHostPassedEnvironment(QProcessEnvironment::systemEnvironment(),
                                                             viewHostReadableFor(hostExe), &notPassed);
    if (!notPassed.isEmpty()) {
        qWarning().noquote() << "WaylandProcessQmlSurface: not passed to the view host for" << m_spec.appName
                             << "(outside what the confined host reads):" << notPassed.join(QStringLiteral("; "));
    }
    childEnv.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("wayland"));
    childEnv.insert(QStringLiteral("WAYLAND_SOCKET"), QString::number(wlSv[1]));
    // The host's Qt messages (its QML's console output and errors included) go to the pipe the shell
    // logs, as the shell's own do (main.cpp). Without it Qt sends them to the journal when stderr is
    // not a terminal, and they are lost to Basecamp's log.
    childEnv.insert(QStringLiteral("QT_FORCE_STDERR_LOGGING"), QStringLiteral("1"));
    childEnv.insert(QStringLiteral("QT_QUICK_BACKEND"), QStringLiteral("software"));
    m_childProcess->setProcessEnvironment(childEnv);

    // The three inherited descriptors stay open across execve in the child, and the output pair goes
    // on 1 and 2. The host closes every other descriptor itself when it confines (G1062).
    const int childWlFd = wlSv[1];
    const int childCtrlFd = ctrlSv[1];
    const int childViewFd = viewFd;
    const int childOutFd = outSv[1];
    m_childProcess->setChildProcessModifier([childWlFd, childCtrlFd, childViewFd, childOutFd]() {
        setCloExec(childWlFd, false);
        setCloExec(childCtrlFd, false);
        if (childViewFd >= 0) setCloExec(childViewFd, false);
        if (::dup2(childOutFd, STDOUT_FILENO) < 0 || ::dup2(childOutFd, STDERR_FILENO) < 0) ::_exit(127);
    });

    connect(m_childProcess.get(),
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this,
            &WaylandProcessQmlSurface::onChildFinished);

    m_stoppingIntentionally = false;
    m_controlBroken = false;
    m_writeWaitLeftMs = frames::kWriteWaitMs;
    m_hung = false;
    m_awaitingPong = false;
    m_waylandSurfaceMapped = false;
    m_toplevelTaken = false;
    m_toplevelClosedSaid = false;
    m_pingSeq = 0;
    m_confined = false;
    m_confinedAbi = 0;
    m_refusing = false;
    ++m_spawnGeneration;
    startHost();
    // Before the view's first frame: the line waits in the socket until the host reads its control.
    if (m_densitySet) sendControlLine(QStringLiteral("DENSITY:") + m_density);

    m_childProcess->start();
    // Close parent's copies of child ends immediately after fork/exec.
    ::close(wlSv[1]);
    ::close(ctrlSv[1]);
    ::close(outSv[1]);
    closeFd(viewFd);

    if (!m_childProcess->waitForStarted(5000)) {
        const QString err = m_childProcess->errorString();
        closeControlSocket();
        closeOutputSocket();
        m_childProcess.reset();
        emit surfaceFailed(m_spec.appName,
                           QStringLiteral("Failed to spawn basecamp-qml-host: %1").arg(err));
        return false;
    }
    // Its first control line must be `CONFINED <abi>`, and in time (G1063).
    m_confinedTimer.start(kConfinedReportMs);

    if (m_container) m_container->setCurrentIndex(kPageSurface);
    return true;
#endif
}

void WaylandProcessQmlSurface::load(const ViewSurfaceSpec& spec) {
    stopChildProcess(/*forceKill=*/false);
    m_spec = spec;
    m_loaded = false;
    m_successfulPongs = 0;

    if (m_spec.appName.isEmpty() || m_spec.qmlViewPath.isEmpty()) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("Invalid QML view specification"));
        return;
    }
    if (!QFileInfo::exists(m_spec.qmlViewPath)) {
        emit surfaceFailed(m_spec.appName,
                           QStringLiteral("QML entry file not found: %1").arg(m_spec.qmlViewPath));
        return;
    }

    (void)spawnHostProcess();
}

bool WaylandProcessQmlSurface::reload() {
    if (m_spec.qmlViewPath.isEmpty()) return false;
    recover();
    return true;
}

void WaylandProcessQmlSurface::unload() {
    teardownAll();
}

// The view host stops (its saves end, its dialogs answer nobody); the compositor and the container
// stay, showing nothing, until the app goes.
void WaylandProcessQmlSurface::stopView() {
    stopChildProcess(/*forceKill=*/false);
    m_loaded = false;
}

void WaylandProcessQmlSurface::killChild() {
    stopChildProcess(/*forceKill=*/true);
}

void WaylandProcessQmlSurface::recover() {
    stopChildProcess(/*forceKill=*/true);
    m_hung = false;
    m_loaded = false;
    (void)spawnHostProcess();
}

void WaylandProcessQmlSurface::killAndRecover() {
    killChild();
    recover();
}

void WaylandProcessQmlSurface::sendControlLine(const QString& line) {
    const QByteArray bytes = line.toUtf8() + '\n';
    writeControl(reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size()),
                 QStringLiteral("a control line"));
}

void WaylandProcessQmlSurface::sendControlBytes(const std::uint8_t* bytes, std::size_t size) {
    writeControl(bytes, size, QStringLiteral("a secret frame"));
}

void WaylandProcessQmlSurface::writeControl(const std::uint8_t* bytes, std::size_t size, const QString& what) {
    if (m_controlFd < 0 || m_controlBroken) return;
    // Q3 (Fable's step-1 review): a line cut short joined the next one, and a secret frame after it was
    // read as lines. Every line and frame is written whole, waiting for room out of one 2 s budget for
    // the host's run (W1: a budget per line let a host that reads slowly hold the window for every
    // line); one that is not leaves part of itself in the socket, so nothing more is written and the
    // view host is stopped.
    const frames::Write written = frames::writeWhole(m_controlFd, bytes, size, m_writeWaitLeftMs);
    if (written == frames::Write::Written) return;
    m_controlBroken = true;
    if (written == frames::Write::Gone) return;  // its end is closed: its exit is reported as such
    qWarning().noquote() << "WaylandProcessQmlSurface: the view host for" << m_spec.appName << "did not take" << what
                         << "within the" << frames::kWriteWaitMs / 1000 << "s it may keep the shell waiting; stopping it";
    QPointer<WaylandProcessQmlSurface> self(this);
    const quint64 generation = m_spawnGeneration;
    QMetaObject::invokeMethod(this, [self, generation, what] {
        if (!self || self->m_spawnGeneration != generation) return;
        self->m_stoppingIntentionally = true;
        self->stopChildProcess(/*forceKill=*/true);
        emit self->surfaceFailed(self->m_spec.appName,
                                 QStringLiteral("the view host did not take %1 within the %2 s it may keep "
                                                "Logos Basecamp waiting")
                                     .arg(what)
                                     .arg(frames::kWriteWaitMs / 1000));
    }, Qt::QueuedConnection);
}

void WaylandProcessQmlSurface::onControlReadable() {
    if (m_controlFd < 0) return;
    char buf[1024];
    while (true) {
        const ssize_t n = ::read(m_controlFd, buf, sizeof(buf));
        if (n > 0) {
            m_controlReadBuf.append(buf, static_cast<qsizetype>(n));
            continue;
        }
        if (n == 0) {
            if (m_controlNotifier) m_controlNotifier->setEnabled(false);
            break;
        }
        if (errno == EINTR) continue;
        break;
    }

    // A line longer than any frame is the view host's fault: it is stopped, not buffered without end.
    if (m_controlReadBuf.indexOf('\n') < 0 && m_controlReadBuf.size() > frames::kMaxLine) {
        m_controlReadBuf.clear();
        m_stoppingIntentionally = true;
        stopChildProcess(/*forceKill=*/true);
        emit surfaceFailed(m_spec.appName, QStringLiteral("the view host sent a control line over %1 bytes")
                                               .arg(frames::kMaxLine));
        return;
    }
    while (true) {
        const qsizetype nl = m_controlReadBuf.indexOf('\n');
        if (nl < 0) break;
        if (nl > frames::kMaxLine) {
            m_controlReadBuf.clear();
            m_stoppingIntentionally = true;
            stopChildProcess(/*forceKill=*/true);
            emit surfaceFailed(m_spec.appName, QStringLiteral("the view host sent a control line over %1 bytes")
                                                   .arg(frames::kMaxLine));
            return;
        }
        const QString line = QString::fromUtf8(m_controlReadBuf.left(nl)).trimmed();
        m_controlReadBuf.remove(0, nl + 1);
        if (!line.isEmpty()) {
            handleControlMessage(line);
        }
    }
}

bool WaylandProcessQmlSurface::takeConfinedReport(const QString& line) {
    m_confinedTimer.stop();
    QString why;
    if (line.startsWith(QLatin1String("CONFINED "))) {
        bool ok = false;
        const int abi = line.mid(9).toInt(&ok);
        if (!ok || abi < kViewHostAbiFloor) {
            why = QStringLiteral("it reported \"%1\", below the sandbox's floor").arg(line.left(64));
        } else if (const QString problem = kernelConfinementProblem(childPid()); !problem.isEmpty()) {
            why = QStringLiteral("it reported its confinement, but %1").arg(problem);
        } else {
            m_confined = true;
            m_confinedAbi = abi;
            qInfo().noquote() << "WaylandProcessQmlSurface: the view host for" << m_spec.appName
                              << "is confined, Landlock ABI" << abi;
            return true;
        }
#ifdef BASECAMP_VIEW_HOST_TESTING
    } else if (m_acceptUnconfinedControl && line == QLatin1String("UNCONFINED-CONTROL")) {
        m_confined = true;  // the gate's control: the same host, lcn_view_host_confine not called
        m_confinedAbi = 0;
        return true;
#endif
    } else if (line.startsWith(QLatin1String("ERROR:"))) {
        why = line.mid(6);
    } else {
        why = QStringLiteral("it sent \"%1\" before it reported its confinement").arg(line.left(64));
    }
    refuseUnconfinedHost(why);
    return false;
}

void WaylandProcessQmlSurface::refuseUnconfinedHost(const QString& why) {
    if (m_refusing) return;
    m_refusing = true;
    const quint64 generation = m_spawnGeneration;
    QPointer<WaylandProcessQmlSurface> self(this);
    QTimer::singleShot(0, this, [self, generation, why]() {
        if (!self || self->m_spawnGeneration != generation || !self->m_childProcess) return;
        qWarning().noquote() << "WaylandProcessQmlSurface: the view host for" << self->m_spec.appName
                             << "was ended:" << why;
        self->stopChildProcess(/*forceKill=*/true);
        emit self->surfaceFailed(self->m_spec.appName,
                                 QStringLiteral("%1's view did not open: its view host is not confined (%2)")
                                     .arg(self->m_spec.appName, why));
    });
}

void WaylandProcessQmlSurface::handleControlMessage(const QString& line) {
    // [G1063] Nothing is taken from a host before its `CONFINED` report: the first line is that, or
    // the host is ended.
    if (!m_confined) {
        takeConfinedReport(line);
        return;
    }
    if (line == QLatin1String("READY")) {
        m_loaded = true;
        m_hung = false;
        m_awaitingPong = false;
        if (m_container) m_container->setCurrentIndex(kPageSurface);
        // Kick off 2-second heartbeat watchdog (polling every watchdogIntervalMs/4 so
        // hang detection triggers promptly right after watchdogIntervalMs).
        m_watchdogTimer.start(qMax(100, m_watchdogIntervalMs / 4));
        // Send an immediate first heartbeat ping so callers can verify live responsiveness.
        sendPing();
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
        if (m_xdgShell && m_waylandClient) {
            m_lastWaylandPingSerial = m_xdgShell->ping(m_waylandClient);
        }
#endif
        sendActive();
        emit surfaceReady(m_spec.appName, m_container.data());
        return;
    }

    if (line.startsWith(QLatin1String("PONG:"))) {
        // The ping's number and its random word, as sent: only a host that read the ping has both.
        const QStringList parts = line.mid(5).split(QLatin1Char(':'));
        bool seqOk = false, nonceOk = false;
        const quint64 seq = parts.size() == 2 ? parts[0].toULongLong(&seqOk) : 0;
        const quint64 nonce = parts.size() == 2 ? parts[1].toULongLong(&nonceOk) : 0;
        if (seqOk && nonceOk && seq == m_pingSeq && nonce == m_pingNonce) {
            m_awaitingPong = false;
            ++m_successfulPongs;
            if (m_hung) {
                m_hung = false;
                if (m_container) m_container->setCurrentIndex(kPageSurface);
            }
            emit heartbeatPongReceived(seq);
        }
        return;
    }

    if (line.startsWith(QLatin1String("PICK:"))) {
        handlePickRequest(line.mid(5));
        return;
    }

    if (m_frames && m_frames->handle(line)) return;

    if (line == QLatin1String("BACKEND_CRASHED")) {
        if (!m_backendGoneReported) {
            m_backendGoneReported = true;
            emit backendCrashed(m_spec.appName);
        }
        return;
    }

    if (line.startsWith(QLatin1String("ERROR:"))) {
        const QString err = line.mid(6);
        m_stoppingIntentionally = true;
        stopChildProcess(/*forceKill=*/false);
        emit surfaceFailed(m_spec.appName, err);
        return;
    }
}

void WaylandProcessQmlSurface::onChildOutput() {
    if (m_outputFd < 0) return;
    constexpr qsizetype kMaxLine = 2048;
    constexpr qint64 kMaxLoggedPerStart = 1024 * 1024;
    char buf[4096];
    while (true) {
        const ssize_t n = ::read(m_outputFd, buf, sizeof(buf));
        if (n > 0) {
            m_childOutputBuf.append(buf, static_cast<qsizetype>(n));
            if (m_childOutputBuf.size() > 64 * kMaxLine) break;  // logged below, then read again
            continue;
        }
        if (n == 0) {
            if (m_outputNotifier) m_outputNotifier->setEnabled(false);
            break;
        }
        if (errno == EINTR) continue;
        break;
    }
    qsizetype nl = -1;
    while ((nl = m_childOutputBuf.indexOf('\n')) >= 0 || m_childOutputBuf.size() > kMaxLine) {
        const qsizetype take = nl >= 0 ? nl : kMaxLine;
        const QByteArray line = m_childOutputBuf.left(std::min(take, kMaxLine));
        m_childOutputBuf.remove(0, nl >= 0 ? nl + 1 : take);
        if (m_childOutputLogged >= kMaxLoggedPerStart) continue;
        // The whole line, prefix included: an empty one still costs its "[view host <app> ]" (Fable's log
        // review §4.2).
        m_childOutputLogged += line.size() + m_spec.appName.toUtf8().size() + 14;
        if (m_childOutputLogged >= kMaxLoggedPerStart) {
            qWarning().noquote() << "[view host" << m_spec.appName << "] more output dropped";
            continue;
        }
        // The app's text: control characters (escape sequences, carriage returns) are not passed on.
        QString text = QString::fromUtf8(line);
        for (QChar& c : text) {
            if (c.unicode() < 0x20 && c != QLatin1Char('\t')) c = QLatin1Char('?');
            else if (c.unicode() == 0x7f || (c.unicode() >= 0x80 && c.unicode() < 0xa0)) c = QLatin1Char('?');
        }
        qInfo().noquote() << "[view host" << m_spec.appName << "]" << text;
    }
}

void WaylandProcessQmlSurface::handlePickRequest(const QString& rest) {
    // PICK:<seq>:<base64 JSON {title, filter}> from the view host; the answer names the same seq.
    const qsizetype colon = rest.indexOf(QLatin1Char(':'));
    bool ok = false;
    const quint64 seq = rest.left(colon < 0 ? rest.size() : colon).toULongLong(&ok);
    if (!ok) return;
    if (!m_spec.pickFile || !m_spec.viewConnection) {
        sendControlLine(QStringLiteral("PICK_FAILED:%1:unavailable").arg(seq));
        return;
    }
    const QJsonObject ask =
        QJsonDocument::fromJson(QByteArray::fromBase64(rest.mid(colon + 1).toLatin1())).object();
    const quint64 generation = m_spawnGeneration;
    QPointer<WaylandProcessQmlSurface> self(this);
    m_spec.pickFile(ask.value(QStringLiteral("title")).toString(), ask.value(QStringLiteral("filter")).toString(),
                    [self, seq, generation](const QVariantMap& result, const QString& errorCode) {
                        // A child started since the pick has a new view connection, and the id
                        // was the old one's: it gets nothing.
                        if (!self || self->m_spawnGeneration != generation) return;
                        if (!errorCode.isEmpty()) {
                            self->sendControlLine(QStringLiteral("PICK_FAILED:%1:%2").arg(seq).arg(errorCode));
                            return;
                        }
                        const QByteArray json =
                            QJsonDocument(QJsonObject::fromVariantMap(result)).toJson(QJsonDocument::Compact);
                        self->sendControlLine(
                            QStringLiteral("PICKED:%1:%2").arg(seq).arg(QString::fromLatin1(json.toBase64())));
                    });
}

void WaylandProcessQmlSurface::sendPing() {
    // A random word in each ping (Fable's Q3/Q9 addendum): the host echoes the line, so a pong that
    // carries it proves the host read this ping. The number alone could be counted up without reading.
    ++m_pingSeq;
    m_pingNonce = QRandomGenerator::system()->generate64();
    m_awaitingPong = true;
    m_pingSentTimer.restart();
    sendControlLine(QStringLiteral("PING:%1:%2").arg(m_pingSeq).arg(m_pingNonce));
}

void WaylandProcessQmlSurface::onWatchdogTick() {
    if (!isChildRunning()) {
        m_watchdogTimer.stop();
        return;
    }

    if (m_awaitingPong) {
        if (m_pingSentTimer.elapsed() >= m_watchdogIntervalMs) {
            if (!m_hung) {
                m_hung = true;
                m_watchdogTimer.stop();
                qWarning().noquote()
                    << "WaylandProcessQmlSurface: view" << m_spec.appName
                    << "did not respond to heartbeat within" << m_watchdogIntervalMs << "ms";
                if (m_hungLabel) {
                    m_hungLabel->setText(
                        QStringLiteral("App Unresponsive — %1 froze (%2 ms without heartbeat)")
                            .arg(m_spec.appName)
                            .arg(m_pingSentTimer.elapsed()));
                }
                if (m_container) m_container->setCurrentIndex(kPageHung);
                emit surfaceHung(m_spec.appName);
                if (m_autoRecoverOnHang) {
                    killAndRecover();
                }
            }
        }
        return;
    }

    sendPing();
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    if (m_xdgShell && m_waylandClient) {
        m_lastWaylandPingSerial = m_xdgShell->ping(m_waylandClient);
    }
#endif
}

void WaylandProcessQmlSurface::onChildFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    m_watchdogTimer.stop();
    m_confinedTimer.stop();
    // A host that ended before it reported its confinement is not a crash: the view does not open.
    // Its reason, if it wrote one (core's refusal), is on the control socket.
    if (!m_confined && !m_stoppingIntentionally) {
        onControlReadable();
        refuseUnconfinedHost(QStringLiteral("it exited (code %1) before it reported its confinement").arg(exitCode));
        closeControlSocket();
        closeOutputSocket();
        return;
    }
    closeControlSocket();
    closeOutputSocket();
    m_awaitingPong = false;

    if (m_stoppingIntentionally) {
        return;
    }

    const int reportedCode = (exitStatus == QProcess::CrashExit && exitCode == 0) ? -1 : exitCode;
    qWarning().noquote() << "WaylandProcessQmlSurface: child basecamp-qml-host for"
                         << m_spec.appName << "exited unexpectedly (code" << reportedCode << ")";
    if (m_crashedLabel) {
        m_crashedLabel->setText(
            QStringLiteral("View Process Stopped — %1 exited (code %2)")
                .arg(m_spec.appName)
                .arg(reportedCode));
    }
    if (m_container) m_container->setCurrentIndex(kPageCrashed);
    emit surfaceCrashed(m_spec.appName, reportedCode);
}

void WaylandProcessQmlSurface::startHost() {
    stopHost();
    if (m_spec.backendModule.isEmpty() || !m_spec.viewConnection) return;
    m_host = std::make_unique<ShellViewHost>(m_spec.appName, m_spec.viewConnection, SaveRecords::shared());
    m_host->setDialogParent(m_hostQuickWidget.data());
    if (m_hostQuickWidget)
        m_host->setActive(m_hostQuickWidget->property(InProcessQmlSurface::kActiveProperty).toBool());
    QPointer<WaylandProcessQmlSurface> self(this);
    const quint64 generation = m_spawnGeneration;
    m_frames = std::make_unique<ShellFileFrames>(
        m_host.get(),
        [self, generation](const QString& line) {
            if (self && self->m_spawnGeneration == generation) self->sendControlLine(line);
        },
        [self, generation](const std::vector<std::uint8_t>& frame) {
            if (self && self->m_spawnGeneration == generation) self->sendControlBytes(frame.data(), frame.size());
        });
}

void WaylandProcessQmlSurface::stopHost() {
    m_frames.reset();
    m_host.reset();
}

bool WaylandProcessQmlSurface::setDensity(const QString& density) {
    // \A and \z, as V1's checks: `$` would let one trailing newline through (Fable's hold addendum).
    static const QRegularExpression word(QStringLiteral("\\A[a-z]{0,32}\\z"));
    if (!word.match(density).hasMatch()) {
        qWarning().noquote() << "WaylandProcessQmlSurface: not passing a density that is not one word to"
                             << m_spec.appName;
        return false;
    }
    m_density = density;
    m_densitySet = true;
    if (m_childProcess && m_childProcess->state() != QProcess::NotRunning)
        sendControlLine(QStringLiteral("DENSITY:") + m_density);
    return true;
}

void WaylandProcessQmlSurface::sendActive() {
    if (m_host) sendControlLine(QStringLiteral("ACTIVE:%1").arg(m_host->isActive() ? 1 : 0));
}

bool WaylandProcessQmlSurface::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_hostQuickWidget && event->type() == QEvent::DynamicPropertyChange &&
        static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == InProcessQmlSurface::kActiveProperty) {
        const bool active = m_hostQuickWidget->property(InProcessQmlSurface::kActiveProperty).toBool();
        if (m_host && m_host->isActive() != active) {
            m_host->setActive(active);
            sendActive();
        }
    }
    return IViewSurfaceHost::eventFilter(watched, event);
}

void WaylandProcessQmlSurface::closeOutputSocket() {
    if (m_outputFd >= 0) onChildOutput();  // what the host wrote last, then the socket goes
    if (m_outputNotifier) {
        m_outputNotifier->setEnabled(false);
        m_outputNotifier.reset();
    }
    closeFd(m_outputFd);
}

void WaylandProcessQmlSurface::closeControlSocket() {
    if (m_controlNotifier) {
        m_controlNotifier->setEnabled(false);
        m_controlNotifier.reset();
    }
    closeFd(m_controlFd);
}

void WaylandProcessQmlSurface::stopChildProcess(bool forceKill) {
    m_stoppingIntentionally = true;
    m_watchdogTimer.stop();
    m_confinedTimer.stop();
    m_awaitingPong = false;

    if (m_childProcess) {
        m_childProcess->disconnect(this);
        if (m_childProcess->state() != QProcess::NotRunning) {
            if (!forceKill) {
                sendControlLine(QStringLiteral("QUIT"));
                if (!m_childProcess->waitForFinished(1000)) {
                    m_childProcess->terminate();
                    if (!m_childProcess->waitForFinished(1000)) {
                        m_childProcess->kill();
                        m_childProcess->waitForFinished(2000);
                    }
                }
            } else {
                m_childProcess->kill();
                m_childProcess->waitForFinished(2000);
            }
        }
        m_childProcess.reset();
    }

    // Its saves end (their new files removed) and its dialogs answer nobody.
    stopHost();
    closeControlSocket();
    closeOutputSocket();
    m_confined = false;
    m_confinedAbi = 0;
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    if (m_shellItem) {
        m_shellItem->setShellSurface(nullptr);
        delete m_shellItem;
        m_shellItem = nullptr;
    }
    if (m_compositor && m_compositor->isCreated()) {
        // Flush pending Wayland disconnect events while compositor is still alive.
        m_compositor->processWaylandEvents();
    }
    m_waylandClient = nullptr;
    m_xdgToplevel = nullptr;
#endif
    m_waylandSurfaceMapped = false;
}

void WaylandProcessQmlSurface::teardownAll() {
    stopChildProcess(/*forceKill=*/false);
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    if (m_output) {
        delete m_output;
        m_output = nullptr;
    }
    if (m_xdgShell) {
        delete m_xdgShell;
        m_xdgShell = nullptr;
    }
    if (m_compositor) {
        delete m_compositor;
        m_compositor = nullptr;
    }
#endif
    if (m_container) {
        if (m_container->parent() == nullptr) {
            delete m_container;
        } else {
            m_container->deleteLater();
        }
        m_container = nullptr;
    }
    m_hostQuickWidget = nullptr;
    m_loaded = false;
}

}  // namespace logos::views

#endif  // Q_OS_LINUX
