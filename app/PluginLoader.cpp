#include "PluginLoader.h"

#include "CoreDependencyLoader.h"
#include "CoreModuleManager.h"
#include "IntentBridgeAdapter.h"
#include "LogosQmlBridge.h"
#include "intents/IntentsModuleHost.h"
#include "lcn/DaemonBridgeClient.h"
#include "lcn/LcnCoreRuntime.h"
#include "utils/BasecampAppMeta.h"
#include "utils/DependencyEntry.h"
#include "utils/InstalledIntegrity.h"
#include "views/IViewSurfaceHost.h"
#include "views/InProcessQmlSurface.h"
#ifdef Q_OS_LINUX
#include "views/WaylandProcessQmlSurface.h"
#endif

#include <logos/qt/contract_desc.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMutexLocker>
#include <QPointer>
#include <QQuickWidget>
#include <QScreen>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {

constexpr int kBackendReadyTimeoutMs = 30000;

int spinnerPaintDelayMs()
{
    qreal hz = 0;
    if (const QScreen* screen = QGuiApplication::primaryScreen())
        hz = screen->refreshRate();
    if (hz < 1.0) hz = 60.0;
    return qBound(16, static_cast<int>(std::ceil(2000.0 / hz)), 50);
}

QString findLcnbdSchema(const PluginLoadRequest& request)
{
    if (!request.schemaPath.isEmpty() && QFileInfo::exists(request.schemaPath))
        return request.schemaPath;
    if (request.installDir.isEmpty() || request.backendModule.isEmpty())
        return {};
    const QDir dir(request.installDir);
    const QStringList candidates = {
        dir.filePath(request.backendModule + QStringLiteral(".lcnbd")),
        dir.filePath(QStringLiteral("schemas/") + request.backendModule + QStringLiteral(".lcnbd")),
        dir.filePath(QStringLiteral("ui/") + request.backendModule + QStringLiteral(".lcnbd")),
    };
    for (const QString& c : candidates) {
        if (QFileInfo::exists(c))
            return c;
    }
    return {};
}

std::vector<std::uint8_t> hexToBytes(const QString& hex)
{
    const QByteArray raw = QByteArray::fromHex(hex.toLatin1());
    return std::vector<std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(raw.constData()),
        reinterpret_cast<const std::uint8_t*>(raw.constData()) + raw.size());
}

}  // namespace

PluginLoader::PluginLoader(CoreModuleManager* coreModuleManager, QObject* parent)
    : QObject(parent)
    , m_coreModuleManager(coreModuleManager)
{
    m_depLoader = new CoreDependencyLoader(this);
}

void PluginLoader::load(const PluginLoadRequest& request)
{
    if (isLoading(request.name)) {
        qDebug() << "Plugin" << request.name << "is already loading";
        return;
    }

    setLoading(request.name, true);

    QTimer::singleShot(spinnerPaintDelayMs(), this, [this, request]() {
        startLoad(request);
    });
}

bool PluginLoader::isLoading(const QString& name) const
{
    QMutexLocker lock(&m_mutex);
    return m_loading.contains(name);
}

QStringList PluginLoader::loadingPlugins() const
{
    QMutexLocker lock(&m_mutex);
    return m_loading.values();
}

void PluginLoader::setLoading(const QString& name, bool loading)
{
    {
        QMutexLocker lock(&m_mutex);
        if (loading)
            m_loading.insert(name);
        else
            m_loading.remove(name);
    }
    emit loadingChanged();
}

void PluginLoader::startLoad(const PluginLoadRequest& request)
{
    const QStringList opened{
        request.qmlViewPath,
        request.mainFilePath,
        request.installDir.isEmpty() ? QString() : request.installDir + QStringLiteral("/manifest.json"),
        request.installDir.isEmpty() ? QString() : request.installDir + QStringLiteral("/ui/basecamp-app.cbor"),
    };
    const QString root = m_installedAppsRoot;
    const bool installed = std::any_of(opened.cbegin(), opened.cend(), [&root](const QString& path) {
        return logos::integrity::placementUnder(path, root).inside;
    });
    if (!installed) {
        startLoadVerified(request);
        return;
    }

    QPointer<PluginLoader> self(this);
    QThreadPool::globalInstance()->start([self, request, opened, root]() {
        QString failedDir;
        const auto problem = logos::integrity::problemWithAny(opened, root, &failedDir);
        QMetaObject::invokeMethod(qApp, [self, request, problem, failedDir]() {
            if (!self) return;
            if (problem.isEmpty()) {
                self->startLoadVerified(request);
                return;
            }
            qWarning().noquote() << "Refusing to load" << request.name << "-" << problem.what;
            self->setLoading(request.name, false);
            emit self->pluginLoadFailed(request.name, logos::integrity::refusalMessage(
                request.name, request.name, failedDir, problem));
        }, Qt::QueuedConnection);
    });
}

void PluginLoader::startLoadVerified(const PluginLoadRequest& incoming)
{
    PluginLoadRequest request = incoming;

    // Enrich from verified `ui/basecamp-app.cbor` (`lcn.basecamp_app_meta.v1`) if present.
    if (!request.installDir.isEmpty()) {
        const QString metaPath = QDir(request.installDir).filePath(QStringLiteral("ui/basecamp-app.cbor"));
        if (QFileInfo::exists(metaPath)) {
            QString metaErr;
            if (auto meta = logos::lcn::BasecampAppMeta::parseFile(metaPath, &metaErr)) {
                if (request.qmlViewPath.isEmpty() && !meta->mainQml.isEmpty())
                    request.qmlViewPath = QDir(request.installDir).filePath(meta->mainQml);
                if (request.backendModule.isEmpty() && !meta->backendModule.isEmpty())
                    request.backendModule = meta->backendModule;
            } else {
                qWarning().noquote() << "PluginLoader: invalid ui/basecamp-app.cbor for"
                                     << request.name << ":" << metaErr;
            }
        }
    }

    if (!request.backendModule.isEmpty()) {
        auto refuse = [this, &request](const QString& why) {
            qWarning() << "Refusing the backend of" << request.name << ":" << why;
            setLoading(request.name, false);
            emit pluginLoadFailed(request.name,
                QStringLiteral("Could not register the backend of ") + request.name);
        };
        // Strict 1:1 app-to-backend binding ([BC-C2]): an app may ONLY bind `<app>_backend`.
        if (request.backendModule != request.name + QStringLiteral("_backend")) {
            refuse(QStringLiteral("its backend must be named ") + request.name
                   + QStringLiteral("_backend, not ") + request.backendModule);
            return;
        }
        if (!m_coreModuleManager) {
            refuse(QStringLiteral("no core runtime"));
            return;
        }
        if (!request.mainFilePath.isEmpty()) {
            const QString registered = m_coreModuleManager->registerModuleFile(request.mainFilePath);
            if (!registered.isEmpty())
                m_registeredBackends.insert(request.backendModule);
        } else {
            m_registeredBackends.insert(request.backendModule);
        }
        if (!request.coreDependencies.contains(request.backendModule))
            request.coreDependencies.append(request.backendModule);
    }

    if (request.coreDependencies.isEmpty() && request.optionalCoreDependencies.isEmpty()) {
        mountSurface(request);
        return;
    }

    loadCoreDependencies(request);
}

void PluginLoader::loadCoreDependencies(const PluginLoadRequest& request)
{
    QStringList depNames;
    for (const QVariant& dep : request.coreDependencies) {
        const logos::DependencyEntry entry = logos::readDependencyEntry(dep);
        if (entry.kind == logos::DependencyEntryKind::Unrecognised) {
            qWarning() << "Unrecognised core dependency entry" << dep
                       << "for" << request.name << "- refusing to load";
            setLoading(request.name, false);
            emit pluginLoadFailed(request.name,
                QStringLiteral("Unrecognised dependency entry in ")
                    + request.name + QStringLiteral("'s manifest"));
            return;
        }
        depNames << entry.name;
    }

    QStringList optionalDepNames;
    for (const QVariant& dep : request.optionalCoreDependencies) {
        const logos::DependencyEntry entry = logos::readDependencyEntry(dep);
        if (entry.kind == logos::DependencyEntryKind::Unrecognised) {
            qWarning() << "Unrecognised optional dependency entry" << dep
                       << "for" << request.name << "- skipping";
            continue;
        }
        optionalDepNames << entry.name;
    }

    m_depLoader->enqueue(depNames, optionalDepNames,
        [core = m_coreModuleManager, name = request.name](const QString& dep, bool required) {
            if (!core) return false;
            if (core->loadModule(dep)) return true;
            if (!required) {
                qInfo() << "Optional dependency" << dep << "for" << name
                        << "is unavailable; continuing without it";
            }
            return false;
        },
        [this, request]() {
            mountSurface(request);
        },
        [this, request](const QString& failedDependency) {
            qWarning() << "Failed to load core dependency" << failedDependency
                       << "for" << request.name;
            setLoading(request.name, false);
            const auto refused = m_coreModuleManager
                ? m_coreModuleManager->lastRefusal(failedDependency)
                : logos::integrity::Preflight();
            emit pluginLoadFailed(request.name, refused.refusal.isEmpty()
                ? QStringLiteral("Failed to load core dependencies for ") + request.name
                : logos::integrity::refusalMessage(request.name, refused.culprit,
                                                   refused.culpritDir, refused.problem));
        });
}

void PluginLoader::mountSurface(const PluginLoadRequest& request)
{
    if (request.qmlViewPath.isEmpty() || !QFile::exists(request.qmlViewPath)) {
        setLoading(request.name, false);
        emit pluginLoadFailed(request.name,
            QStringLiteral("QML view file not found: ") + request.qmlViewPath);
        return;
    }

    logos::views::ViewSurfaceSpec spec;
    spec.appName = request.name;
    spec.installDir = request.installDir;
    spec.qmlViewPath = request.qmlViewPath;
    spec.iconPath = request.iconPath;
    spec.hotReloadDir = request.hotReloadDir;
    spec.backendModule = request.backendModule;
    spec.schemaPath = findLcnbdSchema(request);
    spec.expectedContractRootHex = request.expectedContractRootHex;
    spec.prefetchModels = request.prefetchModels;
    spec.readyTimeoutMs = kBackendReadyTimeoutMs;

    bool useProcessIsolation = false;
#if defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR)
    const QString isolationMode = qEnvironmentVariable("BASECAMP_VIEW_ISOLATION").trimmed().toLower();
    if ((isolationMode == QLatin1String("process") || isolationMode == QLatin1String("wayland") ||
         isolationMode == QLatin1String("1")) &&
        request.hotReloadDir.isEmpty() &&
        logos::views::WaylandProcessQmlSurface::isAvailable()) {
        useProcessIsolation = true;
    }
#endif

    // Open 1:1 `DaemonAppRouteSession` over `basecamp.sock` if and only if the app
    // declares `<app>_backend`. Passive `modules: []` asset packs receive ZERO routes ([BC-C2]).
    if (!request.backendModule.isEmpty()) {
        auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
        if (lcn && lcn->bridgeClient()) {
            spec.bridgeSocketPath = lcn->bridgeSocketPath();
            if (!useProcessIsolation) {
                std::vector<std::uint8_t> schemaBytes;
                const QString& schemaFile = spec.schemaPath;
                if (!schemaFile.isEmpty()) {
                    QFile f(schemaFile);
                    if (f.open(QIODevice::ReadOnly)) {
                        const QByteArray raw = f.readAll();
                        schemaBytes.assign(
                            reinterpret_cast<const std::uint8_t*>(raw.constData()),
                            reinterpret_cast<const std::uint8_t*>(raw.constData()) + raw.size());
                        auto parsed = logos::qt::ContractDescription::parse_lcnbd(schemaBytes);
                        if (parsed) {
                            spec.contractDesc = std::move(*parsed);
                        } else {
                            qWarning().noquote() << "PluginLoader: failed to parse" << schemaFile
                                                 << ":" << QString::fromStdString(parsed.error());
                        }
                    }
                }

                logos::lcn::OpenSessionSpec openSpec;
                openSpec.app_id = request.name.toStdString();
                openSpec.target_module = request.backendModule.toStdString();
                // Omit `schema_cbor` (which expects `logos.schema_response`, not `.lcnbd`) so
                // `basecamp_bridge` fetches & validates the provider's schema against `expected_contract_root`.
                if (!request.expectedContractRootHex.isEmpty()) {
                    const auto expectedRoot = hexToBytes(request.expectedContractRootHex);
                    if (expectedRoot.size() == 32)
                        std::copy_n(expectedRoot.begin(), 32, openSpec.expected_contract_root.begin());
                } else if (spec.contractDesc) {
                    openSpec.expected_contract_root = spec.contractDesc->primary_root;
                }

                std::string bridgeErr;
                auto session = lcn->bridgeClient()->openAppSession(openSpec, &bridgeErr);
                if (!session) {
                    setLoading(request.name, false);
                    emit pluginLoadFailed(request.name,
                        QStringLiteral("Failed to open daemon bridge session for %1: %2")
                            .arg(request.backendModule, QString::fromStdString(bridgeErr)));
                    return;
                }
                spec.routeSession = std::move(session);
            }
        }
    }

    QPointer<IntentBridgeAdapter> adapter(m_intentAdapter);
    QPointer<IntentsModuleHost> intentsHost(m_intentsHost);
    const QString appName = request.name;
    const QString backendMod = request.backendModule;
    spec.beforeSetSource = [adapter, intentsHost, appName, backendMod](LogosQmlBridge* bridge, QQuickWidget* qw) {
        if (adapter && bridge)
            adapter->attach(appName, bridge);
        if (intentsHost && qw && !backendMod.isEmpty())
            intentsHost->watchView(appName, qw);
    };

    logos::views::IViewSurfaceHost* surface = nullptr;
#if defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR)
    if (useProcessIsolation) {
        surface = new logos::views::WaylandProcessQmlSurface(this);
    }
#endif
    if (!surface) {
        surface = new logos::views::InProcessQmlSurface(this);
    }
    connect(surface, &logos::views::IViewSurfaceHost::surfaceReady, this,
            [this, surface, appName, backendMod](const QString& name, QWidget*) {
                if (m_intentsHost && !backendMod.isEmpty())
                    m_intentsHost->registerBackend(appName, backendMod);
                setLoading(name, false);
                emit surfaceLoaded(name, surface);
            });
    connect(surface, &logos::views::IViewSurfaceHost::surfaceFailed, this,
            [this, surface, request, useProcessIsolation](const QString& name, const QString& error) {
                surface->deleteLater();
#if defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR)
                if (useProcessIsolation &&
                    (error.contains(QLatin1String("Wayland compositor")) ||
                     error.contains(QLatin1String("basecamp-qml-host")))) {
                    qWarning().noquote()
                        << "PluginLoader: WaylandProcessQmlSurface unavailable for" << name
                        << "(" << error << "); falling back to InProcessQmlSurface";
                    qunsetenv("BASECAMP_VIEW_ISOLATION");
                    mountSurface(request);
                    return;
                }
#else
                Q_UNUSED(request);
                Q_UNUSED(useProcessIsolation);
#endif
                setLoading(name, false);
                emit pluginLoadFailed(name, error);
            });
    connect(surface, &logos::views::IViewSurfaceHost::backendCrashed, this,
            [this](const QString& name) {
                emit moduleBackendStopped(name);
            });

    surface->load(spec);
}
