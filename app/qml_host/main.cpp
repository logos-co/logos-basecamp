// basecamp-qml-host — Linux out-of-process QML view host (§1B.2).
//
// Runs a single UI app's pure QML view inside an isolated Qt6 process:
//   - Connects to parent Logos Basecamp over an inherited socketless
//     `WAYLAND_SOCKET=<fd>` (`QT_QPA_PLATFORM=wayland`, `wl_shm` software mode
//     by default or GPU mode when explicitly enabled).
//   - Instantiates `QmlSandbox` + `LogosQmlBridge` v2 bound strictly 1:1 to the
//     app's single `<app>_backend` over `basecamp.sock` ([BC-C2]), or zero routes
//     for passive asset packages (`modules: []`).
//   - Applies optional Linux Landlock + `PR_SET_NO_NEW_PRIVS` confinement when
//     `BASECAMP_QML_HOST_SANDBOX=1` (gracefully handling outer container/Nix
//     sandboxes where nested Landlock may return ENOSYS/EOPNOTSUPP/EPERM).
//   - Answers parent heartbeat `PING:<seq>` messages directly on the Qt GUI
//     event loop (`--control-fd`) alongside Wayland `xdg_wm_base.ping`, so a
//     hostile QML `while(true){}` freezes only this child process while parent
//     Logos Basecamp detects the hang within ~2 s and recovers cleanly.

#include "LogosQmlBridge.h"
#include "lcn/DaemonBridgeClient.h"
#include "restricted/QmlSandbox.h"

#include <logos/qt/contract_desc.hpp>

#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickView>
#include <QSocketNotifier>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <memory>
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

void writeAllNonBlocking(int fd, const QByteArray& line) {
    if (fd < 0 || line.isEmpty()) return;
    const char* ptr = line.constData();
    qsizetype remaining = line.size();
    while (remaining > 0) {
        const ssize_t n = ::write(fd, ptr, static_cast<std::size_t>(remaining));
        if (n > 0) {
            ptr += n;
            remaining -= n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
}

void sendControlLine(int fd, const QString& line) {
    if (fd < 0) return;
    QString sanitized = line;
    sanitized.replace(QLatin1Char('\r'), QLatin1Char(' '));
    sanitized.replace(QLatin1Char('\n'), QLatin1Char(' '));
    writeAllNonBlocking(fd, sanitized.toUtf8() + '\n');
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

void applyOptionalLinuxSandbox(const QString& installDir,
                               const QString& appLibDir,
                               const QString& bridgeSocketPath,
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
    // Bridge socket directory (for basecamp.sock connect only, if configured)
    if (!bridgeSocketPath.isEmpty()) {
        allowLandlockPath(rulesetFd, QFileInfo(bridgeSocketPath).absolutePath(),
                          readOnlyAccess | LANDLOCK_ACCESS_FS_WRITE_FILE);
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
    (void)bridgeSocketPath;
    (void)gpuMode;
#endif  // BASECAMP_HAS_LINUX_LANDLOCK
}

#endif  // Q_OS_LINUX

QString normalizeAppIdent(const QString& s) {
    QString out = s;
    out.replace(QLatin1Char('-'), QLatin1Char('_'));
    return out;
}

bool backendMatchesApp(const QString& appName, const QString& backendModule) {
    if (backendModule.isEmpty()) return true;
    const QString normApp = normalizeAppIdent(appName);
    const QString normMod = normalizeAppIdent(backendModule);
    return normMod == normApp || normMod == normApp + QStringLiteral("_backend");
}

}  // namespace

int main(int argc, char* argv[]) {
#ifdef Q_OS_LINUX
    ::signal(SIGPIPE, SIG_IGN);
    // Automatically terminate if the parent Logos Basecamp process dies violently.
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif

    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("basecamp-qml-host"));
    QCoreApplication::setOrganizationName(QStringLiteral("Logos"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Logos Basecamp out-of-process QML view host"));
    parser.addHelpOption();

    QCommandLineOption appNameOpt(QStringLiteral("app-name"), QStringLiteral("UI app identifier"), QStringLiteral("name"));
    QCommandLineOption installDirOpt(QStringLiteral("install-dir"), QStringLiteral("Verified app root dir"), QStringLiteral("dir"));
    QCommandLineOption qmlOpt(QStringLiteral("qml"), QStringLiteral("Entry QML file path"), QStringLiteral("path"));
    QCommandLineOption appLibDirOpt(QStringLiteral("app-lib-dir"), QStringLiteral("Vetted Logos QML lib dir"), QStringLiteral("dir"));
    QCommandLineOption backendOpt(QStringLiteral("backend-module"), QStringLiteral("Bound <app>_backend module"), QStringLiteral("module"));
    QCommandLineOption bridgeSockOpt(QStringLiteral("bridge-socket"), QStringLiteral("basecamp.sock path"), QStringLiteral("path"));
    QCommandLineOption schemaOpt(QStringLiteral("schema"), QStringLiteral("Verified .lcnbd schema path"), QStringLiteral("path"));
    QCommandLineOption rootHexOpt(QStringLiteral("contract-root"), QStringLiteral("Expected 64-hex contract root"), QStringLiteral("hex"));
    QCommandLineOption prefetchOpt(QStringLiteral("prefetch-model"), QStringLiteral("Model to prefetch"), QStringLiteral("model"));
    QCommandLineOption widthOpt(QStringLiteral("width"), QStringLiteral("Initial width"), QStringLiteral("px"), QStringLiteral("800"));
    QCommandLineOption heightOpt(QStringLiteral("height"), QStringLiteral("Initial height"), QStringLiteral("px"), QStringLiteral("600"));
    QCommandLineOption controlFdOpt(QStringLiteral("control-fd"), QStringLiteral("Inherited control socket fd"), QStringLiteral("fd"), QStringLiteral("-1"));

    parser.addOptions({
        appNameOpt, installDirOpt, qmlOpt, appLibDirOpt,
        backendOpt, bridgeSockOpt, schemaOpt, rootHexOpt,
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
    const QString bridgeSocket = parser.value(bridgeSockOpt);
    const QString schemaPath = parser.value(schemaOpt);
    const QString contractRootHex = parser.value(rootHexOpt);
    const QStringList prefetchModels = parser.values(prefetchOpt);
    const int initWidth = qMax(64, parser.value(widthOpt).toInt());
    const int initHeight = qMax(64, parser.value(heightOpt).toInt());
    const int controlFd = parser.value(controlFdOpt).toInt();

#ifndef Q_OS_LINUX
    Q_UNUSED(controlFd);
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

    // [BC-C2]: enforce strict 1:1 app -> <app>_backend binding locally as well.
    if (!backendModule.isEmpty() && !backendMatchesApp(appName, backendModule)) {
        return failAndExit(QStringLiteral("BC-C2 violation: backend '%1' does not match app '%2'")
                               .arg(backendModule, appName));
    }

    const bool gpuMode = (qEnvironmentVariableIntValue("BASECAMP_QML_HOST_GPU") == 1);

    auto* bridge = new LogosQmlBridge(&app);
    std::shared_ptr<logos::lcn::DaemonBridgeClient> bridgeClient;
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession;
    std::shared_ptr<logos::qt::ContractDescription> contractDesc;

    if (!backendModule.isEmpty() && !bridgeSocket.isEmpty()) {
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

        bridgeClient = std::make_shared<logos::lcn::DaemonBridgeClient>(bridgeSocket.toStdString());
        std::string err;
        if (!bridgeClient->connectAppChannel(&err, 5000)) {
            return failAndExit(QStringLiteral("Failed to connect to basecamp.sock: %1")
                                   .arg(QString::fromStdString(err)));
        }

        logos::lcn::OpenSessionSpec openSpec;
        openSpec.app_id = appName.toStdString();
        openSpec.target_module = backendModule.toStdString();
        // Omit `schema_cbor` (`logos.schema_response` != `.lcnbd`); `basecamp_bridge`
        // fetches & validates the provider's live schema against `expected_contract_root`.
        if (!contractRootHex.isEmpty()) {
            const QByteArray rootBytes = QByteArray::fromHex(contractRootHex.toLatin1());
            if (rootBytes.size() == 32) {
                std::copy_n(reinterpret_cast<const std::uint8_t*>(rootBytes.constData()),
                            32, openSpec.expected_contract_root.begin());
            }
        } else if (contractDesc) {
            openSpec.expected_contract_root = contractDesc->primary_root;
        }

        routeSession = bridgeClient->openAppSession(openSpec, &err, 15000);
        if (!routeSession) {
            return failAndExit(QStringLiteral("Failed to open 1:1 session to %1: %2")
                                   .arg(backendModule, QString::fromStdString(err)));
        }

        if (contractDesc) {
            bridge->registerViewModule(backendModule, routeSession, contractDesc, prefetchModels);
            if (appName != backendModule) {
                bridge->registerViewModuleAlias(appName, backendModule);
            }
        }
    }

    // Optional Landlock + PR_SET_NO_NEW_PRIVS confinement (applied AFTER opening the
    // single 1:1 `basecamp.sock` fd and BEFORE opening/parsing any untrusted QML source,
    // so `<session>/run` does not even need to be in the child's Landlock ruleset!).
    applyOptionalLinuxSandbox(installDir, appLibDir, /*bridgeSocket=*/QString(), gpuMode);

    QObject::connect(bridge, &LogosQmlBridge::viewModuleCrashed, &app, [controlFd](const QString&) {
        sendControlLine(controlFd, QStringLiteral("BACKEND_CRASHED"));
    });

    QQuickView view;
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.setTitle(appName);
    view.resize(initWidth, initHeight);

    // Control socket reader on the Qt GUI thread: handles PING -> PONG, RESIZE, QUIT.
    // Because this runs strictly on the main GUI thread, a hostile QML `while(true){}`
    // wedges this notifier immediately and triggers parent Basecamp's 2-second watchdog.
    QByteArray ctrlBuf;
    std::unique_ptr<QSocketNotifier> ctrlNotifier;
    if (controlFd >= 0) {
        ctrlNotifier = std::make_unique<QSocketNotifier>(controlFd, QSocketNotifier::Read);
        QObject::connect(ctrlNotifier.get(), &QSocketNotifier::activated, &app, [&]() {
            char tmp[512];
            while (true) {
                const ssize_t n = ::read(controlFd, tmp, sizeof(tmp));
                if (n > 0) {
                    ctrlBuf.append(tmp, static_cast<qsizetype>(n));
                    continue;
                }
                if (n == 0) {
                    // Parent closed control pipe -> exit cleanly with zero orphans.
                    ctrlNotifier->setEnabled(false);
                    app.quit();
                    return;
                }
                if (errno == EINTR) continue;
                break;
            }
            while (true) {
                const qsizetype nl = ctrlBuf.indexOf('\n');
                if (nl < 0) break;
                const QString line = QString::fromUtf8(ctrlBuf.left(nl)).trimmed();
                ctrlBuf.remove(0, nl + 1);
                if (line.startsWith(QLatin1String("PING:"))) {
                    const QString seq = line.mid(5);
                    sendControlLine(controlFd, QStringLiteral("PONG:") + seq);
                } else if (line.startsWith(QLatin1String("RESIZE:"))) {
                    const QStringList parts = line.mid(7).split(QLatin1Char(':'));
                    if (parts.size() == 2) {
                        const int w = parts[0].toInt();
                        const int h = parts[1].toInt();
                        if (w >= 16 && h >= 16) view.resize(w, h);
                    }
                } else if (line == QLatin1String("QUIT")) {
                    app.quit();
                    return;
                }
            }
        });
    }

    auto mountQml = [&]() {
        if (QQmlEngine* engine = view.engine()) {
            ::QmlSandbox::configure(engine, installDir, qmlPath, appLibDir, appName);
            engine->setBaseUrl(QUrl::fromLocalFile(installDir + QLatin1Char('/')));
        }
        QQmlEngine::setObjectOwnership(bridge, QQmlEngine::CppOwnership);
        view.rootContext()->setContextProperty(QStringLiteral("logos"), bridge);
        view.rootContext()->setContextProperty(QStringLiteral("isActiveTab"), true);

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
    if (routeSession) routeSession->close();
    if (bridgeClient) bridgeClient->disconnect();
    if (controlFd >= 0) ::close(controlFd);
    return rc;
#endif
}
