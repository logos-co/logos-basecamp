#include "PluginLoader.h"

#include "CoreDependencyLoader.h"
#include "CoreModuleManager.h"
#include "IntentBridgeAdapter.h"
#include "LogosQmlBridge.h"
#include "intents/IntentsModuleHost.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/ViewConnection.h"
#include "lcn/WorkerThreads.h"
#include "utils/BasecampAppMeta.h"
#include "utils/DependencyEntry.h"
#include "utils/InstalledIntegrity.h"
#include "views/IViewSurfaceHost.h"
#ifndef LOGOS_BASECAMP_SHELL_MODULE
#include "views/FilePick.h"
#include "views/InProcessQmlSurface.h"
#include "views/ViewHostConfinement.h"
#ifdef Q_OS_LINUX
#include "views/WaylandProcessQmlSurface.h"
#endif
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
#include <utility>
#include <vector>

namespace {

constexpr int kBackendReadyTimeoutMs = 30000;
constexpr int kOpenViewsCheckMs = 3000;
constexpr char kHandedOver[] = "basecampHandedOver";  // on a surface that surfaceLoaded has given away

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

#ifndef LOGOS_MOCK_BACKEND
// What a person reads when a module that the app needs did not start. One that was built for another version of Logos Core never will. A new
// install helps only when it brings another build. It starts empty where logosd cannot give it what the removed one stored (`givesBack`), and
// that is said: nobody is told to remove an app for nothing.
QString whyItCannotOpen(const PluginLoadRequest& request, const QString& module, const QString& why, bool madeForAnotherCore, bool anotherBuild,
                        bool givesBack)
{
    const bool backend = module == request.backendModule || module == request.backendInstance;
    const bool own = backend && request.ownBackend;
    const QString called = backend ? request.backendModule : module;
    if (!madeForAnotherCore) return QStringLiteral("%1 cannot open: %2 did not start: %3").arg(request.name, called, why);
    const QString words =
        !own ? QStringLiteral("This app needs %1, which was made for another version of Logos Core and cannot start here.").arg(called)
        : QStringLiteral("This app was made for another version of Logos Core and cannot start here. ")
              + (anotherBuild
                     ? QStringLiteral("Another build of it is available and may work. To get it, uninstall the app and install it again. ")
                           + (givesBack ? QStringLiteral("What it has stored stays on this computer, and the new install offers it back.")
                                        : QStringLiteral("What it has kept so far stays on this computer, but the new install starts without it."))
                 : givesBack
                     ? QStringLiteral("Basecamp knows of no other build of it yet.")
                     : QStringLiteral("Basecamp knows of no other build of it yet. Keep it installed until there is one: a new install starts "
                                      "without what the app has kept so far."));
    return words + QStringLiteral("\n\n%1 did not start: %2").arg(called, why);
}
#endif

std::vector<std::uint8_t> hexToBytes(const QString& hex)
{
    const QByteArray raw = QByteArray::fromHex(hex.toLatin1());
    return std::vector<std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(raw.constData()),
        reinterpret_cast<const std::uint8_t*>(raw.constData()) + raw.size());
}

}  // namespace

#ifdef LOGOS_BASECAMP_SHELL_MODULE
namespace {
PluginLoader::FormASurfaceFactory& formASurfaceFactorySlot()
{
    static PluginLoader::FormASurfaceFactory s_factory;
    return s_factory;
}
}  // namespace

void PluginLoader::setFormASurfaceFactory(FormASurfaceFactory factory)
{
    formASurfaceFactorySlot() = std::move(factory);
}
#endif

PluginLoader::PluginLoader(CoreModuleManager* coreModuleManager, QObject* parent)
    : QObject(parent)
    , m_coreModuleManager(coreModuleManager)
{
    m_depLoader = new CoreDependencyLoader(this);
    m_clock.start();
    m_openViewsCheck = new QTimer(this);
    m_openViewsCheck->setInterval(kOpenViewsCheckMs);
    connect(m_openViewsCheck, &QTimer::timeout, this, &PluginLoader::pollOpenViews);
}

void PluginLoader::load(const PluginLoadRequest& incoming)
{
    if (isLoading(incoming.name)) {
        qDebug() << "Plugin" << incoming.name << "is already loading";
        return;
    }

    PluginLoadRequest request = incoming;
    request.over = std::make_shared<std::atomic<bool>>(false);
    {
        QMutexLocker lock(&m_mutex);
        m_loading.insert(request.name, {request.over, {}});
    }
    emit loadingChanged();

    QTimer::singleShot(spinnerPaintDelayMs(), this, [this, request]() {
        if (!*request.over) startLoad(request);
    });
}

bool PluginLoader::giveUp(const QString& name)
{
    Opening opening;
    {
        QMutexLocker lock(&m_mutex);
        const auto it = m_loading.constFind(name);
        if (it == m_loading.cend()) return false;
        opening = it.value();
    }
    *opening.over = true;
    if (auto* surface = qobject_cast<logos::views::IViewSurfaceHost*>(opening.surface.data())) {
        surface->disconnect(this);
        surface->unload();
        surface->deleteLater();
    }
    notLoading(name);
    return true;
}

void PluginLoader::isOpenedBy(const QString& name, logos::views::IViewSurfaceHost* surface)
{
    QMutexLocker lock(&m_mutex);
    const auto it = m_loading.find(name);
    if (it != m_loading.end()) it->surface = surface;
}

bool PluginLoader::isLoading(const QString& name) const
{
    QMutexLocker lock(&m_mutex);
    return m_loading.contains(name);
}

QStringList PluginLoader::loadingPlugins() const
{
    QMutexLocker lock(&m_mutex);
    return m_loading.keys();
}

void PluginLoader::notLoading(const QString& name)
{
    {
        QMutexLocker lock(&m_mutex);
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
            if (!self || *request.over) return;
            if (problem.isEmpty()) {
                self->startLoadVerified(request);
                return;
            }
            qWarning().noquote() << "Refusing to load" << request.name << "-" << problem.what;
            self->notLoading(request.name);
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
            notLoading(request.name);
            emit pluginLoadFailed(request.name,
                QStringLiteral("Could not register the backend of ") + request.name);
        };
        if (!m_coreModuleManager) {
            refuse(QStringLiteral("no core runtime"));
            return;
        }
#if !defined(LOGOS_MOCK_BACKEND) && !defined(LOGOS_BASECAMP_SHELL_MODULE)
        // [G967 on] The app's backend is the instance logosd paired with the app's view instance
        // when the package was installed (logosd's `view-pairs`), not a name derived from the app's.
        auto* lcn = m_coreModuleManager->lcnRuntime();
        QString pairErr;
        const auto pair = lcn ? lcn->viewPairFor(request.name, &pairErr) : std::nullopt;
        if (!pair) {
            qWarning().noquote() << "Refusing to load" << request.name << ":" << pairErr;
            notLoading(request.name);
            emit pluginLoadFailed(request.name,
                pairErr.isEmpty() ? QStringLiteral("%1 has no view pairing").arg(request.name) : pairErr);
            return;
        }
        request.backendInstance = pair->backend;
        request.viewKey = pair->pair;
        request.configuredPair = pair->configured;
#endif
        if (!request.mainFilePath.isEmpty()) {
            const QString registered = m_coreModuleManager->registerModuleFile(request.mainFilePath);
            if (!registered.isEmpty())
                m_registeredBackends.insert(request.backendModule);
        } else {
            m_registeredBackends.insert(request.backendModule);
        }
        const QString backendDep =
            request.backendInstance.isEmpty() ? request.backendModule : request.backendInstance;
        if (!request.coreDependencies.contains(backendDep))
            request.coreDependencies.append(backendDep);
    }

    if (request.coreDependencies.isEmpty() && request.optionalCoreDependencies.isEmpty()) {
        mountSurface(request);
        return;
    }

    loadCoreDependencies(request);
}

void PluginLoader::loadCoreDependencies(const PluginLoadRequest& request)
{
    if (request.after) {   // not on the loader's thread, which the other apps' openings need too
        PluginLoadRequest next = request;
        const auto after = std::exchange(next.after, {});
        after([self = QPointer<PluginLoader>(this), next] {
            if (self && !*next.over) self->loadCoreDependencies(next);
        });
        return;
    }
    QStringList depNames;
    for (const QVariant& dep : request.coreDependencies) {
        const logos::DependencyEntry entry = logos::readDependencyEntry(dep);
        if (entry.kind == logos::DependencyEntryKind::Unrecognised) {
            qWarning() << "Unrecognised core dependency entry" << dep
                       << "for" << request.name << "- refusing to load";
            notLoading(request.name);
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
        [core = m_coreModuleManager, name = request.name, over = request.over, came = request.came,
         own = !request.ownBackend ? QString() : request.backendInstance.isEmpty() ? request.backendModule : request.backendInstance](
            const QString& dep, bool required) {
            if (!core || *over) return false;
#ifndef LOGOS_MOCK_BACKEND
            if (came && core->lcnRuntime()) {
                QStringList stillWanted{came->view};
                if (came->ran.contains(dep)) stillWanted << dep;
                if (core->lcnRuntime()->runsOf(stillWanted).size() < std::size_t(stillWanted.size())) return true;
            }
#endif
            if (core->loadModule(dep)) return true;
#ifndef LOGOS_MOCK_BACKEND
            // The app's own backend only: other apps may use a module of another package. Here and not with the notice, on the window's
            // thread: a stop waits for a try of logosd's that is under way.
            if (auto* lcn = dep == own ? core->lcnRuntime() : nullptr) lcn->giveUp(dep, name);
#endif
            if (!required) {
                qInfo() << "Optional dependency" << dep << "for" << name
                        << "is unavailable; continuing without it";
            }
            return false;
        },
        [this, request]() {
            if (!*request.over) mountSurface(request);
        },
        [this, request](const QString& failedDependency) {
            if (*request.over) return;
            qWarning() << "Failed to load core dependency" << failedDependency
                       << "for" << request.name;
            notLoading(request.name);
            const auto refused = m_coreModuleManager
                ? m_coreModuleManager->lastRefusal(failedDependency)
                : logos::integrity::Preflight();
            QString message = refused.refusal.isEmpty()
                ? QStringLiteral("Failed to load core dependencies for ") + request.name
                : logos::integrity::refusalMessage(request.name, refused.culprit,
                                                   refused.culpritDir, refused.problem);
#ifndef LOGOS_MOCK_BACKEND
            // logosd's own words when it refused the start (a backend's sandbox placement this host
            // does not offer, say), as an unusable pair's `reason` is shown.
            auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
            const QString why = (refused.refusal.isEmpty() && lcn) ? lcn->lastStartError(failedDependency) : QString();
            if (!why.isEmpty() && lcn->wasHeldBack(failedDependency))
                message = why;
            else if (!why.isEmpty())
                message = whyItCannotOpen(request, failedDependency, why, lcn->wasMadeForAnotherCore(failedDependency),
                                          lcn->isAnotherBuildOffered(failedDependency), lcn->givesKeptStatesBack());
#endif
            emit pluginLoadFailed(request.name, message);
        });
}

void PluginLoader::mountSurface(const PluginLoadRequest& request)
{
#ifdef LOGOS_BASECAMP_SHELL_MODULE
    // [B1-A] Under `basecamp_shell` (`lcn-qt-host`), apps open as sandboxed Q5 view modules over
    // Form A (`FormAViewManager` + `C2` `"surface"` channel). Never fall back to in-process QML!
    auto& factory = formASurfaceFactorySlot();
    if (!factory) {
        notLoading(request.name);
        emit pluginLoadFailed(request.name, QStringLiteral("Form A view host is not initialized"), true);
        return;
    }
    logos::views::ViewSurfaceSpec spec;
    spec.appName = request.name;
    spec.installDir = request.installDir;
    spec.qmlViewPath = request.qmlViewPath;
    spec.backendModule = request.backendModule;
    spec.viewModule = request.viewModule;
    spec.readyTimeoutMs = kBackendReadyTimeoutMs;

    logos::views::IViewSurfaceHost* surface = factory(this);
    if (!surface) {
        notLoading(request.name);
        emit pluginLoadFailed(request.name, QStringLiteral("Could not allocate Form A view surface for %1").arg(request.name), true);
        return;
    }
    const QString appName = request.name;
    const QString backendMod = request.backendModule;
    connect(surface, &logos::views::IViewSurfaceHost::surfaceReady, this,
            [this, surface, appName, backendMod](const QString& name, QWidget*) {
                if (m_intentsHost && !backendMod.isEmpty())
                    m_intentsHost->registerBackend(appName, backendMod);
                handOver(name, surface);
            });
    connect(surface, &logos::views::IViewSurfaceHost::surfaceFailed, this,
            [this, surface](const QString& name, const QString& error) {
                if (endIfHandedOver(name, surface, QStringLiteral("%1's view failed: %2.").arg(name, error))) return;
                surface->deleteLater();
                notLoading(name);
                emit pluginLoadFailed(name, error, true);
            });
    connect(surface, &logos::views::IViewSurfaceHost::backendCrashed, this,
            [this](const QString& name) {
                emit moduleBackendStopped(name);
            });
    // The view ended by itself, or was stopped by command: the stopped panel takes its place.
    connect(surface, &logos::views::IViewSurfaceHost::surfaceCrashed, this,
            [this](const QString& name) { emit moduleBackendStopped(name); });
    isOpenedBy(appName, surface);
    surface->load(spec);
    return;
#else
    if (request.qmlViewPath.isEmpty() || !QFile::exists(request.qmlViewPath)) {
        notLoading(request.name);
        emit pluginLoadFailed(request.name,
            QStringLiteral("QML view file not found: ") + request.qmlViewPath, true);
        return;
    }

    logos::views::ViewSurfaceSpec spec;
    spec.appName = request.name;
    spec.installDir = request.installDir;
    spec.qmlViewPath = request.qmlViewPath;
    spec.hotReloadDir = request.hotReloadDir;
    spec.backendModule = request.backendModule;
    spec.viewModule = request.viewModule;
    spec.schemaPath = findLcnbdSchema(request);
    spec.prefetchModels = request.prefetchModels;
    spec.readyTimeoutMs = kBackendReadyTimeoutMs;

    spec.viewKey = request.viewKey;
    auto fail = [this, &request](const QString& why) {
        notLoading(request.name);
        emit pluginLoadFailed(request.name, why, true);
    };

    // Q-C (a) [G967 on], G984, G1064: where this app's view may run (decideViewOpening). A view host
    // confines itself through core's entry and exits when it cannot, so where core's probe is below
    // the floor there is no host. The gate passed (confinementAvailable), so a view host runs every
    // app. Where no host can run, only an app the operator stated in protected input opens, in the
    // shell's process: `ui_views.in_process` (never a field of the package), or a built-in app's
    // configured pair (`ui_views.builtin_apps`). There is no fallback.
    auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
    logos::lcn::ViewHostFacts hostFacts;
#if defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR)
    hostFacts.built = request.hotReloadDir.isEmpty() && logos::views::WaylandProcessQmlSurface::isAvailable();
    hostFacts.probeAbi = logos::views::viewHostProbe();
    hostFacts.gatePassed = logos::views::WaylandProcessQmlSurface::confinementAvailable();
#endif
    // The view-pairs this opening is decided on. It is read again once the view has loaded: a removal
    // and a new install of the app between the two would otherwise load another publisher's files
    // under this decision (openingStillHolds).
    std::optional<logos::lcn::ViewPairsSnapshot> openedOn;
#ifdef LOGOS_MOCK_BACKEND
    const bool marked = true;  // the fixture backend has no node and no operator (development only)
#else
    {
        QString pairsErr;
        openedOn = lcn ? lcn->viewPairs(&pairsErr) : std::nullopt;
        if (!openedOn) {
            // Q9 (Fable's step-1 review): a view opened with no read would never be checked again,
            // and an unreadable answer is a no for every other check here too.
            const QString why = lcn ? pairsErr : QStringLiteral("not connected to a node");
            recheckFailed(why);
            fail(QStringLiteral("Logos Basecamp could not confirm that %1 is the app it is opening: %2")
                     .arg(request.name, why));
            return;
        }
        checkOpenViews(*openedOn);  // the views already open, on the same read
    }
    const bool marked = openedOn->inProcess.contains(request.name);
#endif
    const auto opening =
        logos::lcn::decideViewOpening(hostFacts, marked, request.configuredPair);
    if (!opening.allowed) {
        fail(logos::lcn::viewNotOpenedMessage(request.name));
        return;
    }
    const bool useProcessIsolation = opening.processHost;

    // The app's own view instance, if it has a backend; passive `modules: []` asset packs get none.
#ifndef LOGOS_MOCK_BACKEND
    if (!request.backendModule.isEmpty() && !lcn) {
        fail(QStringLiteral("%1 needs a node, and Logos Basecamp is not connected to one").arg(request.name));
        return;
    }
#endif
    // (The fixture backend has no node: its views mount without a session, as before.)
    if (!request.backendModule.isEmpty() && lcn) {
        QString viewErr;
        const std::shared_ptr<logos::lcn::ViewConnection> view = lcn->openAppView(request.name, &viewErr);
        if (!view) {
            fail(QStringLiteral("%1's view instance is unavailable: %2").arg(request.name, viewErr));
            return;
        }
        spec.viewConnection = view;

        if (!spec.schemaPath.isEmpty()) {
            QFile f(spec.schemaPath);
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray raw = f.readAll();
                const std::vector<std::uint8_t> schemaBytes(
                    reinterpret_cast<const std::uint8_t*>(raw.constData()),
                    reinterpret_cast<const std::uint8_t*>(raw.constData()) + raw.size());
                auto parsed = logos::qt::ContractDescription::parse_lcnbd(schemaBytes);
                if (parsed) {
                    spec.contractDesc = std::move(*parsed);
                } else {
                    qWarning().noquote() << "PluginLoader: failed to parse" << spec.schemaPath << ":"
                                         << QString::fromStdString(parsed.error());
                }
            }
        }

        // The instance's one target must be the contract this app was built for; the shell checks
        // it when it greets the view connection, for an in-process view and a view host alike.
        if (!request.expectedContractRootHex.isEmpty()) {
            const std::vector<std::uint8_t> expected = hexToBytes(request.expectedContractRootHex);
            if (expected.size() != 32) {
                fail(QStringLiteral("%1's contract root is not 32 bytes of hex").arg(request.name));
                return;
            }
            spec.expectedTargetRoot = QByteArray(reinterpret_cast<const char*>(expected.data()), 32);
        } else if (spec.contractDesc) {
            spec.expectedTargetRoot = QByteArray(reinterpret_cast<const char*>(spec.contractDesc->primary_root.data()),
                                                 static_cast<qsizetype>(spec.contractDesc->primary_root.size()));
        }

        if (!useProcessIsolation) {
            auto session = view->openInProcessSession(spec.expectedTargetRoot, 15000, &viewErr);
            if (!session) {
                fail(QStringLiteral("%1's view instance did not answer: %2").arg(request.name, viewErr));
                return;
            }
            spec.routeSession = std::move(session);
        }

#ifndef LOGOS_BASECAMP_SHELL_MODULE
        // For the older view host alone (WaylandProcessQmlSurface). In the shell a view picks a file by its host's own dialogs.
        const std::weak_ptr<logos::lcn::ViewConnection> weakView = view;
        QPointer<PluginLoader> self(this);
        spec.pickFile = [self, weakView](const QString& title, const QString& filter,
                                         logos::views::ViewSurfaceSpec::FilePickDone done) {
            if (!self) {
                done({}, QStringLiteral("unavailable"));
                return;
            }
            logos::views::pickFileForView(weakView, title, filter, self.data(), std::move(done));
        };
#endif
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
    // Whether the opening still stands on what it was decided on (openingStillHolds): empty, or why
    // not. An unreadable view-pairs answer is a no.
    auto stillHolds = [this, openedOn, appName]() -> QString {
        if (!openedOn) return {};  // the fixture backend only: every other opening has its read
        auto* rt = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
        QString pairsErr;
        const auto now = rt ? rt->viewPairs(&pairsErr) : std::nullopt;
        if (!now)
            return QStringLiteral("Logos Basecamp could not confirm that %1 is still the app it was opening: %2")
                .arg(appName, rt ? pairsErr : QStringLiteral("not connected to a node"));
        return logos::lcn::openingStillHolds(*openedOn, *now, appName);
    };
    connect(surface, &logos::views::IViewSurfaceHost::surfaceReady, this,
            [this, surface, appName, backendMod, stillHolds, openedOn](const QString& name, QWidget*) {
                // Once more after the files have loaded: a change while they were read shows here.
                // The surface is torn down after this signal returns, not inside it.
                if (const QString changed = stillHolds(); !changed.isEmpty()) {
                    if (endIfHandedOver(name, surface, changed)) return;  // a view host that was started again
                    QTimer::singleShot(0, surface, [surface] {
                        surface->unload();
                        surface->deleteLater();
                    });
                    notLoading(name);
                    emit pluginLoadFailed(name, changed + QStringLiteral(" It was closed; open it again."), true);
                    return;
                }
                if (m_intentsHost && !backendMod.isEmpty())
                    m_intentsHost->registerBackend(appName, backendMod);
                if (openedOn) {
                    m_openViews.opened(appName, *openedOn);
                    ++m_viewsOpened;
                    if (!m_openViewsCheck->isActive()) m_openViewsCheck->start();
                }
                handOver(name, surface);
            });
    // A view host that fails is reported; the view never falls back to Basecamp's process.
    connect(surface, &logos::views::IViewSurfaceHost::surfaceFailed, this,
            [this, surface](const QString& name, const QString& error) {
                if (endIfHandedOver(name, surface, QStringLiteral("%1's view failed: %2.").arg(name, error))) return;
                surface->deleteLater();
                notLoading(name);
                emit pluginLoadFailed(name, error, true);
            });
    connect(surface, &logos::views::IViewSurfaceHost::backendCrashed, this,
            [this](const QString& name) {
                emit moduleBackendStopped(name);
            });

    // Right before the files are read: the view instance's opening above can take seconds.
    if (const QString changed = stillHolds(); !changed.isEmpty()) {
        surface->deleteLater();
        fail(changed + QStringLiteral(" It was not opened; open it again."));
        return;
    }
    isOpenedBy(appName, surface);
    surface->load(spec);
#endif
}

void PluginLoader::handOver(const QString& name, logos::views::IViewSurfaceHost* surface)
{
    surface->setProperty(kHandedOver, true);
    notLoading(name);
    emit surfaceLoaded(name, surface);
}

bool PluginLoader::endIfHandedOver(const QString& name, logos::views::IViewSurfaceHost* surface, const QString& why)
{
    if (!surface->property(kHandedOver).toBool()) return false;
    viewClosed(name);
    qWarning().noquote() << "PluginLoader:" << why << "Its view is closed.";
    emit openViewNoLongerHolds(name, why);
    return true;
}

void PluginLoader::viewClosed(const QString& name)
{
    m_openViews.closed(name);
    if (m_openViews.empty()) m_openViewsCheck->stop();
}

void PluginLoader::recheckOpenViews()
{
    if (m_pollInFlight) m_pollAgain = true;
    else pollOpenViews();
}

void PluginLoader::pollOpenViews()
{
    if (m_openViews.empty() || m_pollInFlight) return;
#ifndef LOGOS_MOCK_BACKEND  // the fixture backend has no node, so no view-pairs
    auto* rt = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
    if (!rt) return;
    m_pollInFlight = true;
    const quint64 opened = m_viewsOpened;
    QPointer<PluginLoader> self(this);
    // A worker the shell waits for at quit, before the runtime it reads goes.
    logos::lcn::workers::start([self, rt, opened]() {
        QString err;
        auto now = rt->viewPairs(&err);
        QMetaObject::invokeMethod(qApp, [self, now = std::move(now), err, opened]() {
            if (!self) return;
            self->m_pollInFlight = false;
            if (self->m_viewsOpened == opened) {
                if (now) self->checkOpenViews(*now);
                else self->recheckFailed(err);
            }
            if (std::exchange(self->m_pollAgain, false)) self->pollOpenViews();
        }, Qt::QueuedConnection);
    });
#endif
}

void PluginLoader::recheckFailed(const QString& error)
{
    qWarning().noquote() << "PluginLoader: open views not checked again:" << error;
    // Q9: past a few failed reads in a row, the open views close as a changed pair's would.
    for (const auto& [name, why] : m_openViews.readFailed(nowMs(), error)) {
        viewClosed(name);
        qWarning().noquote() << "PluginLoader:" << why << "Its view is closed.";
        emit openViewNoLongerHolds(name, why);
    }
}

qint64 PluginLoader::nowMs() const
{
#ifdef BASECAMP_PLUGIN_LOADER_TESTING
    if (m_clockForTesting) return m_clockForTesting();
#endif
    return m_clock.elapsed();
}

void PluginLoader::checkOpenViews(const logos::lcn::ViewPairsSnapshot& now)
{
    m_openViews.readSucceeded();
    for (const auto& [name, why] : m_openViews.noLongerHolding(now)) {
        viewClosed(name);  // reported once
        qWarning().noquote() << "PluginLoader:" << why << "Its view is closed.";
        emit openViewNoLongerHolds(name, why);
    }
}
