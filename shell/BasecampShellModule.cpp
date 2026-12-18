#include "BasecampShellModule.h"
#include "ShellRuntimeAdapter.h"

#include "../app/MainUIBackend.h"
#include "../app/PluginLoader.h"
#include "../app/ShellHostAdapter.h"
#include "../app/ShellIntents.h"
#include "../app/dialogs/TrustedDialogUtil.h"
#include "../app/intents/IntentsModuleHost.h"
#include "../app/intents/PresenterAnswer.h"
#include "../app/lcn/ConsentPromptService.h"
#include "../app/lcn/LcnCoreRuntime.h"
#include "../app/lcn/WorkerThreads.h"
#include "../app/links/LinkUrl.h"
#include "../app/links/LinkUrlInbox.h"
#include "../app/utils/HostProfile.h"
#include "../app/views/IViewSurfaceHost.h"
#include "../app/window.h"
#if defined(__linux__)
#include "../app/views/FormAViewManager.h"
#endif

#include <logos/qt/cbor_variant.hpp>

#include <QAccessible>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QStyleHints>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>
#include <vector>

namespace logos::shell {

namespace {

std::string nodeModeString(::basecamp_shell_config::Config_NodeMode m) {
    switch (m) {
        case ::basecamp_shell_config::Config_NodeMode::Arm_0:
            return "remote";
        case ::basecamp_shell_config::Config_NodeMode::Arm_1:
            return "managed";
        case ::basecamp_shell_config::Config_NodeMode::Arm_2:
            return "external";
    }
    return "managed";
}

std::string intentsAttentionString(::basecamp_shell_config::Config_IntentsAttention a) {
    switch (a) {
        case ::basecamp_shell_config::Config_IntentsAttention::Arm_0:
            return "bundled";
        case ::basecamp_shell_config::Config_IntentsAttention::Arm_1:
            return "immediate";
        case ::basecamp_shell_config::Config_IntentsAttention::Arm_2:
            return "interactive";
    }
    return "interactive";
}

::basecamp_shell::Shell_status_response_Mode statusMode(::basecamp_shell_config::Config_NodeMode m) {
    switch (m) {
        case ::basecamp_shell_config::Config_NodeMode::Arm_0:
            return ::basecamp_shell::Shell_status_response_Mode::Remote;
        case ::basecamp_shell_config::Config_NodeMode::Arm_1:
            return ::basecamp_shell::Shell_status_response_Mode::Managed;
        case ::basecamp_shell_config::Config_NodeMode::Arm_2:
            return ::basecamp_shell::Shell_status_response_Mode::External;
    }
    return ::basecamp_shell::Shell_status_response_Mode::Managed;
}

std::string purposeToString(::consent_prompt::Purpose p) {
    switch (p) {
        case ::consent_prompt::Purpose::Create:
            return "create";
        case ::consent_prompt::Purpose::Enter:
            return "enter";
        case ::consent_prompt::Purpose::Unlock:
            return "unlock";
    }
    return "unlock";
}

::consent_prompt::Failure_Code failureCodeFromString(const std::string& s) {
    if (s == "busy") return ::consent_prompt::Failure_Code::Busy;
    if (s == "declined") return ::consent_prompt::Failure_Code::Declined;
    if (s == "invalid-request") return ::consent_prompt::Failure_Code::Invalid_request;
    if (s == "not-local") return ::consent_prompt::Failure_Code::Not_local;
    return ::consent_prompt::Failure_Code::Unavailable;
}

QString appIdForModule(const QString& moduleName, const QString& packageName) {
    if (!packageName.isEmpty()) return packageName;
    if (moduleName.endsWith(QLatin1String("_backend"))) {
        return moduleName.left(moduleName.size() - 8);
    }
    if (moduleName.endsWith(QLatin1String("_view"))) {
        return moduleName.left(moduleName.size() - 5);
    }
    return moduleName;
}

#if defined(__linux__)
// `IViewSurfaceHost` adapter mounting a sandboxed Q5 Form A view inside `MainShellView`
// (`B1A-R1`, `G1265`) without linking Stage-2 `InProcessQmlSurface` or `WaylandProcessQmlSurface`.
class FormASurfaceHost final : public logos::views::IViewSurfaceHost {
    Q_OBJECT

public:
    FormASurfaceHost(logos::views::FormAViewManager* formA,
                     ShellRuntimeAdapter* runtime,
                     std::function<void(const QString&, const QString&)> onClaimed,
                     QObject* parent = nullptr)
        : logos::views::IViewSurfaceHost(parent),
          m_formA(formA),
          m_runtime(runtime),
          m_onClaimed(std::move(onClaimed)) {}

    ~FormASurfaceHost() override {
        unload();
    }

    QWidget* widget() const override { return m_container; }
    QQuickWidget* quickWidget() const override { return nullptr; }
    LogosQmlBridge* bridge() const override { return nullptr; }
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const override { return {}; }
    QString appName() const override { return m_appName; }
    QString backendModule() const override { return m_backendModule; }
    bool isLoaded() const override { return m_loaded; }

    void load(const logos::views::ViewSurfaceSpec& spec) override {
        m_appName = spec.appName;
        m_backendModule = spec.backendModule;
        m_viewModuleHint = spec.viewModule;
        if (!m_formA || !m_runtime) {
            emit surfaceFailed(m_appName, QStringLiteral("Form A view host is unavailable"));
            return;
        }
        m_container = new QWidget();
        m_container->setObjectName(QStringLiteral("formASurfaceContainer_%1").arg(m_appName));
        m_layout = new QVBoxLayout(m_container);
        m_layout->setContentsMargins(0, 0, 0, 0);
        m_layout->setSpacing(0);

        connect(m_formA, &logos::views::FormAViewManager::viewSurfaceMounted,
                this, &FormASurfaceHost::onMounted);
        connect(m_formA, &logos::views::FormAViewManager::viewSurfaceUnmounted,
                this, &FormASurfaceHost::onUnmounted);
        connect(m_formA, &logos::views::FormAViewManager::viewUnresponsive,
                this, [this](const QString& mod, const QString& inst) {
                    if (mod == m_viewModule && inst == m_viewInstance) {
                        emit surfaceHung(m_appName);
                    }
                });

        QPointer<FormASurfaceHost> self(this);
        m_runtime->refreshModulesAsync([self](bool) {
            if (!self) return;
            self->resolveAndStart();
        });
    }

    bool reload() override {
        if (!m_runtime || m_viewInstance.isEmpty()) return false;
        m_runtime->stopModuleAsync(m_viewInstance);
        m_runtime->startModuleAsync(m_viewInstance);
        return true;
    }

    void unload() override {
        stopView();
        m_loaded = false;
        if (m_container) {
            delete m_container;
            m_container = nullptr;
            m_layout = nullptr;
        }
    }

    void stopView() override {
        if (m_formA && !m_viewModule.isEmpty() && !m_viewInstance.isEmpty()) {
            m_formA->closeViewChannel(m_viewModule, m_viewInstance);
        }
        if (m_runtime && !m_viewInstance.isEmpty()) {
            m_runtime->stopModuleAsync(m_viewInstance);
        }
    }

private:
    void resolveAndStart() {
        if (!m_runtime || !m_formA) {
            emit surfaceFailed(m_appName, QStringLiteral("Form A runtime stopped"));
            return;
        }
        const auto mods = m_runtime->cachedModules();
        QString viewMod;
        QString viewInst;
        QString backendInst;
        for (const auto& r : mods) {
            if ((!m_viewModuleHint.isEmpty() && (r.module == m_viewModuleHint || r.instance == m_viewModuleHint)) ||
                r.module == m_appName + QLatin1String("_view") ||
                r.instance == m_appName + QLatin1String("_view") ||
                (r.packageName == m_appName && r.module.endsWith(QLatin1String("_view")))) {
                viewMod = r.module;
                viewInst = r.instance;
            }
            if ((!m_backendModule.isEmpty() && (r.module == m_backendModule || r.instance == m_backendModule)) ||
                r.module == m_appName + QLatin1String("_backend") ||
                (r.packageName == m_appName && r.module.endsWith(QLatin1String("_backend")))) {
                backendInst = r.instance;
            }
        }
        if (viewInst.isEmpty()) {
            std::fprintf(stderr, "basecamp_shell: FormASurfaceHost no view module for %s (hint=%s, mods=%zu)\n",
                         m_appName.toUtf8().constData(), m_viewModuleHint.toUtf8().constData(), mods.size());
            std::fflush(stderr);
            emit surfaceFailed(
                m_appName,
                QStringLiteral("%1 has no installed Q5 Form A view module in this session").arg(m_appName));
            return;
        }
        m_viewModule = viewMod;
        m_viewInstance = viewInst;
        if (m_onClaimed) m_onClaimed(viewMod, viewInst);

        if (QWidget* existing = m_formA->surfaceWidget(viewMod, viewInst)) {
            attachWidget(existing);
            return;
        }

        if (!backendInst.isEmpty()) {
            m_runtime->startModuleAsync(backendInst);
        }
        const auto rec = m_runtime->findByInstance(viewInst);
        if (rec && rec->state == QLatin1String("error")) {
            m_runtime->recoverModuleAsync(viewInst);
        } else {
            m_runtime->startModuleAsync(viewInst);
        }

        QPointer<FormASurfaceHost> self(this);
        QTimer::singleShot(30000, this, [self]() {
            if (self && !self->m_loaded) {
                emit self->surfaceFailed(
                    self->m_appName,
                    QStringLiteral("Timed out waiting for %1 Form A view surface").arg(self->m_appName));
            }
        });
    }

    void onMounted(const QString& mod, const QString& inst, QWidget* w) {
        if (mod != m_viewModule || inst != m_viewInstance || !w) return;
        attachWidget(w);
    }

    void onUnmounted(const QString& mod, const QString& inst) {
        if (mod != m_viewModule || inst != m_viewInstance) return;
        if (m_loaded) {
            emit surfaceCrashed(m_appName, 0);
        }
    }

    void attachWidget(QWidget* w) {
        if (!m_container || !m_layout || !w) return;
        if (m_surfaceWidget == w && m_loaded) return;
        m_surfaceWidget = w;
        m_layout->addWidget(w);
        w->show();
        m_loaded = true;
        if (m_formA) m_formA->setActiveView(m_viewModule, m_viewInstance);
        emit surfaceReady(m_appName, m_container);
    }

    QPointer<logos::views::FormAViewManager> m_formA;
    QPointer<ShellRuntimeAdapter> m_runtime;
    std::function<void(const QString&, const QString&)> m_onClaimed;
    QString m_appName;
    QString m_backendModule;
    QString m_viewModuleHint;
    QString m_viewModule;
    QString m_viewInstance;
    QPointer<QWidget> m_container;
    QVBoxLayout* m_layout = nullptr;
    QPointer<QWidget> m_surfaceWidget;
    bool m_loaded = false;
};
#endif

}  // namespace

class ShellWindowController final : public QObject {
    Q_OBJECT

public:
    ShellWindowController(const logos::sdk::Services& services,
                          const ::basecamp_shell_config::Config& config,
                          const lcn_trusted_qt_host_v1_t* hostTable)
        : QObject(nullptr),
          m_config(config),
          m_hostTable(hostTable),
          m_nodeMode(nodeModeString(config.node_mode)) {
        m_runtime = std::make_unique<ShellRuntimeAdapter>(
            services, config.ctl_socket, m_nodeMode, this);

        // Install event filter on QCoreApplication to intercept QEvent::Quit (B1-C5)
        // and QEvent::FileOpen (warm basecamp:// links).
        if (QCoreApplication* app = QCoreApplication::instance()) {
            app->installEventFilter(this);
        }

        // Schedule full UI & runtime startup AFTER `_MODULE_init` returns (`H-25`: never call
        // sync RC or blocking daemon IPC inside `_MODULE_init`!).
        QTimer::singleShot(0, this, [this]() { completeStartupOnGui(); });
    }

    ~ShellWindowController() override {
        teardown();
    }

    bool isWindowReady() const noexcept { return m_windowReady.load(std::memory_order_acquire); }

    void registerWindowWaiter(std::function<void(bool)> finish) {
        if (!finish) return;
        {
            std::lock_guard<std::mutex> lock(m_waitMu);
            if (m_windowReady.load(std::memory_order_acquire)) {
                finish(true);
                return;
            }
            if (m_stopping.load(std::memory_order_acquire)) {
                finish(false);
                return;
            }
            m_windowWaiters.push_back(std::move(finish));
        }
    }

    void triggerQuit() {
        QSet<QString> openSet;
        for (const auto& kv : m_mountedViews) {
            if (!kv.second.instanceId.isEmpty()) {
                openSet.insert(kv.second.instanceId);
            }
        }
        if (m_runtime) {
            for (const auto& rec : m_runtime->cachedModules()) {
                if (rec.running && rec.module != QLatin1String("basecamp_shell") &&
                    rec.module.endsWith(QLatin1String("_view"))) {
                    openSet.insert(rec.instance);
                }
            }
        }
        QStringList openInstances(openSet.cbegin(), openSet.cend());
        if (m_runtime) {
            m_runtime->requestQuit(openInstances);
        }
    }

    // Handles a `basecamp://` link on the Qt GUI thread strictly via `LinkUrlInbox` ->
    // `LinkRequestCoordinator` (`B1A-R4`, `docs/presentation-profile.md` §6):
    //   - Invalid URLs emit `linkFailed` (no untrusted URL echoed) and return `{false, reason}`.
    //   - `basecamp://app/<name>` goes through `MainUIBackend::beginAppLaunch` (admitted app
    //     registry check + startup park deadline, NEVER arbitrary Runtime module starts).
    //   - `basecamp://intent/<name>?p=...` routes as untrusted requester `"logos_link"` enforcing
    //     `"web": true` opt-in, emitting `linkFailed` on refusal and returning `{false, reason}`!
    std::pair<bool, std::string> handleLinkUrlOnGui(const std::string& rawUrl) {
        const QString qurl = QString::fromUtf8(rawUrl.data(), static_cast<qsizetype>(rawUrl.size()));
        const auto parsed = LinkUrl::parse(qurl);
        if (parsed.kind == LinkUrl::Request::Invalid) {
            // Post so `LinkRequestCoordinator` emits `linkFailed` -> `linkFailedToast`!
            LinkUrlInbox::instance().post(qurl);
            return {false, parsed.error.isEmpty() ? "invalid basecamp:// URL" : parsed.error.toStdString()};
        }

        if (!m_window || !m_window->backend()) {
            LinkUrlInbox::instance().post(qurl);
            return {true, {}};
        }

        // [B1A-R10] Refresh installed Q5 package inventory before handling `basecamp://app/<name>`
        // so apps installed while the shell is running are immediately discoverable.
        if (parsed.kind == LinkUrl::Request::Intent &&
            parsed.intent == ShellIntents::kAppLaunchIntent) {
            m_window->backend()->refreshUiModules();
        }

        QString syncFailure;
        const QMetaObject::Connection failConn = QObject::connect(
            m_window->backend(), &MainUIBackend::linkFailed, this,
            [&syncFailure](const QString& reason) {
                if (syncFailure.isEmpty()) syncFailure = reason;
            });

        LinkUrlInbox::instance().post(qurl);
        QObject::disconnect(failConn);

        if (!syncFailure.isEmpty()) {
            return {false, syncFailure.toStdString()};
        }
        return {true, {}};
    }

    logos::lcn::ConsentPromptService* consentService() const noexcept { return m_consent.get(); }
    ShellRuntimeAdapter* runtimeAdapter() const noexcept { return m_runtime.get(); }

    void teardown() {
        if (m_stopping.exchange(true, std::memory_order_acq_rel)) return;

        // 1. Fail any pending wait_window calls immediately.
        {
            std::vector<std::function<void(bool)>> waiters;
            {
                std::lock_guard<std::mutex> lock(m_waitMu);
                waiters.swap(m_windowWaiters);
            }
            for (auto& w : waiters) {
                if (w) w(false);
            }
        }

        if (QCoreApplication* app = QCoreApplication::instance()) {
            app->removeEventFilter(this);
        }
        if (m_window) {
            m_window->removeEventFilter(this);
        }

        // 2. Drain all pending `consent_prompt` calls with `unavailable` and wipe secret buffers!
        if (m_consent) {
            m_consent->shutdownDrain();
        }

        // 3. Disconnect Form A surface factory & density handler, stop compositor/channel host.
        PluginLoader::setFormASurfaceFactory({});
        ShellHostAdapter::setFormADensityHandler({});
        if (m_intentsHost) {
            m_intentsHost->shutdown();
        }
#if defined(__linux__)
        if (m_formA) {
            m_formA->shutdown();
        }
#endif
        m_mountedViews.clear();
        m_claimedViews.clear();

        // 4. Close S1 RouteSet and destroy Window (stopping CoreModuleManager timers /
        //    PackageCoordinator refreshes) BEFORE waiting boundedly on off-thread ctl workers
        //    so `_MODULE_destroy` completes promptly within logosd's shutdown window.
        if (m_runtime) {
            m_runtime->shutdown();
        }
        m_consent.reset();
        if (m_window) {
            m_window->hide();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCoreApplication::processEvents();
            auto previousHandler = QAccessible::installUpdateHandler([](QAccessibleEvent*) {});
            m_window.reset();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCoreApplication::processEvents();
            QAccessible::installUpdateHandler(previousHandler);
        }
        (void)logos::lcn::workers::waitAll(1500);
        m_intentsHost.reset();
#if defined(__linux__)
        m_formA.reset();
#endif
        m_core.reset();
        m_runtime.reset();
        logos::dialogs::setDefaultTrustDialogHook({});
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (!event) return false;
        if (event->type() == QEvent::Quit) {
            // [B1-C5] Never let QApplication::quit() exit lcn-qt-host out from under Loader!
            if (!m_stopping.load(std::memory_order_acquire)) {
                event->accept();
                triggerQuit();
                return true;
            }
        } else if (event->type() == QEvent::FileOpen) {
            auto* foe = static_cast<QFileOpenEvent*>(event);
            const QString u = foe->url().toString();
            if (!u.isEmpty()) {
                (void)handleLinkUrlOnGui(u.toStdString());
                return true;
            }
        } else if (watched == m_window.get() && event->type() == QEvent::Close) {
            if (!m_stopping.load(std::memory_order_acquire)) {
                event->ignore();
                triggerQuit();
                return true;
            }
        } else if (watched == m_window.get() &&
                   (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate)) {
            updateConsentForeground();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    struct MountedView {
        QString key;
        QString moduleName;
        QString instanceId;
        QString appId;
        QPointer<QWidget> widget;
    };

    void completeStartupOnGui() {
        if (m_stopping.load(std::memory_order_acquire)) return;

        // 1. Configure Qt application metadata & LOGOS_USER_DIR before constructing MainUIBackend.
        qputenv("LOGOS_USER_DIR", QByteArray::fromStdString(m_config.user_dir));
        if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
            app->setOrganizationName(QStringLiteral("Logos"));
            app->setApplicationName(QStringLiteral("LogosBasecamp"));
            app->setWindowIcon(QIcon(QStringLiteral(":/icons/logos.png")));
            app->setQuitOnLastWindowClosed(false);
            if (auto* hints = app->styleHints()) {
                hints->setTabFocusBehavior(Qt::TabFocusAllControls);
            }
#ifdef Q_OS_LINUX
            app->setDesktopFileName(QStringLiteral("logos-basecamp"));
#endif
        }

        // 2. Attach real LcnCoreRuntime (ExternalLocal) to this logosd session so PackageCoordinator,
        //    CoreModuleManager, StoreOrder (`ViewPackageVerifier` + D1), and UninstallOrder work live!
        logos::lcn::NodeConnectionConfig nodeCfg;
        nodeCfg.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        nodeCfg.sessionDir = QString::fromStdString(m_config.session_dir);
        nodeCfg.pmStateDir = QString::fromStdString(m_config.pm_state_dir);
        m_core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(nodeCfg));
        m_core->start();

        // 3. Start Linux Form A compositor & C2 `"surface"` channel host BEFORE showing window.
#if defined(__linux__)
        const QString saveRecPath = QString::fromStdString(m_config.user_dir) +
                                    QStringLiteral("/state/form-a-saves.cbor");
        m_formA = std::make_unique<logos::views::FormAViewManager>(
            m_hostTable, nullptr, saveRecPath, this);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewSurfaceMounted,
                this, &ShellWindowController::onViewSurfaceMounted);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewSurfaceUnmounted,
                this, &ShellWindowController::onViewSurfaceUnmounted);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewUnresponsive,
                this, &ShellWindowController::onViewUnresponsive);
        QString formAErr;
        if (!m_formA->start(&formAErr)) {
            qCritical().noquote() << "basecamp_shell: FormAViewManager failed to start:" << formAErr;
        }
        PluginLoader::setFormASurfaceFactory([this](QObject* parent) -> logos::views::IViewSurfaceHost* {
            return new FormASurfaceHost(
                m_formA.get(),
                m_runtime.get(),
                [this](const QString& mod, const QString& inst) {
                    m_claimedViews.insert(mod + QLatin1Char('/') + inst);
                },
                parent);
        });
        ShellHostAdapter::setFormADensityHandler([this](const QString& density) {
            if (m_formA) m_formA->setDensity(density);
        });
#endif

        // 3b. [B1A-R11] Wire staged `intents_module` (`instance: "intents"`) via `"shell"`'s
        //     own S1 `RouteSet` (`ShellRuntimeAdapter`) when staged beside `libbasecamp_shell`.
        const QDir libCoreDir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../lib/logos-core")));
        const QString intentsDescPath = libCoreDir.filePath(QStringLiteral("logos_intents_module.lcnbd"));
        const QString intentsRootPath = libCoreDir.filePath(QStringLiteral("logos_intents_module.root"));
        if (QFileInfo::exists(intentsDescPath) && QFileInfo::exists(intentsRootPath) && m_runtime) {
            QPointer<ShellRuntimeAdapter> rt(m_runtime.get());
            m_intentsHost = std::make_unique<IntentsModuleHost>(
                [rt](const QString& method, const QVariantList& args, IntentsModuleHost::Reply reply) {
                    auto finishJson = [&reply](const QVariantMap& map) {
                        reply(QString::fromUtf8(
                            QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact)));
                    };
                    if (!rt || !rt->hasIntentsRoute()) {
                        finishJson({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("failed")}});
                        return;
                    }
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
                        if (!args.isEmpty()) params.insert(QStringLiteral("secret"), args.at(0).toString());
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
                        finishJson({{QStringLiteral("ok"), true}});
                        return;
                    } else if (method == QLatin1String("next_work")) {
                        rpcMethod = QStringLiteral("list_pending_intents");
                        if (!args.isEmpty()) params.insert(QStringLiteral("secret"), args.at(0).toString());
                    } else if (method == QLatin1String("answer")) {
                        rpcMethod = QStringLiteral("respond_intent");
                        const QJsonObject ans = args.size() > 2
                            ? QJsonDocument::fromJson(args.at(2).toString().toUtf8()).object()
                            : QJsonObject{};
                        params = logos::intents::respondIntentParams(
                            args.size() > 1 ? args.at(1).toString() : QString(), ans);
                        if (!args.isEmpty()) params.insert(QStringLiteral("secret"), args.at(0).toString());
                    } else if (method == QLatin1String("shell_request")) {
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
                        rpcMethod = QStringLiteral("get_intent_result");
                        params.insert(QStringLiteral("handle"), args.value(0).toString());
                        params.insert(QStringLiteral("receipt"), args.value(1).toString());
                    } else if (method == QLatin1String("cancel_request")) {
                        rpcMethod = QStringLiteral("cancel_intent");
                        params.insert(QStringLiteral("handle"), args.value(0).toString());
                        params.insert(QStringLiteral("receipt"), args.value(1).toString());
                    }
                    auto enc = logos::qt::CborVariantCodec::encodeFromVariant(params);
                    if (!enc) {
                        finishJson({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("failed")}});
                        return;
                    }
                    const bool asking = method == QLatin1String("shell_request")
                        || method == QLatin1String("link_request")
                        || method == QLatin1String("request_result");
                    rt->callIntentsAsync(
                        rpcMethod.toStdString(), std::move(*enc),
                        [method, rpcMethod, asking, reply = std::move(reply)](
                            bool ok, std::vector<std::uint8_t> respCbor, std::string err) {
                            auto finish = [&reply](const QVariantMap& map) {
                                reply(QString::fromUtf8(
                                    QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact)));
                            };
                            QVariantMap res;
                            if (ok) {
                                if (auto dec = logos::qt::CborVariantCodec::decodeToVariant(respCbor)) {
                                    res = dec->toMap();
                                } else {
                                    ok = false;
                                    err = dec.error();
                                }
                            }
                            if (asking && (!ok || res.contains(QStringLiteral("failure")))) {
                                const QString code =
                                    res.value(QStringLiteral("failure")).toMap().value(QStringLiteral("code")).toString();
                                if (!ok) {
                                    qWarning().noquote() << "intents_module:" << rpcMethod << "refused:"
                                                         << QString::fromStdString(err);
                                }
                                finish({{QStringLiteral("ok"), false},
                                        {QStringLiteral("error"),
                                         logos::intents::shellErrorOf(code.isEmpty() ? QStringLiteral("failed") : code)},
                                        {QStringLiteral("gone"), code == QLatin1String("unknown-handle")}});
                                return;
                            }
                            if (!ok || res.contains(QStringLiteral("failure"))) {
                                reply(QString());
                                return;
                            }
                            if (method == QLatin1String("next_work")) {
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
                            finish(res);
                        });
                });
            connect(m_runtime.get(), &ShellRuntimeAdapter::intentsEventReceived,
                    this, [this](const QString& evName) {
                        if (!m_intentsHost) return;
                        if (evName == QLatin1String("intent_requested_event")) {
                            m_intentsHost->pullWork();
                        } else if (evName == QLatin1String("intent_resolved_event")) {
                            m_intentsHost->checkShellRequests();
                        }
                    });
            QPointer<ShellWindowController> self(this);
            m_runtime->openIntentsRouteAsync(
                intentsDescPath, intentsRootPath,
                [self](bool ok, const QString& err) {
                    if (!self || !self->m_intentsHost) return;
                    if (!ok) {
                        qWarning().noquote() << "basecamp_shell: intents_module S1 route unavailable:" << err;
                        return;
                    }
                    self->m_intentsHost->claim([](bool claimed) {
                        if (!claimed) {
                            qWarning() << "basecamp_shell: intents_module presenter claim refused";
                        }
                    });
                });
        }

        // 4. Construct REAL Basecamp `Window` -> `plugins/main_ui/main_ui.so` (`mainUIPluginShell` ->
        //    `MainShellView` + `MainUIBackend` + `TrustedDialogsController` + `LinkRequestCoordinator`).
        LogosBasecamp::HostProfile hostProfile;
        if (m_config.intents_attention.has_value()) {
            QString warn;
            hostProfile.intentsAttention = LogosBasecamp::intentsAttentionFor(
                QString::fromStdString(intentsAttentionString(*m_config.intents_attention)), false, &warn);
            if (!warn.isEmpty()) qWarning().noquote() << warn;
        }
        hostProfile.intentsModule = (m_intentsHost != nullptr);

        m_window = std::make_unique<Window>(
            m_core.get(),
            hostProfile,
            m_intentsHost.get(),
            /*parent=*/nullptr,
            m_hostTable,
            [this]() { triggerQuit(); });
        m_window->installEventFilter(this);

        const int launchW = static_cast<int>(m_config.window_width.value_or(0u));
        const int launchH = static_cast<int>(m_config.window_height.value_or(0u));
        if (launchW > 0 || launchH > 0) {
            m_window->setLaunchSize(launchW, launchH);
        }

        m_window->setLinkRaiseHandler([this]() {
            if (m_window) m_window->restoreWindow();
        });

        // 5. Wire `ConsentPromptService` (`CONSENT-PROMPT.md` §2) parented to the real Window,
        //    and immediately populate authenticated local Runtime ID from `m_core`.
        m_consent = std::make_unique<logos::lcn::ConsentPromptService>(
            m_window.get(), m_hostTable, this);
        m_consent->setRemoteMode(m_nodeMode == "remote");
        if (m_core && !m_core->runtimeInstanceId().isEmpty()) {
            m_consent->setLocalRuntimeId(m_core->runtimeInstanceId().toStdString());
        }
        m_consent->setCallerAppResolver([this](const logos::lcn::ConsentCallerIdentity& caller)
                                            -> std::optional<logos::lcn::ConsentCallerApp> {
            return resolveCallerApp(caller);
        });
        connect(m_runtime.get(), &ShellRuntimeAdapter::localRuntimeIdResolved,
                this, [this](const QString& rtId) {
                    if (m_consent && !rtId.isEmpty()) {
                        m_consent->setLocalRuntimeId(rtId.toStdString());
                    }
                });

        if (m_window->backend()) {
            connect(m_window->backend(), &MainUIBackend::currentVisibleAppChanged,
                    this, [this]() {
                        if (!m_window || !m_window->backend()) return;
                        const QString vis = m_window->backend()->currentVisibleApp();
                        m_activeAppId = vis;
#if defined(__linux__)
                        if (m_formA) {
                            bool matched = false;
                            for (const auto& kv : m_mountedViews) {
                                if (kv.second.appId == vis) {
                                    m_formA->setActiveView(kv.second.moduleName, kv.second.instanceId);
                                    matched = true;
                                    break;
                                }
                            }
                            if (!matched) m_formA->clearActiveView();
                        }
#endif
                        updateConsentForeground();
                    });
        }

        // 6. Start async S1 Runtime Control event subscriptions (`logos.runtime_control.*`)
        //    and keep `PackageCoordinator` Q5 app inventory synced with live Runtime changes.
        if (m_runtime) {
            connect(m_runtime.get(), &ShellRuntimeAdapter::modulesUpdated,
                    this, [this]() {
                        if (!m_window || !m_window->backend() || m_stopping.load(std::memory_order_acquire)) return;
                        const auto mods = m_runtime->cachedModules();
                        QStringList names;
                        names.reserve(static_cast<int>(mods.size()));
                        for (const auto& m : mods) names << m.instance;
                        names.sort();
                        if (names != m_lastKnownInstances) {
                            m_lastKnownInstances = names;
                            m_window->backend()->refreshUiModules();
                        }
                    });
            m_runtime->startAsyncDiscovery();
        }

        // 7. Register window with lcn-qt-host window guard and show!
        (void)m_window->winId();
        if (m_hostTable && m_hostTable->allow_view_window && m_window->windowHandle()) {
            m_hostTable->allow_view_window(m_hostTable->host_ctx, m_window->windowHandle());
        }
        m_window->show();
        m_window->activateWindow();

        m_windowReady.store(true, std::memory_order_release);
        updateConsentForeground();

        std::vector<std::function<void(bool)>> waiters;
        {
            std::lock_guard<std::mutex> lock(m_waitMu);
            waiters.swap(m_windowWaiters);
        }
        for (auto& w : waiters) {
            if (w) w(true);
        }
    }

    std::optional<logos::lcn::ConsentCallerApp> resolveCallerApp(
        const logos::lcn::ConsentCallerIdentity& caller) const {
        if (!m_runtime || caller.instanceId.empty()) return std::nullopt;
        const QString inst = QString::fromStdString(caller.instanceId);
        const auto rec = m_runtime->findByInstance(inst);
        if (!rec) return std::nullopt;

        logos::lcn::ConsentCallerApp app;
        app.moduleName = rec->module;
        app.packageName = rec->packageName;
        app.packageVersion = rec->packageVersion;
        app.appId = appIdForModule(rec->module, rec->packageName);
        return app;
    }

    void onViewSurfaceMounted(const QString& moduleName, const QString& instanceId, QWidget* widget) {
        if (!widget) return;
        const QString key = moduleName + QLatin1Char('/') + instanceId;
        if (m_mountedViews.count(key) > 0u) return;

        QString pkgName;
        if (m_runtime) {
            if (auto rec = m_runtime->findByInstance(instanceId)) {
                pkgName = rec->packageName;
            }
        }

        MountedView mv;
        mv.key = key;
        mv.moduleName = moduleName;
        mv.instanceId = instanceId;
        mv.appId = appIdForModule(moduleName, pkgName);
        mv.widget = widget;
        m_mountedViews.emplace(key, mv);

        m_activeAppId = mv.appId;
#if defined(__linux__)
        if (m_formA) {
            m_formA->setActiveView(moduleName, instanceId);
        }
#endif
        // If externally started (not claimed by a FormASurfaceHost), dock into MainShellView directly.
        if (!m_claimedViews.contains(key) && m_window && m_window->backend()) {
            emit m_window->backend()->pluginWindowRequested(widget, mv.appId);
        }
        updateConsentForeground();
    }

    void onViewSurfaceUnmounted(const QString& moduleName, const QString& instanceId) {
        const QString key = moduleName + QLatin1Char('/') + instanceId;
        auto it = m_mountedViews.find(key);
        if (it == m_mountedViews.end()) return;

        if (!m_claimedViews.contains(key) && it->second.widget && m_window && m_window->backend()) {
            emit m_window->backend()->pluginWindowRemoveRequested(it->second.widget);
        }
        m_claimedViews.remove(key);
        if (m_activeAppId == it->second.appId) {
            m_activeAppId.clear();
        }
        m_mountedViews.erase(it);
        updateConsentForeground();
    }

    void onViewUnresponsive(const QString& moduleName, const QString& instanceId) {
        qWarning().noquote() << "basecamp_shell: view unresponsive:" << moduleName << instanceId;
        if (m_window && m_window->backend()) {
            emit m_window->backend()->startupNoticeRequested(
                QStringLiteral("App Not Responding"),
                moduleName,
                QStringLiteral("App \"%1\" (%2) is not responding. You can stop it from Settings.")
                    .arg(moduleName, instanceId));
        }
    }

    void updateConsentForeground() {
        if (!m_consent) return;
        const bool isOffscreen = (QGuiApplication::platformName() == QLatin1String("offscreen"));
        const bool winActive = m_window && m_window->isVisible() &&
                               (m_window->isActiveWindow() || isOffscreen);
        m_consent->setForegroundState(m_activeAppId, winActive);
    }

    ::basecamp_shell_config::Config m_config;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    std::string m_nodeMode;

    std::atomic<bool> m_windowReady{false};
    std::atomic<bool> m_stopping{false};
    std::mutex m_waitMu;
    std::vector<std::function<void(bool)>> m_windowWaiters;

    std::unique_ptr<ShellRuntimeAdapter> m_runtime;
    std::unique_ptr<logos::lcn::LcnCoreRuntime> m_core;
    std::unique_ptr<IntentsModuleHost> m_intentsHost;
    std::unique_ptr<Window> m_window;
    std::unique_ptr<logos::lcn::ConsentPromptService> m_consent;
#if defined(__linux__)
    std::unique_ptr<logos::views::FormAViewManager> m_formA;
#endif

    std::map<QString, MountedView> m_mountedViews;
    QSet<QString> m_claimedViews;
    QStringList m_lastKnownInstances;
    QString m_activeAppId;
};

BasecampShellModule::BasecampShellModule(const logos::sdk::ModuleInit& init,
                                         const ::basecamp_shell_config::Config& config,
                                         const lcn_trusted_qt_host_v1_t* hostTable)
    : m_services(init.services),
      m_config(config),
      m_hostTable(hostTable) {
    // Bind single-image trust_dialog hook from lcn-qt-host (`Q2-C1`, `G1261`).
    logos::dialogs::setDefaultTrustDialogHook([hostTable](QDialog* dlg) -> void* {
        if (!hostTable || !hostTable->trust_dialog) return nullptr;
        return hostTable->trust_dialog(hostTable->host_ctx, dlg);
    });
    // All QWidget/QMainWindow construction MUST happen on the Qt GUI thread (`run_on_main`).
    struct CreateCtx {
        BasecampShellModule* self;
    } ctx{this};
    m_hostTable->run_on_main(
        m_hostTable->host_ctx,
        [](void* raw) {
            auto* c = static_cast<CreateCtx*>(raw);
            c->self->m_controller = std::make_unique<ShellWindowController>(
                c->self->m_services, c->self->m_config, c->self->m_hostTable);
        },
        &ctx);
}

BasecampShellModule::~BasecampShellModule() {
    destroy();
}

void BasecampShellModule::destroy() noexcept {
    if (!m_controller) return;
    if (m_hostTable && m_hostTable->run_on_main) {
        struct DestroyCtx {
            BasecampShellModule* self;
        } ctx{this};
        m_hostTable->run_on_main(
            m_hostTable->host_ctx,
            [](void* raw) {
                auto* c = static_cast<DestroyCtx*>(raw);
                if (c->self->m_controller) {
                    c->self->m_controller->teardown();
                    c->self->m_controller.reset();
                }
            },
            &ctx);
    } else {
        m_controller->teardown();
        m_controller.reset();
    }
}

logos::sdk::Task<logos::sdk::Result<::basecamp_shell::Shell_status_response>>
BasecampShellModule::shell_status(logos::sdk::Invocation /*inv*/,
                                  ::basecamp_shell::Shell_status_request /*req*/) {
    ::basecamp_shell::Shell_status_response out;
    out.ready = m_controller && m_controller->isWindowReady();
    out.mode = statusMode(m_config.node_mode);
    co_return out;
}

logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Wait_window_response>>
BasecampShellModule::wait_window(logos::sdk::Invocation inv,
                                 ::basecamp_shell_link::Wait_window_request req) {
    ::basecamp_shell_link::Wait_window_response out;
    if (!m_controller) {
        out.ready = false;
        co_return out;
    }
    if (m_controller->isWindowReady()) {
        out.ready = true;
        co_return out;
    }
    logos::sdk::Executor* ex = m_services.core_ptr()
        ? m_services.core_ptr()->resume_executor_ensure_started()
        : nullptr;
    if (!ex) {
        out.ready = false;
        co_return out;
    }

    auto cell = std::make_shared<logos::sdk::CompletionCell<bool>>(*ex);
    auto settled = std::make_shared<std::atomic<bool>>(false);
    auto finish = [cell, settled](bool val) {
        if (!settled->exchange(true, std::memory_order_acq_rel)) {
            cell->complete(val);
        }
    };

    inv.on_cancel(logos::sdk::Closure([finish]() { finish(false); }));

    const std::uint32_t timeoutMs = req.timeout_ms.value_or(30000u);
    QPointer<ShellWindowController> ctrl(m_controller.get());
    QMetaObject::invokeMethod(
        m_controller.get(),
        [ctrl, finish, timeoutMs]() {
            if (!ctrl) {
                finish(false);
                return;
            }
            ctrl->registerWindowWaiter(finish);
            QTimer::singleShot(static_cast<int>(timeoutMs), ctrl.data(), [finish]() { finish(false); });
        },
        Qt::QueuedConnection);

    out.ready = co_await *cell;
    co_return out;
}

logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Open_link_response>>
BasecampShellModule::open_link(logos::sdk::Invocation /*inv*/,
                               ::basecamp_shell_link::Open_link_request req) {
    ::basecamp_shell_link::Open_link_response out;
    if (!m_controller) {
        out.accepted = false;
        out.reason = "shell is not running";
        co_return out;
    }
    logos::sdk::Executor* ex = m_services.core_ptr()
        ? m_services.core_ptr()->resume_executor_ensure_started()
        : nullptr;
    if (!ex) {
        out.accepted = false;
        out.reason = "executor unavailable";
        co_return out;
    }

    auto cell = std::make_shared<logos::sdk::CompletionCell<std::pair<bool, std::string>>>(*ex);
    auto settled = std::make_shared<std::atomic<bool>>(false);
    auto finish = [cell, settled](std::pair<bool, std::string> res) {
        if (!settled->exchange(true, std::memory_order_acq_rel)) {
            cell->complete(std::move(res));
        }
    };
    QPointer<ShellWindowController> ctrl(m_controller.get());
    std::string url = std::move(req.url);
    QMetaObject::invokeMethod(
        m_controller.get(),
        [ctrl, finish, url = std::move(url)]() mutable {
            if (!ctrl) {
                finish({false, "shell stopped"});
                return;
            }
            finish(ctrl->handleLinkUrlOnGui(url));
        },
        Qt::QueuedConnection);

    auto [accepted, reason] = co_await *cell;
    out.accepted = accepted;
    if (!reason.empty()) out.reason = std::move(reason);
    co_return out;
}

logos::sdk::Task<logos::sdk::Result<::consent_prompt::Prompt_secret_response>>
BasecampShellModule::prompt_secret(logos::sdk::Invocation inv,
                                   ::consent_prompt::Prompt_secret_request req) {
    auto makeFailure = [](::consent_prompt::Failure_Code code, std::string detail) {
        ::consent_prompt::Prompt_secret_response resp;
        ::consent_prompt::Prompt_secret_response_AR_Map_failure f;
        f.failure.code = code;
        if (!detail.empty()) f.failure.detail = std::move(detail);
        resp.arm = std::move(f);
        return resp;
    };

    if (!m_controller || !m_controller->consentService()) {
        co_return makeFailure(::consent_prompt::Failure_Code::Unavailable, "shell stopping");
    }

    // Extract authenticated caller identity (`SPEC INTERFACE l.2140-2141`, `CONSENT-PROMPT.md` §2.1).
    auto callerRes = inv.caller();
    if (!callerRes) {
        co_return makeFailure(::consent_prompt::Failure_Code::Not_local, "caller identity unavailable");
    }

    logos::lcn::ConsentCallerIdentity caller;
    caller.runtimeId = callerRes->runtime_instance;
    caller.isSystemService = (callerRes->kind == logos::sdk::CallerKind::SystemService);
    if (callerRes->module_instance.has_value()) {
        caller.instanceId = *callerRes->module_instance;
    }

    logos::lcn::ConsentPromptRequest promptReq;
    promptReq.purpose = purposeToString(req.purpose);
    promptReq.message = std::move(req.message);
    promptReq.minBytes = req.min_bytes;
    promptReq.maxBytes = req.max_bytes;

    logos::sdk::Executor* ex = m_services.core_ptr()
        ? m_services.core_ptr()->resume_executor_ensure_started()
        : nullptr;
    if (!ex) {
        co_return makeFailure(::consent_prompt::Failure_Code::Unavailable, "executor unavailable");
    }

    auto cell = std::make_shared<logos::sdk::CompletionCell<std::shared_ptr<logos::lcn::ConsentPromptOutcome>>>(*ex);
    auto settled = std::make_shared<std::atomic<bool>>(false);
    auto finish = [cell, settled](std::shared_ptr<logos::lcn::ConsentPromptOutcome> res) {
        if (!settled->exchange(true, std::memory_order_acq_rel)) {
            cell->complete(std::move(res));
        }
    };
    auto promptId = std::make_shared<std::atomic<std::uint64_t>>(0u);
    auto cancelledEarly = std::make_shared<std::atomic<bool>>(false);
    QPointer<ShellWindowController> ctrl(m_controller.get());

    inv.on_cancel(logos::sdk::Closure([ctrl, promptId, cancelledEarly]() {
        cancelledEarly->store(true, std::memory_order_release);
        const std::uint64_t id = promptId->load(std::memory_order_acquire);
        if (ctrl && id != 0u) {
            QMetaObject::invokeMethod(
                ctrl.data(),
                [ctrl, id]() {
                    if (ctrl && ctrl->consentService()) {
                        ctrl->consentService()->cancelPrompt(id);
                    }
                },
                Qt::QueuedConnection);
        }
    }));

    QMetaObject::invokeMethod(
        m_controller.get(),
        [ctrl, caller, promptReq = std::move(promptReq), finish, promptId, cancelledEarly]() mutable {
            if (!ctrl || !ctrl->consentService() || cancelledEarly->load(std::memory_order_acquire)) {
                auto out = std::make_shared<logos::lcn::ConsentPromptOutcome>();
                out->failureCode = "unavailable";
                out->failureDetail = "prompt cancelled";
                finish(std::move(out));
                return;
            }
            if (ctrl->runtimeAdapter() && !caller.instanceId.empty()) {
                if (auto rec = ctrl->runtimeAdapter()->findByInstance(
                        QString::fromStdString(caller.instanceId))) {
                    caller.moduleName = rec->module.toStdString();
                }
            }
            const std::uint64_t id = ctrl->consentService()->submitPrompt(
                caller, promptReq,
                [finish](logos::lcn::ConsentPromptOutcome&& outcome) {
                    auto box = std::make_shared<logos::lcn::ConsentPromptOutcome>(std::move(outcome));
                    finish(std::move(box));
                });
            promptId->store(id, std::memory_order_release);
            if (id != 0u && cancelledEarly->load(std::memory_order_acquire)) {
                ctrl->consentService()->cancelPrompt(id);
            }
        },
        Qt::QueuedConnection);

    std::shared_ptr<logos::lcn::ConsentPromptOutcome> outcome = co_await *cell;
    if (!outcome) {
        co_return makeFailure(::consent_prompt::Failure_Code::Unavailable, "prompt ended without outcome");
    }

    ::consent_prompt::Prompt_secret_response resp;
    if (outcome->hasSecret) {
        ::consent_prompt::Prompt_secret_response_AR_Map_secret sec;
        sec.secret = std::move(outcome->secret);
        resp.arm = std::move(sec);
    } else {
        resp = makeFailure(failureCodeFromString(outcome->failureCode), outcome->failureDetail);
    }
    outcome->wipe();
    co_return resp;
}

}  // namespace logos::shell

namespace logos {
namespace module LOGOS_SDK_HIDDEN {

logos::sdk::Result<std::unique_ptr<BasecampShellBase>> create_basecamp_shell(
    const logos::sdk::ModuleInit& init, const ::basecamp_shell_config::Config& config) {
    // [Q2-C1, G1261] Fail closed unless hosted inside `lcn-qt-host` with valid single-image table!
    const lcn_trusted_qt_host_v1_t* hostTable = lcn_trusted_qt_host_v1();
    if (hostTable == nullptr ||
        hostTable->version != LCN_TRUSTED_QT_HOST_VERSION ||
        hostTable->size < sizeof(lcn_trusted_qt_host_v1_t) ||
        hostTable->run_on_main == nullptr ||
        hostTable->trust_dialog == nullptr) {
        return logos::sdk::unexpected(logos::sdk::Failure(
            logos::sdk::ErrorCode::NotReady,
            "basecamp_shell requires lcn-qt-host single-image trusted host table (v1)"));
    }

    if (config.ctl_socket.empty() || config.user_dir.empty() ||
        config.session_dir.empty() || config.pm_state_dir.empty()) {
        return logos::sdk::unexpected(logos::sdk::Failure(
            logos::sdk::ErrorCode::InvalidParams,
            "basecamp_shell.config requires non-empty ctl_socket, user_dir, session_dir, pm_state_dir"));
    }

    return std::unique_ptr<BasecampShellBase>(
        new logos::shell::BasecampShellModule(init, config, hostTable));
}

}  // namespace module
}  // namespace logos

#include "BasecampShellModule.moc"
