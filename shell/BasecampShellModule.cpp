#include "BasecampShellModule.h"
#include "ShellRuntimeAdapter.h"

#include "../app/dialogs/TrustedDialogUtil.h"
#include "../app/lcn/ConsentPromptService.h"
#include "../app/lcn/WorkerThreads.h"
#include "../app/links/LinkUrl.h"
#if defined(__linux__)
#include "../app/views/FormAViewManager.h"
#endif

#include <lcn/qt/RefusedModulesInterceptor.h>

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QFileOpenEvent>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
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

// Derives a stable Basecamp app identifier from an authenticated module/package record so a
// backend module (`<app>_backend`) and its view module (`<app>_view`) share one app slot
// for `CONSENT-PROMPT.md` §2.4 foreground rule S2.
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

        m_window = std::make_unique<QMainWindow>();
        m_window->setObjectName(QStringLiteral("basecampShellWindow"));
        m_window->setWindowTitle(QStringLiteral("Logos Basecamp"));
        const int w = config.window_width.value_or(1280u);
        const int h = config.window_height.value_or(800u);
        m_window->resize(w > 0 ? w : 1280, h > 0 ? h : 800);

        auto* central = new QWidget(m_window.get());
        auto* rootLay = new QHBoxLayout(central);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        m_sidebar = new QListWidget(central);
        m_sidebar->setObjectName(QStringLiteral("basecampShellSidebar"));
        m_sidebar->setFixedWidth(220);
        rootLay->addWidget(m_sidebar);

        auto* rightPane = new QWidget(central);
        auto* rightLay = new QVBoxLayout(rightPane);
        rightLay->setContentsMargins(0, 0, 0, 0);
        rightLay->setSpacing(0);

        // Non-blocking unresponsive view banner (`PRESENTATION-PROFILE.md` §4: never kills view).
        m_hungBanner = new QWidget(rightPane);
        m_hungBanner->setObjectName(QStringLiteral("basecampViewUnresponsiveBanner"));
        m_hungBanner->setVisible(false);
        auto* bannerLay = new QHBoxLayout(m_hungBanner);
        m_hungLabel = new QLabel(m_hungBanner);
        m_hungLabel->setTextFormat(Qt::PlainText);
        m_hungStopBtn = new QPushButton(tr("Stop App"), m_hungBanner);
        connect(m_hungStopBtn, &QPushButton::clicked, this, [this]() {
            if (!m_hungInstanceId.isEmpty() && m_runtime) {
                m_runtime->stopModuleAsync(m_hungInstanceId);
            }
            m_hungBanner->setVisible(false);
        });
        bannerLay->addWidget(m_hungLabel, 1);
        bannerLay->addWidget(m_hungStopBtn);
        rightLay->addWidget(m_hungBanner);

        m_stack = new QStackedWidget(rightPane);
        m_stack->setObjectName(QStringLiteral("basecampShellWorkspace"));
        auto* welcome = new QLabel(QStringLiteral("Logos Basecamp"), m_stack);
        welcome->setObjectName(QStringLiteral("basecampShellWelcome"));
        welcome->setAlignment(Qt::AlignCenter);
        m_stack->addWidget(welcome);
        rightLay->addWidget(m_stack, 1);

        rootLay->addWidget(rightPane, 1);
        m_window->setCentralWidget(central);

        // Ctrl+Q routes to B1-C5 clean Quit (never QCoreApplication::quit()).
        auto* quitShortcut = new QShortcut(QKeySequence::Quit, m_window.get());
        connect(quitShortcut, &QShortcut::activated, this, [this]() { triggerQuit(); });

        // ConsentPromptService (`CONSENT-PROMPT.md` §2).
        m_consent = std::make_unique<logos::lcn::ConsentPromptService>(
            m_window.get(), m_hostTable, this);
        m_consent->setRemoteMode(m_nodeMode == "remote");
        m_consent->setCallerAppResolver([this](const logos::lcn::ConsentCallerIdentity& caller)
                                            -> std::optional<logos::lcn::ConsentCallerApp> {
            return resolveCallerApp(caller);
        });
        connect(m_consent.get(), &logos::lcn::ConsentPromptService::waitingAppsChanged,
                this, [this](const QSet<QString>& apps) {
                    m_waitingConsentApps = apps;
                    refreshSidebarLabels();
                });

        connect(m_runtime.get(), &ShellRuntimeAdapter::localRuntimeIdResolved,
                this, [this](const QString& rtId) {
                    if (m_consent) m_consent->setLocalRuntimeId(rtId.toStdString());
                });

        connect(m_sidebar, &QListWidget::currentItemChanged,
                this, [this](QListWidgetItem* cur, QListWidgetItem*) {
                    if (!cur) {
                        clearActiveView();
                        return;
                    }
                    const QString key = cur->data(Qt::UserRole).toString();
                    activateViewKey(key);
                });

#if defined(__linux__)
        const QString saveRecPath = QString::fromStdString(config.user_dir) +
                                    QStringLiteral("/state/form-a-saves.cbor");
        m_formA = std::make_unique<logos::views::FormAViewManager>(
            m_hostTable, m_window.get(), saveRecPath, this);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewSurfaceMounted,
                this, &ShellWindowController::onViewSurfaceMounted);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewSurfaceUnmounted,
                this, &ShellWindowController::onViewSurfaceUnmounted);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewUnresponsive,
                this, &ShellWindowController::onViewUnresponsive);
        connect(m_formA.get(), &logos::views::FormAViewManager::viewResponsive,
                this, [this](const QString&, const QString& inst) {
                    if (inst == m_hungInstanceId) m_hungBanner->setVisible(false);
                });
#endif

        // Install event filter on QCoreApplication to intercept QEvent::Quit (B1-C5)
        // and QEvent::FileOpen (warm basecamp:// links).
        if (QCoreApplication* app = QCoreApplication::instance()) {
            app->installEventFilter(this);
            m_window->installEventFilter(this);
        }

        // Schedule startup AFTER `_MODULE_init` returns (`H-25`: never call sync RC in init!).
        QTimer::singleShot(0, this, [this]() { completeStartupOnGui(); });
    }

    ~ShellWindowController() override {
        teardown();
    }

    bool isWindowReady() const noexcept { return m_windowReady.load(std::memory_order_acquire); }

    void registerWindowWaiter(std::shared_ptr<logos::sdk::CompletionCell<bool>> cell) {
        if (!cell) return;
        std::lock_guard<std::mutex> lock(m_waitMu);
        if (m_windowReady.load(std::memory_order_acquire)) {
            cell->complete(true);
            return;
        }
        if (m_stopping.load(std::memory_order_acquire)) {
            cell->complete(false);
            return;
        }
        m_windowWaiters.push_back(std::move(cell));
    }

    void triggerQuit() {
        QStringList openInstances;
        for (const auto& kv : m_mountedViews) {
            if (!kv.second.instanceId.isEmpty()) {
                openInstances.append(kv.second.instanceId);
            }
        }
        if (m_runtime) {
            m_runtime->requestQuit(openInstances);
        }
    }

    // Handles a `basecamp://` link on the Qt GUI thread (`presentation-profile.md` §6).
    // Returns `{accepted, reason}`.
    std::pair<bool, std::string> handleLinkUrlOnGui(const std::string& rawUrl) {
        const QString qurl = QString::fromUtf8(rawUrl.data(), static_cast<qsizetype>(rawUrl.size()));
        const auto parsed = LinkUrl::parse(qurl);
        if (parsed.kind == LinkUrl::Request::Invalid) {
            return {false, parsed.error.isEmpty() ? "invalid basecamp:// URL" : parsed.error.toStdString()};
        }
        if (m_window) {
            m_window->show();
            m_window->raise();
            m_window->activateWindow();
        }
        if (parsed.kind == LinkUrl::Request::RaiseOnly) {
            return {true, {}};
        }
        if (parsed.kind == LinkUrl::Request::Intent && !parsed.intent.isEmpty()) {
            if (parsed.intent == QLatin1String("basecamp.apps.launch")) {
                const QString appName = parsed.params.value(QStringLiteral("app")).toString();
                if (!appName.isEmpty()) {
                    openAppByName(appName);
                    return {true, {}};
                }
            }
            // Intent links are tagged as untrusted external links (`presentation-profile.md` §6).
            qInfo().noquote() << "basecamp_shell: received external intent link:" << parsed.intent;
            return {true, {}};
        }
        return {false, "unsupported link target"};
    }

    logos::lcn::ConsentPromptService* consentService() const noexcept { return m_consent.get(); }
    ShellRuntimeAdapter* runtimeAdapter() const noexcept { return m_runtime.get(); }

    void teardown() {
        if (m_stopping.exchange(true, std::memory_order_acq_rel)) return;

        // 1. Fail any pending wait_window calls immediately.
        {
            std::vector<std::shared_ptr<logos::sdk::CompletionCell<bool>>> waiters;
            {
                std::lock_guard<std::mutex> lock(m_waitMu);
                waiters.swap(m_windowWaiters);
            }
            for (auto& w : waiters) {
                if (w) w->complete(false);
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

        // 3. Stop Form A compositor & channel host (unregisters C2 channel handler first!).
#if defined(__linux__)
        if (m_formA) {
            m_formA->shutdown();
        }
#endif
        m_mountedViews.clear();

        // 4. Close S1 RouteSet and wait boundedly for off-thread daemon ctl workers.
        if (m_runtime) {
            m_runtime->shutdown();
        }
        (void)logos::lcn::workers::waitAll(5000);

        // 5. Destroy window and services on GUI thread before `_MODULE_destroy` returns.
        m_consent.reset();
#if defined(__linux__)
        m_formA.reset();
#endif
        m_runtime.reset();
        m_window.reset();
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
        QListWidgetItem* sidebarItem = nullptr;
    };

    void completeStartupOnGui() {
        if (m_stopping.load(std::memory_order_acquire)) return;

#if defined(__linux__)
        if (m_formA) {
            QString err;
            if (!m_formA->start(&err)) {
                qCritical().noquote() << "basecamp_shell: FormAViewManager failed to start:" << err;
            }
        }
#endif

        if (m_runtime) {
            m_runtime->startAsyncDiscovery();
        }

        if (m_window) {
            (void)m_window->winId();
            if (m_hostTable && m_hostTable->allow_view_window && m_window->windowHandle()) {
                m_hostTable->allow_view_window(m_hostTable->host_ctx, m_window->windowHandle());
            }
            m_window->show();
            m_window->activateWindow();
        }

        m_windowReady.store(true, std::memory_order_release);
        updateConsentForeground();

        std::vector<std::shared_ptr<logos::sdk::CompletionCell<bool>>> waiters;
        {
            std::lock_guard<std::mutex> lock(m_waitMu);
            waiters.swap(m_windowWaiters);
        }
        for (auto& w : waiters) {
            if (w) w->complete(true);
        }
    }

    void openAppByName(const QString& appName) {
        if (!m_runtime) return;
        // Look up the view instance for `appName` (`<appName>_view` or exact instance/module match).
        auto tryOpen = [this, appName]() {
            const auto mods = m_runtime->cachedModules();
            QString targetInstance;
            QString backendInstance;
            for (const auto& r : mods) {
                if (r.module == appName + QLatin1String("_view") ||
                    r.instance == appName + QLatin1String("_view") ||
                    r.module == appName ||
                    r.instance == appName ||
                    (r.packageName == appName && r.module.endsWith(QLatin1String("_view")))) {
                    targetInstance = r.instance;
                }
                if (r.module == appName + QLatin1String("_backend") ||
                    r.instance == appName + QLatin1String("_backend") ||
                    (r.packageName == appName && r.module.endsWith(QLatin1String("_backend")))) {
                    backendInstance = r.instance;
                }
            }
            if (!backendInstance.isEmpty()) {
                m_runtime->startModuleAsync(backendInstance);
            }
            if (!targetInstance.isEmpty()) {
                const auto rec = m_runtime->findByInstance(targetInstance);
                if (rec && rec->state == QLatin1String("error")) {
                    m_runtime->recoverModuleAsync(targetInstance);
                } else {
                    m_runtime->startModuleAsync(targetInstance);
                }
            }
        };

        m_runtime->refreshModulesAsync([tryOpen](bool) { tryOpen(); });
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
        if (!widget || !m_stack || !m_sidebar) return;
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

        m_stack->addWidget(widget);
        mv.sidebarItem = new QListWidgetItem(mv.appId, m_sidebar);
        mv.sidebarItem->setData(Qt::UserRole, key);
        m_mountedViews.emplace(key, mv);

        m_sidebar->setCurrentItem(mv.sidebarItem);
        activateViewKey(key);
        refreshSidebarLabels();
    }

    void onViewSurfaceUnmounted(const QString& moduleName, const QString& instanceId) {
        const QString key = moduleName + QLatin1Char('/') + instanceId;
        auto it = m_mountedViews.find(key);
        if (it == m_mountedViews.end()) return;

        if (it->second.widget && m_stack) {
            m_stack->removeWidget(it->second.widget);
        }
        if (it->second.sidebarItem && m_sidebar) {
            delete m_sidebar->takeItem(m_sidebar->row(it->second.sidebarItem));
        }
        if (m_activeKey == key) {
            m_activeKey.clear();
            m_activeAppId.clear();
        }
        m_mountedViews.erase(it);
        updateConsentForeground();
    }

    void onViewUnresponsive(const QString& moduleName, const QString& instanceId) {
        m_hungInstanceId = instanceId;
        if (m_hungLabel && m_hungBanner) {
            m_hungLabel->setText(
                QStringLiteral("App \"%1\" (%2) is not responding.").arg(moduleName, instanceId));
            m_hungBanner->setVisible(true);
        }
    }

    void activateViewKey(const QString& key) {
        auto it = m_mountedViews.find(key);
        if (it == m_mountedViews.end()) {
            clearActiveView();
            return;
        }
        m_activeKey = key;
        m_activeAppId = it->second.appId;
        if (it->second.widget && m_stack) {
            m_stack->setCurrentWidget(it->second.widget);
        }
#if defined(__linux__)
        if (m_formA) {
            m_formA->setActiveView(it->second.moduleName, it->second.instanceId);
        }
#endif
        updateConsentForeground();
    }

    void clearActiveView() {
        m_activeKey.clear();
        m_activeAppId.clear();
#if defined(__linux__)
        if (m_formA) m_formA->clearActiveView();
#endif
        updateConsentForeground();
    }

    void updateConsentForeground() {
        if (!m_consent) return;
        // On offscreen platform tests, QWindow::isActiveWindow() can stay false even after show();
        // treat visible window on offscreen as active while requiring real active window elsewhere.
        const bool isOffscreen = (QGuiApplication::platformName() == QLatin1String("offscreen"));
        const bool winActive = m_window && m_window->isVisible() &&
                               (m_window->isActiveWindow() || isOffscreen);
        m_consent->setForegroundState(m_activeAppId, winActive);
    }

    void refreshSidebarLabels() {
        for (auto& kv : m_mountedViews) {
            if (!kv.second.sidebarItem) continue;
            QString text = kv.second.appId;
            if (m_waitingConsentApps.contains(kv.second.appId)) {
                text += QStringLiteral(" [Prompt]");
            }
            kv.second.sidebarItem->setText(text);
        }
    }

    ::basecamp_shell_config::Config m_config;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    std::string m_nodeMode;

    std::atomic<bool> m_windowReady{false};
    std::atomic<bool> m_stopping{false};
    std::mutex m_waitMu;
    std::vector<std::shared_ptr<logos::sdk::CompletionCell<bool>>> m_windowWaiters;

    std::unique_ptr<ShellRuntimeAdapter> m_runtime;
    std::unique_ptr<QMainWindow> m_window;
    std::unique_ptr<logos::lcn::ConsentPromptService> m_consent;
#if defined(__linux__)
    std::unique_ptr<logos::views::FormAViewManager> m_formA;
#endif

    QListWidget* m_sidebar = nullptr;
    QStackedWidget* m_stack = nullptr;
    QWidget* m_hungBanner = nullptr;
    QLabel* m_hungLabel = nullptr;
    QPushButton* m_hungStopBtn = nullptr;
    QString m_hungInstanceId;

    std::map<QString, MountedView> m_mountedViews;
    QString m_activeKey;
    QString m_activeAppId;
    QSet<QString> m_waitingConsentApps;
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
        [ctrl, cell, finish, timeoutMs]() {
            if (!ctrl) {
                finish(false);
                return;
            }
            ctrl->registerWindowWaiter(cell);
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
    QPointer<ShellWindowController> ctrl(m_controller.get());
    std::string url = std::move(req.url);
    QMetaObject::invokeMethod(
        m_controller.get(),
        [ctrl, cell, url = std::move(url)]() mutable {
            if (!ctrl) {
                cell->complete({false, "shell stopped"});
                return;
            }
            cell->complete(ctrl->handleLinkUrlOnGui(url));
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
        [ctrl, caller, promptReq = std::move(promptReq), cell, promptId, cancelledEarly]() mutable {
            if (!ctrl || !ctrl->consentService() || cancelledEarly->load(std::memory_order_acquire)) {
                auto out = std::make_shared<logos::lcn::ConsentPromptOutcome>();
                out->failureCode = "unavailable";
                out->failureDetail = "prompt cancelled";
                cell->complete(std::move(out));
                return;
            }
            // Refresh moduleName from cached Runtime Control records if known.
            if (ctrl->runtimeAdapter() && !caller.instanceId.empty()) {
                if (auto rec = ctrl->runtimeAdapter()->findByInstance(
                        QString::fromStdString(caller.instanceId))) {
                    caller.moduleName = rec->module.toStdString();
                }
            }
            const std::uint64_t id = ctrl->consentService()->submitPrompt(
                caller, promptReq,
                [cell](logos::lcn::ConsentPromptOutcome&& outcome) {
                    auto box = std::make_shared<logos::lcn::ConsentPromptOutcome>(std::move(outcome));
                    cell->complete(std::move(box));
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
