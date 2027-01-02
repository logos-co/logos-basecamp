#include "BasecampShellModule.h"
#include "ShellRuntimeAdapter.h"
#include "SharedWindowOpening.h"
#include "ViewRun.h"
#include "WindowEnd.h"

#include "../app/MainUIBackend.h"
#include "../app/PluginLoader.h"
#include "../app/ShellHostAdapter.h"
#include "../app/ShellIntents.h"
#include "../app/dialogs/SheetGate.h"
#include "../app/dialogs/TrustedDialogUtil.h"
#include "../app/dialogs/WindowRestartDialog.h"
#include "../app/intents/IntentsModuleHost.h"
#include "../app/intents/PresenterAnswer.h"
#include "../app/interfaces/DefaultApps.h"
#include "../app/lcn/ConsentPromptService.h"
#include "../app/lcn/AppsComeBack.h"
#include "../app/lcn/HiddenWindow.h"
#include "../app/lcn/LcnCoreRuntime.h"
#include "../app/lcn/StoreOrder.h"
#include "../app/lcn/OwnRulesNews.h"
#include "../app/lcn/ReopenApp.h"
#include "../app/lcn/WorkerThreads.h"
#include "../app/links/LinkUrl.h"
#include "../app/links/LinkUrlInbox.h"
#include "../app/utils/BuiltInApps.h"
#include "../app/utils/Frontmost.h"
#include "../app/utils/HostProfile.h"
#include "../app/views/FormBViewManager.h"
#include "../app/views/IViewSurfaceHost.h"
#include "../app/window.h"
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
#include "../app/views/FormAViewManager.h"
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <logos/qt/cbor_variant.hpp>

#include <QAccessible>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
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
#include <QMap>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QStyleHints>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string_view>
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

using ClaimedViewFn = std::function<void(const QString& appName,
                                         const QString& viewMod,
                                         const QString& viewInst,
                                         const QString& backendMod,
                                         const QString& backendInst)>;

// A rule of the person's holds an app back in this run: it is said before anything is asked or started.
bool failIfHeldBack(logos::views::IViewSurfaceHost* surface, const ShellRuntimeAdapter* runtime, const QString& app,
                    const QStringList& instances) {
    for (const QString& instance : instances) {
        const auto held = instance.isEmpty() ? std::nullopt : runtime->heldBack(instance);
        if (!held) continue;
        qWarning().noquote() << "own rules:" << held->byName();
        emit surface->surfaceFailed(app, held->ofTheOpened());
        return true;
    }
    return false;
}

#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
// `IViewSurfaceHost` adapter mounting a sandboxed Q5 Form A view inside `MainShellView`
// (`B1A-R1`, `G1265`) without linking Stage-2 `InProcessQmlSurface` or `WaylandProcessQmlSurface`.
class FormASurfaceHost final : public logos::views::IViewSurfaceHost {
    Q_OBJECT

public:
    FormASurfaceHost(logos::views::FormAViewManager* formA,
                     ShellRuntimeAdapter* runtime,
                     ClaimedViewFn onClaimed,
                     QObject* parent = nullptr)
        : logos::views::IViewSurfaceHost(parent),
          m_formA(formA),
          m_runtime(runtime),
          m_run(runtime),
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
    QString viewInstance() const override { return m_viewInstance; }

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
        if (!m_runtime || m_viewInstance.isEmpty() || m_runtime->heldBack(m_viewInstance)) return false;
        m_runtime->stopModuleAsync(m_viewInstance);
        m_runtime->startModuleAsync(m_viewInstance);
        return true;
    }

    void unload() override {
        m_loaded = false;   // first: closing the channel reports the view gone
        stopView();
        if (m_container) {
            delete m_container;
            m_container = nullptr;
            m_layout = nullptr;
        }
    }

    void stopView() override { m_run.close([this]() { closeChannel(); }); }

    // The channel is closed by its name, so only once the stop is taken: a view that was started again has one of the same name.
    void stopEndedView() override { m_run.stopEnded([this]() { closeChannel(); }); }

private:
    void closeChannel() {
        if (m_formA && !m_viewModule.isEmpty() && !m_viewInstance.isEmpty()) {
            m_formA->closeViewChannel(m_viewModule, m_viewInstance);
        }
    }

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
        if (failIfHeldBack(this, m_runtime, m_appName, {viewInst, backendInst})) return;
        m_viewModule = viewMod;
        m_viewInstance = viewInst;
        m_run.is(viewInst);
        if (m_onClaimed) m_onClaimed(m_appName, viewMod, viewInst, m_backendModule, backendInst);

        if (QWidget* existing = m_formA->surfaceWidget(viewMod, viewInst)) {
            attachWidget(existing);
            return;
        }

        if (!backendInst.isEmpty()) {
            m_runtime->startModuleAsync(backendInst);
        }
        startView();

        QPointer<FormASurfaceHost> self(this);
        QTimer::singleShot(30000, this, [self]() {
            if (self && !self->m_wasLoaded) {
                emit self->surfaceFailed(
                    self->m_appName,
                    QStringLiteral("Timed out waiting for %1 Form A view surface").arg(self->m_appName));
            }
        });
    }

    // A refusal that passes by itself is waited out [G1515]. After any other failure the time limit counts, since logosd may try again.
    void startView() {
        const auto answered = [self = QPointer<FormASurfaceHost>(this)](bool ok, const QString& why) {
            if (ok || !self || !self->m_container || self->m_wasLoaded) return;
            if (!logos::shell::passesByItself(why.toStdString()) || ++self->m_tries > logos::shell::kMostTries) return;
            qInfo().noquote() << "basecamp_shell:" << self->m_appName << "waits a moment:" << why;
            QTimer::singleShot(logos::shell::kTryEveryMs, self, [self]() {
                if (!self->m_runtime) return;
                self->m_runtime->refreshModulesAsync([self](bool) {
                    if (self && self->m_container && !self->m_wasLoaded) self->startView();   // not closed meanwhile
                });
            });
        };
        const auto rec = m_runtime->findByInstance(m_viewInstance);
        if (rec && rec->state == QLatin1String("error")) m_runtime->recoverModuleAsync(m_viewInstance, answered);
        else m_runtime->startModuleAsync(m_viewInstance, answered);
    }

    void onMounted(const QString& mod, const QString& inst, QWidget* w) {
        if (mod != m_viewModule || inst != m_viewInstance || !w) return;
        attachWidget(w);
    }

    void onUnmounted(const QString& mod, const QString& inst) {
        if (mod != m_viewModule || inst != m_viewInstance || !m_loaded) return;
        m_loaded = false;
        m_run.gone();
        if (m_runtime) m_runtime->whenNotQuitting(this, [this] { if (!m_loaded) emit surfaceCrashed(m_appName, 0); });
    }

    void attachWidget(QWidget* w) {
        if (!m_container || !m_layout || !w) return;
        if (m_surfaceWidget == w && m_loaded) return;
        m_surfaceWidget = w;
        m_layout->addWidget(w);
        w->show();
        m_loaded = m_wasLoaded = true;
        m_run.shown(m_viewInstance);
        emit surfaceReady(m_appName, m_container);
    }

    QPointer<logos::views::FormAViewManager> m_formA;
    QPointer<ShellRuntimeAdapter> m_runtime;
    ViewRun m_run;
    ClaimedViewFn m_onClaimed;
    QString m_appName;
    QString m_backendModule;
    QString m_viewModuleHint;
    QString m_viewModule;
    QString m_viewInstance;
    QPointer<QWidget> m_container;
    QVBoxLayout* m_layout = nullptr;
    QPointer<QWidget> m_surfaceWidget;
    bool m_loaded = false;
    bool m_wasLoaded = false;   // the view has been there, also when it is gone again
    int m_tries = 0;
};
#endif

const lcn_form_b_host_v1_t* resolveFormBHostTable() {
    using Fn = const lcn_form_b_host_v1_t* (*)();
#if defined(_WIN32)
    FARPROC sym = ::GetProcAddress(::GetModuleHandleW(nullptr), "lcn_form_b_host_v1");
#else
    void* sym = ::dlsym(RTLD_DEFAULT, "lcn_form_b_host_v1");
#endif
    if (!sym) return nullptr;
    const auto* tbl = reinterpret_cast<Fn>(sym)();
    if (!tbl || tbl->version != LCN_FORM_B_HOST_VERSION || tbl->size < sizeof(lcn_form_b_host_v1_t)) {
        return nullptr;
    }
    return tbl;
}

bool shouldUseFormBGroup(const lcn_form_b_host_v1_t* formBHost) {
#if !defined(__linux__) || defined(LOGOS_LINUX_FORM_B)
    return formBHost != nullptr;
#else
    if (!formBHost || !formBHost->get_current_member) return false;
    lcn_member_identity_t id{};
    id.size = sizeof(id);
    if (formBHost->get_current_member(formBHost->host_ctx, &id) != 0) return false;
    // In `lcn-qt-host --group`, `member_seq >= 1` (0 in solo Form A mode).
    return id.member_seq >= 1u;
#endif
}

// [B1-B, G1266, Q4, G1109] `IViewSurfaceHost` adapter mounting a Form B shared host group `"ui"`
// `QQuickWidget` surface inside `MainShellView`. An installed app's view is in the group since its
// install, or gets in here (D2 `admit-group-member`); a program that is older than that restarts first [G1476].
class FormBSurfaceHost final : public logos::views::IViewSurfaceHost {
    Q_OBJECT

public:
    FormBSurfaceHost(logos::views::FormBViewManager* formB,
                     ShellRuntimeAdapter* runtime,
                     logos::lcn::LcnCoreRuntime* core,
                     QWidget* parentWindow,
                     logos::dialogs::SheetGate* sheets,
                     const lcn_trusted_qt_host_v1_t* hostTable,
                     QString sessionDir,
                     std::shared_ptr<QString> restartedFor,
                     ClaimedViewFn onClaimed,
                     QObject* parent = nullptr)
        : logos::views::IViewSurfaceHost(parent),
          m_formB(formB),
          m_runtime(runtime),
          m_run(runtime),
          m_core(core),
          m_parentWindow(parentWindow),
          m_sheets(sheets),
          m_hostTable(hostTable),
          m_sessionDir(std::move(sessionDir)),
          m_restartedFor(std::move(restartedFor)),
          m_onClaimed(std::move(onClaimed)) {}

    ~FormBSurfaceHost() override {
        unload();
    }

    QWidget* widget() const override { return m_container; }
    QQuickWidget* quickWidget() const override { return nullptr; }
    LogosQmlBridge* bridge() const override { return nullptr; }
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const override { return {}; }
    QString appName() const override { return m_appName; }
    QString backendModule() const override { return m_backendModule; }
    bool isLoaded() const override { return m_loaded; }
    QString viewInstance() const override { return m_viewInstance; }

    void load(const logos::views::ViewSurfaceSpec& spec) override {
        m_appName = spec.appName;
        m_backendModule = spec.backendModule;
        m_viewModuleHint = spec.viewModule;
        m_opening = SharedWindowOpening(!m_appName.isEmpty() && *m_restartedFor == m_appName);
        if (!m_formB || !m_runtime) {
            emit surfaceFailed(m_appName, QStringLiteral("Form B view host is unavailable"));
            return;
        }
        m_container = new QWidget();
        m_container->setObjectName(QStringLiteral("formBSurfaceContainer_%1").arg(m_appName));
        m_layout = new QVBoxLayout(m_container);
        m_layout->setContentsMargins(0, 0, 0, 0);
        m_layout->setSpacing(0);

        connect(m_formB, &logos::views::FormBViewManager::viewSurfaceMounted,
                this, &FormBSurfaceHost::onMounted);
        // [G1109] Synchronous direct connection so we detach BEFORE FormBSurfaceHandle::release().
        connect(m_formB, &logos::views::FormBViewManager::viewSurfaceUnmounted,
                this, &FormBSurfaceHost::onUnmounted, Qt::DirectConnection);

        QPointer<FormBSurfaceHost> self(this);
        m_runtime->refreshModulesAsync([self](bool) {
            if (!self) return;
            self->resolveAndCheckAdmission();
        });
    }

    bool reload() override {
        if (!m_runtime || m_viewInstance.isEmpty() || m_runtime->heldBack(m_viewInstance)) return false;
        m_runtime->stopModuleAsync(m_viewInstance);
        m_runtime->startModuleAsync(m_viewInstance);
        return true;
    }

    void unload() override {
        if (m_restartDialog) {
            m_restartDialog->disconnect(this);   // closed with the app: nobody said "not now"
            delete m_restartDialog;
            m_restartDialog = nullptr;
        }
        stopView();
        detachSurfaceSynchronously();
        m_loaded = false;
        if (m_container) {
            delete m_container;
            m_container = nullptr;
            m_layout = nullptr;
        }
    }

    void stopView() override { m_run.close(); }

    void stopEndedView() override { m_run.stopEnded(); }

private:
    void resolveAndCheckAdmission() {
        if (!m_runtime || !m_formB) {
            emit surfaceFailed(m_appName, QStringLiteral("Form B runtime stopped"));
            return;
        }
        const auto mods = m_runtime->cachedModules();
        QString viewMod;
        QString viewInst;
        QString backendInst;
        QString pkgName;
        QString pkgVersion;
        for (const auto& r : mods) {
            if ((!m_viewModuleHint.isEmpty() && (r.module == m_viewModuleHint || r.instance == m_viewModuleHint)) ||
                r.module == m_appName + QLatin1String("_view") ||
                r.instance == m_appName + QLatin1String("_view") ||
                (r.packageName == m_appName && r.module.endsWith(QLatin1String("_view")))) {
                viewMod = r.module;
                viewInst = r.instance;
                pkgName = r.packageName;
                pkgVersion = r.packageVersion;
            }
            if ((!m_backendModule.isEmpty() && (r.module == m_backendModule || r.instance == m_backendModule)) ||
                r.module == m_appName + QLatin1String("_backend") ||
                (r.packageName == m_appName && r.module.endsWith(QLatin1String("_backend")))) {
                backendInst = r.instance;
            }
        }
        if (viewInst.isEmpty()) {
            emit surfaceFailed(
                m_appName,
                QStringLiteral("%1 has no installed Q5 Form B view module in this session").arg(m_appName));
            return;
        }
        if (failIfHeldBack(this, m_runtime, m_appName, {viewInst, backendInst})) return;
        m_viewModule = viewMod;
        m_viewInstance = viewInst;
        m_run.is(viewInst);
        m_backendInstance = backendInst;
        m_packageName = pkgName;
        m_packageVersion = pkgVersion;

        // [RUN-0994, RUN-0995, LFB-C4] Authoritatively determine whether `viewInst` is an offline
        // built-in (no `selection.package`) or a package-backed third-party view (`selection.package`
        // present) via Runtime Control `get_execution_summary`. Never rely on `list_modules`, which
        // omits `package` — fail closed if `get_execution_summary` fails!
        QPointer<FormBSurfaceHost> self(this);
        m_runtime->getExecutionSummaryPackageAsync(
            viewInst,
            [self, viewMod](bool summaryOk, const QString& summaryPkg, const QString& summaryVer,
                            const QString& summaryErr) {
                if (!self) return;
                if (!summaryOk) {
                    emit self->surfaceFailed(
                        self->m_appName,
                        QStringLiteral("Unable to inspect execution summary for %1: %2")
                            .arg(viewMod, summaryErr.isEmpty() ? QStringLiteral("unavailable") : summaryErr));
                    return;
                }
                if (!summaryPkg.isEmpty()) {
                    self->m_packageName = summaryPkg;
                    self->m_packageVersion = summaryVer;
                }
                // Non-package offline built-in Q5 views are admitted offline in `host_groups.ui.members`.
                if (self->m_packageName.isEmpty()) {
                    self->startAdmittedView();
                    return;
                }

                // Package-backed third-party view: verify D2 group `"ui"` admission before starting!
                self->m_runtime->queryUiGroupAsync(
                    [self](bool ok, std::optional<logos::lcn::HostGroupInfo> info, const QString& err) {
                        if (!self) return;
                        if (!ok || !info) {
                            emit self->surfaceFailed(
                                self->m_appName,
                                QStringLiteral("Unable to inspect host group \"ui\": %1")
                                    .arg(err.isEmpty() ? QStringLiteral("unavailable") : err));
                            return;
                        }
                        self->readInstalledPackage(std::move(*info));
                    });
            });
    }

    // The verified signer and the manifest root, both from the Package Manager's record: an admission holds
    // for one signer's module, and logosd compares the root with the one that the person approved.
    void readInstalledPackage(logos::lcn::HostGroupInfo groupInfo) {
        QPointer<FormBSurfaceHost> self(this);
        // On a thread that the shell waits for at quit: the Package Manager may take its time.
        logos::lcn::workers::start([self, core = m_core, package = m_packageName, version = m_packageVersion,
                                    groupInfo = std::move(groupInfo)]() mutable {
            QString why;
            const QVariantList records = core ? core->listInstalledPackages(&why) : QVariantList();
            auto seen = logos::lcn::installedInspection(records, package, version, why.isEmpty() ? &why : nullptr);
            QMetaObject::invokeMethod(qApp, [self, groupInfo = std::move(groupInfo), seen = std::move(seen), why]() {
                if (!self || !self->m_container) return;   // closed meanwhile
                if (!seen) {
                    emit self->surfaceFailed(
                        self->m_appName,
                        QStringLiteral("The installed app %1 could not be checked: %2").arg(self->m_appName, why));
                    return;
                }
                self->letInAndStart(groupInfo, *seen);
            }, Qt::QueuedConnection);
        });
    }

    // Installing the app was the consent [G1476]: a view that is not in the window's group yet is let in without a question, by
    // the signer and the contents that the Package Manager has. SharedWindowOpening.h says what the answers mean.
    void letInAndStart(const logos::lcn::HostGroupInfo& groupInfo, const logos::lcn::PackageInspection& seen) {
        if (!m_runtime) return;   // the window is going
        const auto req = logos::lcn::windowAdmission(m_viewModule, m_viewInstance, seen.signerPublicKey, seen.commitment.valueRoot);
        if (!req) {
            fail(QStringLiteral("The installed app %1 could not be checked: its signer or its contents are not known").arg(m_appName));
            return;
        }
        if (groupInfo.admits(req->module, req->signer)) {
            startAdmittedView();
            return;
        }
        QPointer<FormBSurfaceHost> self(this);
        m_runtime->admitUiGroupMemberAsync(
            *req, [self](bool ok, std::optional<logos::lcn::AdmitGroupMemberResult> res, const QString& err) {
                if (!self || !self->m_container) return;   // closed meanwhile
                if (!ok || !res) {
                    self->fail(QStringLiteral("%1 could not be let into Logos Basecamp's window: %2").arg(self->m_appName, err));
                    return;
                }
                self->go(self->m_opening.admitted(res->already_admitted, res->restart_required));
            });
    }

    void fail(const QString& why) {
        qWarning().noquote() << "basecamp_shell:" << why;
        emit surfaceFailed(m_appName, why);
    }

    void go(OpeningStep step, const QString& why = {}) {
        if (!m_runtime) return;
        switch (step) {
        case OpeningStep::Start: startAdmittedView(); return;
        case OpeningStep::Wait: return;
        case OpeningStep::StartAgain:
            qWarning().noquote() << "basecamp_shell:" << m_appName << "is started once more after:" << why;
            m_runtime->startModuleAsync(m_viewInstance, startAnswered());
            return;
        case OpeningStep::TryAgainSoon:
            qInfo().noquote() << "basecamp_shell:" << m_appName << "waits a moment:" << why;
            QTimer::singleShot(logos::shell::kTryEveryMs, this, [this]() {
                if (!m_runtime) return;
                // What the view is by now: core may have started it by itself, and each refusal gives it a new revision.
                m_runtime->refreshModulesAsync([self = QPointer<FormBSurfaceHost>(this)](bool) {
                    if (self && self->m_container && !self->m_wasLoaded) self->startView();   // not closed meanwhile
                });
            });
            return;
        case OpeningStep::NeedsRestart: askToRestart(); return;
        case OpeningStep::RestartInVain:
            fail(QStringLiteral("%1 did not open, although Logos Basecamp's window was restarted for it. Quit Logos Basecamp and start it "
                                "again to open %1.").arg(m_appName));
            return;
        case OpeningStep::Failed: fail(QStringLiteral("%1 did not start: %2").arg(m_appName, why)); return;
        }
    }

    std::function<void(bool ok, const QString& error)> startAnswered() {
        return [self = QPointer<FormBSurfaceHost>(this)](bool ok, const QString& why) {
            if (!self) return;
            const OpeningStep next = self->m_opening.started(ok, why.toStdString());
            if (logos::shell::endsTheRestart(next) && *self->m_restartedFor == self->m_appName) self->m_restartedFor->clear();
            if (self->m_container && !self->m_wasLoaded) self->go(next, why);
        };
    }

    void askToRestart() {
        m_needsRestart = true;   // no picture comes in this window
        qInfo().noquote() << "basecamp_shell:" << m_appName << "opens after a restart of the window";
        auto* dlg = new logos::dialogs::WindowRestartDialog(m_appName, m_parentWindow, m_hostTable);
        if (!dlg->isTrusted()) {
            delete dlg;
            fail(QStringLiteral("%1 opens only after a restart of Logos Basecamp's window. Quit Logos Basecamp and start it again to open it.")
                     .arg(m_appName));
            return;
        }
        m_restartDialog = dlg;
        // First of all in both answers, and later rather than at once: unload() deletes a notice that it still finds here.
        const auto answered = [this]() {
            if (m_restartDialog) m_restartDialog->deleteLater();
            m_restartDialog = nullptr;
        };
        connect(dlg, &logos::dialogs::WindowRestartDialog::postponed, this, [this, answered]() {
            answered();
            fail(QStringLiteral("%1 is installed. It opens once Logos Basecamp's window has restarted: open it again when that suits you.")
                     .arg(m_appName));
        });
        connect(dlg, &logos::dialogs::WindowRestartDialog::restartChosen, this, [this, answered]() {
            answered();
            if (m_runtime) restartWindow();
        });
        m_sheets->open(dlg);
    }

    // logosd stops the group and starts it again, on every system [G1474]. A program of ours that starts the window as soon as the old
    // one is gone can be faster than logosd's look at the group, which then ends the new window for the old one, and on Windows core
    // ends such a program with the window. The name of the app goes from this window to the next one in a file.
    void restartWindow() {
        const std::filesystem::path session = logos::lcn::pathOf(m_sessionDir);
        if (!m_appName.isEmpty() &&
            !logos::lcn::leaveToReopen(session, m_appName.toStdString(), QDateTime::currentMSecsSinceEpoch(), &logos::lcn::writeWhole))
            qWarning().noquote() << "basecamp_shell: the next window does not open" << m_appName << "by itself: the session's folder takes no file";
#if defined(Q_OS_WIN)
        // The person has just used this window. The next one is another program's, which could not come to the front by itself.
        if (!::AllowSetForegroundWindow(ASFW_ANY))
            qWarning().noquote() << "basecamp_shell: the next window may open behind others: Windows error" << ::GetLastError();
#endif
        QPointer<FormBSurfaceHost> self(this);
        m_runtime->restartUiGroupAsync([self, session](const QString& why, bool mayStillCome) {
            if (mayStillCome) {   // the file stays: the window may end yet, and the next one opens the app then
                if (self)
                    emit self->surfaceFailed(self->m_appName,
                                             QStringLiteral("%1 opens after a restart of Logos Basecamp's window. Logos Basecamp asked for it and got no "
                                                            "answer (%2), so the window may still close and come back. If it does not within a "
                                                            "minute, quit Logos Basecamp and start it again to open %1.")
                                                 .arg(self->m_appName, why));
                return;
            }
            (void)logos::lcn::takeToReopen(session, 0);   // it goes, unread
            if (!self) return;
            emit self->surfaceFailed(self->m_appName,
                                     QStringLiteral("%1 may share the window now, but Logos Basecamp could not restart its window (%2). Quit Logos "
                                                    "Basecamp and start it again to open %1.")
                                         .arg(self->m_appName, why));
        });
    }

    // With its answer to `m_opening`. A view that does not start at all goes with this surface (PluginLoader), whose end stops it: so
    // the Runtime does not start it later by itself, after the person has read that it did not start.
    void startView() {
        if (!m_runtime) return;
        const auto rec = m_runtime->findByInstance(m_viewInstance);
        if (rec && rec->state == QLatin1String("error")) {
            m_runtime->recoverModuleAsync(m_viewInstance, startAnswered());
        } else {
            m_runtime->startModuleAsync(m_viewInstance, startAnswered());
        }
    }

    void startAdmittedView() {
        if (!m_runtime || !m_formB) return;
        if (m_onClaimed) m_onClaimed(m_appName, m_viewModule, m_viewInstance, m_backendModule, m_backendInstance);

        if (QWidget* existing = m_formB->surfaceWidget(m_viewModule, m_viewInstance)) {
            attachWidget(existing);
            return;
        }

        if (!m_backendInstance.isEmpty()) {
            m_runtime->startModuleAsync(m_backendInstance);
        }
        startView();

        QPointer<FormBSurfaceHost> self(this);
        QTimer::singleShot(30000, this, [self]() {
            if (self && !self->m_wasLoaded && !self->m_needsRestart) {
                emit self->surfaceFailed(
                    self->m_appName,
                    QStringLiteral("Timed out waiting for %1 Form B view surface").arg(self->m_appName));
            }
        });
    }

    void onMounted(const QString& mod, const QString& inst, QWidget* w) {
        if (mod != m_viewModule || inst != m_viewInstance || !w) return;
        attachWidget(w);
    }

    void detachSurfaceSynchronously() {
        if (m_surfaceWidget) {
            if (m_layout) m_layout->removeWidget(m_surfaceWidget);
            m_surfaceWidget->hide();
            m_surfaceWidget->setParent(nullptr);
            m_surfaceWidget.clear();
        }
    }

    void onUnmounted(const QString& mod, const QString& inst) {
        if (mod != m_viewModule || inst != m_viewInstance) return;
        detachSurfaceSynchronously();
        if (!m_loaded) return;
        m_loaded = false;
        m_run.gone();
        if (m_runtime) m_runtime->whenNotQuitting(this, [this] { if (!m_loaded) emit surfaceCrashed(m_appName, 0); });
    }

    void attachWidget(QWidget* w) {
        if (!m_container || !m_layout || !w) return;
        if (m_surfaceWidget == w && m_loaded) return;
        m_surfaceWidget = w;
        m_layout->addWidget(w);
        w->show();
        m_loaded = m_wasLoaded = true;
        m_run.shown(m_viewInstance);
        emit surfaceReady(m_appName, m_container);
    }

    QPointer<logos::views::FormBViewManager> m_formB;
    QPointer<ShellRuntimeAdapter> m_runtime;
    ViewRun m_run;
    logos::lcn::LcnCoreRuntime* m_core = nullptr;
    QPointer<QWidget> m_parentWindow;
    QPointer<logos::dialogs::SheetGate> m_sheets;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    QString m_sessionDir;
    std::shared_ptr<QString> m_restartedFor;   // the app that this window was restarted for: the window's, one for all its hosts
    SharedWindowOpening m_opening;
    ClaimedViewFn m_onClaimed;
    QString m_appName;
    QString m_backendModule;
    QString m_viewModuleHint;
    QString m_viewModule;
    QString m_viewInstance;
    QString m_backendInstance;
    QString m_packageName;
    QString m_packageVersion;
    QPointer<QWidget> m_container;
    QVBoxLayout* m_layout = nullptr;
    QPointer<QWidget> m_surfaceWidget;
    QPointer<logos::dialogs::WindowRestartDialog> m_restartDialog;
    bool m_loaded = false;
    bool m_wasLoaded = false;   // the view has been there, also when it is gone again
    bool m_needsRestart = false;
};

}  // namespace

// What the launcher says that the built-ins are called in this session.
logos::builtin::InstanceNames namesOf(const ::basecamp_shell_config::Config& config) {
    std::vector<logos::builtin::InstanceNames::Named> all;
    for (const auto& b : config.built_in_instances.value_or({})) {
        logos::builtin::InstanceNames::Named named{b.first, b.present.value_or(""), {}};
        for (const auto& f : b.former) {
            logos::builtin::InstanceNames::Former former{f.instance, {}};
            for (const auto& p : f.providers) former.providers.push_back({p.contract, p.provider});
            named.former.push_back(std::move(former));
        }
        all.push_back(std::move(named));
    }
    return logos::builtin::InstanceNames(std::move(all));
}

class ShellWindowController final : public QObject {
    Q_OBJECT

public:
    ShellWindowController(const logos::sdk::Services& services,
                          const ::basecamp_shell_config::Config& config,
                          const lcn_trusted_qt_host_v1_t* hostTable)
        : QObject(nullptr),
          m_config(config),
          m_names(namesOf(config)),
          m_hostTable(hostTable),
          m_formBHost(resolveFormBHostTable()),
          m_useFormB(shouldUseFormBGroup(m_formBHost)),
          m_nodeMode(nodeModeString(config.node_mode)) {
        m_runtime = std::make_unique<ShellRuntimeAdapter>(
            services, config.ctl_socket, m_nodeMode, this, m_useFormB);
        m_runtime->setNames(m_names);

        // [Q4-C1, G1266] Under Form B shared host group `"ui"`, `FormBEmbedder::start()` MUST
        // register synchronously inside `_basecamp_shell_init` (on the Qt GUI thread) so
        // `lcn_current_member_host_data()` authenticates `basecamp_shell`!
        if (m_useFormB && m_formBHost != nullptr) {
            const QString saveRecPath = QString::fromStdString(m_config.user_dir) +
                                        QStringLiteral("/state/form-b-saves.cbor");
            m_formB = std::make_unique<logos::views::FormBViewManager>(
                m_formBHost, m_hostTable, nullptr, saveRecPath, /*interceptQuit=*/true, this);
            connect(m_formB.get(), &logos::views::FormBViewManager::viewSurfaceMounted,
                    this, &ShellWindowController::onViewSurfaceMounted);
            connect(m_formB.get(), &logos::views::FormBViewManager::viewSurfaceUnmounted,
                    this, &ShellWindowController::onViewSurfaceUnmounted, Qt::DirectConnection);
            connect(m_formB.get(), &logos::views::FormBViewManager::quitRequested,
                    this, &ShellWindowController::triggerQuit);
            QString formBErr;
            if (!m_formB->start(&formBErr)) {
                qCritical().noquote() << "basecamp_shell: FormBViewManager failed to start:" << formBErr;
                m_formB.reset();
            }
        }
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        // Here too before the init returns: then core counts the shell as ready and opens the channels of all views that run [G1517].
        if (!m_useFormB) {
            m_formA = std::make_unique<logos::views::FormAViewManager>(
                m_hostTable, nullptr, QString::fromStdString(m_config.user_dir) + QStringLiteral("/state/form-a-saves.cbor"), this);
            QString formAErr;
            if (!m_formA->listen(&formAErr)) qCritical().noquote() << "basecamp_shell: FormAViewManager does not listen:" << formAErr;
        }
#endif

        logos::lcn::neverWaitHere();

        // Install event filter on QCoreApplication to intercept QEvent::Quit (B1-C5)
        // and QEvent::FileOpen (warm basecamp:// links).
        if (QCoreApplication* app = QCoreApplication::instance()) {
            app->installEventFilter(this);
        }

        // Schedule full UI & runtime startup AFTER `_MODULE_init` returns (`H-25`: never call
        // sync RC or blocking daemon IPC inside `_MODULE_init`!).
#ifdef LOGOS_DIRECT_STATIC
        QTimer::singleShot(0, this, [this]() { completeDirectStaticStartupOnGui(); });
#else
        QTimer::singleShot(0, this, [this]() { completeStartupOnGui(); });
#endif
    }

    ~ShellWindowController() override {
        teardown();
    }

    bool isWindowReady() const noexcept { return m_windowReady.load(std::memory_order_acquire); }
    // The person quits: the window is on its way out, and a launcher that asks for it is to begin a new session.
    bool isQuitting() const noexcept { return m_quitting.load(std::memory_order_acquire); }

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

    // What logosd's next start of the window goes by (HiddenWindow.h).
    void keepHidden(bool hidden, bool told = false) {
        const std::filesystem::path session = logos::lcn::pathOf(QString::fromStdString(m_config.session_dir));
        const std::string_view word = told ? logos::lcn::kToldWord : "";
        if (!hidden) logos::lcn::forgetHidden(session);
        else if (!logos::lcn::writeWhole(session / logos::lcn::kHiddenFile, {word.begin(), word.end()}))
            qWarning() << "basecamp_shell: the session's folder takes no file: a restart of the window would show it";
    }

    void triggerQuit() {
        m_quitting.store(true, std::memory_order_release);
        if (m_window) m_window->quitBegins();
        keepHidden(false);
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
            m_runtime->requestQuit(openInstances, [this] { return whatTheQuitEndsToo(); });
        }
    }

    QStringList whatTheQuitEndsToo() {
        if (m_stopping.load(std::memory_order_acquire) || !m_window || !m_window->backend()) return {};
        QSet<QString> listed, running;
        for (const auto& m : m_runtime->cachedModules()) {
            listed.insert(m.module);
            if (m.running) running.insert(m.module);
        }
        QStringList modules = m_window->backend()->endedByAQuit(running);
        modules.removeIf([&listed](const QString& m) { return !listed.contains(m); });
        return modules;
    }

    // logosd has refused the Quit or did not answer it. Whoever quit has the window again, which says so, and can quit again.
    void quitFailed() {
        if (m_stopping.load(std::memory_order_acquire) || !m_window) return;
        qWarning() << "basecamp_shell: logosd did not end Basecamp at the Quit, so Basecamp goes on";
        m_quitting.store(false, std::memory_order_release);
        m_window->goOn();
        lookAtApps();   // the Quit may have stopped some
    }

    // What came while Basecamp quits is not lost when the Quit fails: it runs then, or now without a Quit, and not at all at the end.
    void unlessItEnds(std::function<void()> then) {
        auto here = [this, then = std::move(then)] { if (!m_stopping.load(std::memory_order_acquire)) then(); };
        if (m_runtime) m_runtime->whenNotQuitting(this, std::move(here));
        else here();
    }

    // Handles a `basecamp://` link on the Qt GUI thread strictly via `LinkUrlInbox` ->
    // `LinkRequestCoordinator` (`B1A-R4`, `docs/presentation-profile.md` §6):
    //   - Invalid URLs emit `linkFailed` (no untrusted URL echoed) and answer `false` with the reason.
    //   - `basecamp://app/<name>` goes through `MainUIBackend::beginAppLaunch` (admitted app
    //     registry check + startup park deadline, NEVER arbitrary Runtime module starts).
    //   - `basecamp://intent/<name>?p=...` routes as untrusted requester `"logos_link"` enforcing
    //     `"web": true` opt-in, emitting `linkFailed` on refusal and answering `false` with the reason!
    using LinkAnswer = std::function<void(bool accepted, const std::string& reason)>;
    void handleLinkUrlOnGui(const std::string& rawUrl, LinkAnswer answer = {}) {
        if (!answer) answer = [](bool, const std::string&) {};
        if (m_stopping.load(std::memory_order_acquire)) {   // the end's first events: the window is there, and about to go
            answer(false, "Logos Basecamp is ending; try it again in a moment");
            return;
        }
        const QString qurl = QString::fromUtf8(rawUrl.data(), static_cast<qsizetype>(rawUrl.size()));
        const auto parsed = LinkUrl::parse(qurl);
        if (parsed.kind == LinkUrl::Request::Invalid) {
            // Post so `LinkRequestCoordinator` emits `linkFailed` -> `linkFailedToast`!
            LinkUrlInbox::instance().post(qurl);
            answer(false, parsed.error.isEmpty() ? "invalid basecamp:// URL" : parsed.error.toStdString());
            return;
        }

        if (!m_window || !m_window->backend()) {
            LinkUrlInbox::instance().post(qurl);
            answer(true, {});
            return;
        }

        // Another start of Basecamp. At once, and not only when the apps are known, as the inbox has it.
        if (parsed.kind == LinkUrl::Request::RaiseOnly) {
            m_window->restoreWindow();
            answer(true, {});
            return;
        }

        // [B1A-R10] Refresh installed Q5 package inventory before handling `basecamp://app/<name>`
        // so apps installed while the shell is running are immediately discoverable. The link waits for
        // it, and the window does not.
        if (parsed.kind == LinkUrl::Request::Intent &&
            parsed.intent == ShellIntents::kAppLaunchIntent) {
            const auto waiting = std::make_shared<LinkAnswer>(std::move(answer));
            m_linksWaiting.push_back(waiting);
            QPointer<ShellWindowController> self(this);   // a late window may outlive this controller
            m_window->backend()->whenAppsRead([self, qurl, waiting]() {
                if (!self || self->m_stopping.load(std::memory_order_acquire)) return;   // teardown() has answered
                std::erase(self->m_linksWaiting, waiting);
                self->passLink(qurl, *waiting);
            });
            return;
        }
        passLink(qurl, answer);
    }

    void passLink(const QString& qurl, const LinkAnswer& answer) {
        QString syncFailure;
        const QMetaObject::Connection failConn = QObject::connect(
            m_window->backend(), &MainUIBackend::linkFailed, this,
            [&syncFailure](const QString& reason) {
                if (syncFailure.isEmpty()) syncFailure = reason;
            });

        LinkUrlInbox::instance().post(qurl);
        QObject::disconnect(failConn);

        answer(syncFailure.isEmpty(), syncFailure.toStdString());
    }

    // Another package's launcher found this session running. Any program of the account can say so: the version is
    // plain text to the window, and there is one notice however often it is said.
    bool showOtherVersion(const std::string& version) {
        if (m_stopping.load(std::memory_order_acquire) || isQuitting() || !m_window || !m_window->backend()) return false;
        m_window->restoreWindow();
        emit m_window->backend()->otherVersionStarted(plain(version));
        return noticeShown();
    }

    bool showRenewed(const std::string& version, std::uint32_t parts, std::uint32_t leftOut) {
        if (m_stopping.load(std::memory_order_acquire) || isQuitting() || !m_window || !m_window->backend()) return false;
        emit m_window->backend()->sessionRenewed(plain(version), int(std::min(parts, 99u)), int(std::min(leftOut, 99u)));
        return noticeShown();
    }

    // Where the window does not show it, the launcher says it itself.
    bool noticeShown() const {
        const auto* overlay = m_window->findChild<QWidget*>(QStringLiteral("basecamp.overlay"));
        return overlay && overlay->isVisibleTo(m_window.get());
    }

    static QString plain(const std::string& s) { return QString::fromUtf8(s.data(), qsizetype(s.size())).simplified(); }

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
        for (const auto& answer : std::exchange(m_linksWaiting, {})) (*answer)(false, "shell stopped");

        if (QCoreApplication* app = QCoreApplication::instance()) {
            app->removeEventFilter(this);
        }
        if (m_window) {
            m_window->removeEventFilter(this);
            m_window->sheets()->stop();   // its end closes a sheet that is open, and that must not hide it
        }

        // 2. Drain all pending `consent_prompt` calls with `unavailable` and wipe secret buffers!
        if (m_consent) {
            m_consent->shutdownDrain();
        }

        // 3. Disconnect Form A/B surface factory & density handler, close S1 RouteSet, and tear
        //    down the window BEFORE waiting boundedly on off-thread ctl workers so `_MODULE_destroy`
        //    completes promptly within logosd's shutdown window.
        PluginLoader::setFormASurfaceFactory({});
        ShellHostAdapter::setFormADensityHandler({});
        if (m_intentsHost) {
            m_intentsHost->shutdown();
        }
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        if (m_formA) {
            m_formA->shutdown();
        }
#endif
        m_mountedViews.clear();
        m_claimedViews.clear();
        m_cameByItself.clear();
        m_openedByItself.clear();

        if (m_core) m_core->endAsking();
        if (m_runtime) {
            m_runtime->shutdown();
        }
        m_consent.reset();

        // 4. Hide and destroy the shell Window. Under Form B (`[G1109]`),
        //    `FormBSurfaceRegistry::teardown_embedder` takes ownership of `m_window` and deletes it
        //    immediately, or later when a nested QEventLoop is open. What the window uses lives
        //    until then (WindowEnd.h).
        const QPointer<Window> lateWindow = logos::shell::endWindow(m_window, m_formB.get());
        (void)logos::lcn::workers::waitAll(logos::shell::kWorkersWaitMs);
        logos::shell::freeIfUntaken(m_intentsHost);
        m_formB.reset();
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        m_formA.reset();
#endif
        logos::shell::freeAfterWindow(lateWindow, std::move(m_core));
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
                handleLinkUrlOnGui(u.toStdString());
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

#ifdef LOGOS_DIRECT_STATIC
    // [WS6-5, P6-C8] Direct-static startup path used by `tst_direct_static_modules` (no dlopen of
    // `main_ui.so`, no `logosd` Unix sockets; exercises `basecamp_shell`'s real S1 `RouteSet` and
    // `shell_status` / `wait_window` RPCs inside a `-d:lcnDirectStaticOnly` Runtime).
    void completeDirectStaticStartupOnGui() {
        if (m_stopping.load(std::memory_order_acquire)) return;
        if (m_runtime) {
            m_runtime->startAsyncDiscovery();
        }
        m_windowReady.store(true, std::memory_order_release);
        std::vector<std::function<void(bool)>> waiters;
        {
            std::lock_guard<std::mutex> lock(m_waitMu);
            waiters.swap(m_windowWaiters);
        }
        for (auto& w : waiters) {
            if (w) w(true);
        }
    }
#endif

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
        nodeCfg.names = m_names;
        m_core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(nodeCfg));
        m_core->setOnLateAnswer([this]() { onLateAnswer(); });
        m_core->start();
        // Before any app can be started: the person's own rules may hold one back in this run (KnownApps.h).
        m_ownRules = logos::lcn::knownAppsOf(QString::fromStdString(m_config.session_dir),
                                             QString::fromStdString(m_config.pm_state_dir), m_core->startedAtMs());
        if (m_ownRules->isKept()) {
            m_startGuard = logos::lcn::guardOf(m_ownRules, m_names);
            m_core->setStartGuard(m_startGuard);
            m_core->setWhyNotSetUp([rules = m_ownRules](const QString& module, const QString& reason) {
                return logos::lcn::whyNotSetUp(*rules, module, reason);
            });
            if (m_runtime) m_runtime->setStartGuard(m_startGuard);
        }

        // 3. Wire Form B or Linux Form A (both registered synchronously in ctor per `Q4-C1`), and start Form A's
        //    compositor & C2 `"surface"` channel host BEFORE showing window.
        if (m_useFormB && m_formB) {
            PluginLoader::setFormASurfaceFactory([this](QObject* parent) -> logos::views::IViewSurfaceHost* {
                return new FormBSurfaceHost(
                    m_formB.get(),
                    m_runtime.get(),
                    m_core.get(),
                    m_window.get(),
                    m_window->sheets(),
                    m_hostTable,
                    QString::fromStdString(m_config.session_dir),
                    m_restartedFor,
                    [this](const QString& appName, const QString& mod, const QString& inst,
                           const QString& backendMod, const QString& backendInst) {
                        recordClaimedView(appName, mod, inst, backendMod, backendInst);
                    },
                    parent);
            });
            ShellHostAdapter::setFormADensityHandler([this](const QString& density) {
                if (m_formB) m_formB->setDensity(density);
            });
        }
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        if (m_formA) {
            connect(m_formA.get(), &logos::views::FormAViewManager::viewSurfaceMounted,
                    this, &ShellWindowController::onViewSurfaceMounted);
            connect(m_formA.get(), &logos::views::FormAViewManager::viewSurfaceUnmounted,
                    this, &ShellWindowController::onViewSurfaceUnmounted);
            connect(m_formA.get(), &logos::views::FormAViewManager::viewUnresponsive,
                    this, &ShellWindowController::onViewUnresponsive);
            connect(m_formA.get(), &logos::views::FormAViewManager::viewLeftOut, this, &ShellWindowController::closeWhatIsLeftOut);
            QString formAErr;
            const auto comeBack = std::make_shared<logos::lcn::AppsComeBack>(
                logos::lcn::pathOf(QString::fromStdString(m_config.session_dir)), m_core->startedAtMs(), QDateTime::currentMSecsSinceEpoch(),
                &logos::lcn::writeWhole);
            const auto mayBeShown = [comeBack](const QString& module) {
                return logos::builtin::isBuiltIn(appIdForModule(module, {})) || comeBack->may(QDateTime::currentMSecsSinceEpoch());
            };
            if (!m_formA->start(&formAErr, mayBeShown)) {
                qCritical().noquote() << "basecamp_shell: FormAViewManager failed to start:" << formAErr;
            }
            PluginLoader::setFormASurfaceFactory([this](QObject* parent) -> logos::views::IViewSurfaceHost* {
                return new FormASurfaceHost(
                    m_formA.get(),
                    m_runtime.get(),
                    [this](const QString& appName, const QString& mod, const QString& inst,
                           const QString& backendMod, const QString& backendInst) {
                        recordClaimedView(appName, mod, inst, backendMod, backendInst);
                    },
                    parent);
            });
            ShellHostAdapter::setFormADensityHandler([this](const QString& density) {
                if (m_formA) m_formA->setDensity(density);
            });
        }
#endif

        // 3b. [B1A-R11] Wire staged `intents_module` (`instance: "intents"`) via `"shell"`'s
        //     own S1 `RouteSet` (`ShellRuntimeAdapter`) when staged beside `libbasecamp_shell`.
        const QDir libCoreDir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../lib/logos-core")));
        const QString intentsDescPath = libCoreDir.filePath(QStringLiteral("logos_intents_module.lcnbd"));
        const QString intentsRootPath = libCoreDir.filePath(QStringLiteral("logos_intents_module.root"));
        if (QFileInfo::exists(intentsDescPath) && QFileInfo::exists(intentsRootPath) && m_runtime) {
            QPointer<ShellRuntimeAdapter> rt(m_runtime.get());
            m_intentsHost = new IntentsModuleHost(
                [rt, names = m_names](const QString& method, const QVariantList& args, IntentsModuleHost::Reply reply) {
                    auto finishJson = [&reply](const QVariantMap& map) {
                        reply(QString::fromUtf8(
                            QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact)));
                    };
                    if (!rt || !rt->hasIntentsRoute()) {
                        reply(QString());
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
                    } else if (method == QLatin1String("register_handler")) {
                        params = logos::intents::registerHandlerParams(
                            args.value(0).toString(),
                            QJsonDocument::fromJson(args.value(1).toString().toUtf8()).object(), names);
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
                            args.size() > 1 ? args.at(1).toString() : QString(), asked,
                            QString::fromStdString(names.present(args.value(3).toString().toStdString())));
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
                        reply(QString());
                        return;
                    }
                    const bool asking = method == QLatin1String("shell_request")
                        || method == QLatin1String("link_request")
                        || method == QLatin1String("request_result");
                    rt->callIntentsAsync(
                        rpcMethod.toStdString(), std::move(*enc),
                        [method, rpcMethod, asking, names, reply = std::move(reply)](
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
                            if (!ok) {
                                qWarning().noquote() << "intents_module:" << rpcMethod << "got no answer:"
                                                     << QString::fromStdString(err);
                                reply(QString());
                                return;
                            }
                            if (res.contains(QStringLiteral("failure"))) {
                                const QVariantMap failure = res.value(QStringLiteral("failure")).toMap();
                                if (!asking) {
                                    qWarning().noquote() << "intents_module:" << rpcMethod << "refused:"
                                                         << failure.value(QStringLiteral("message")).toString();
                                }
                                reply(logos::intents::refusalJson(failure));
                                return;
                            }
                            if (method == QLatin1String("next_work")) {
                                QJsonObject out{{QStringLiteral("ok"), true},
                                                {QStringLiteral("items"),
                                                 logos::intents::pendingItemsJson(res.value(QStringLiteral("items")).toList(), names)}};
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
                            } else if (method == QLatin1String("register_handler")) {
                                res.insert(QStringLiteral("ok"), res.value(QStringLiteral("registered")).toBool());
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
            // Each new route asks whether the claim still holds, and claims when it does not. The window
            // does not wait for one: `wireIntentsModule()` below declares to a host that has none yet.
            m_intentsHost->setConnection([rt]() { return rt && rt->hasIntentsRoute(); },
                                         [rt]() { if (rt) rt->askIntentsRouteAgain(); });
            connect(m_runtime.get(), &ShellRuntimeAdapter::intentsRouteOpened, this, [this]() {
                if (!m_intentsHost) return;
                m_intentsHost->restarted();
                m_intentsHost->checkShellRequests();
            });
            // [G1459] Only what ships with Basecamp may ask, and only what its row in DefaultApps.h
            // says: the launcher names the built-in backends it found for this session.
            QStringList backends;
            for (const std::string& backend : m_config.built_in_backends.value_or({}))
                backends.append(QString::fromStdString(backend));
            m_intentsHost->registerHandlers(logos::defaultapps::handlersFor(backends));
            m_runtime->keepIntentsRoute(intentsDescPath, intentsRootPath);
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
        // The launcher names the built-in backends that its package has. On Windows there are none yet.
        if (m_nodeMode == "managed") {
            QStringList backends;
            for (const std::string& backend : m_config.built_in_backends.value_or({}))
                backends.append(QString::fromStdString(backend));
            hostProfile.absentApps = logos::defaultapps::absentWith(backends);
        }

        // A late window (Form B, WindowEnd.h) may outlive this controller.
        QPointer<ShellWindowController> shell(this);
        m_window = std::make_unique<Window>(
            m_core.get(),
            hostProfile,
            m_intentsHost.data(),
            /*parent=*/nullptr,
            m_hostTable,
            [shell]() { if (shell) shell->triggerQuit(); });
        m_window->installEventFilter(this);

        const int launchW = static_cast<int>(m_config.window_width.value_or(0u));
        const int launchH = static_cast<int>(m_config.window_height.value_or(0u));
        if (launchW > 0 || launchH > 0) {
            m_window->setLaunchSize(launchW, launchH);
        }

        m_window->setLinkRaiseHandler([shell]() {
            if (shell && shell->m_window) shell->m_window->restoreWindow();
        });

        // 5. Wire `ConsentPromptService` (`CONSENT-PROMPT.md` §2) parented to the real Window,
        //    and immediately populate authenticated local Runtime ID from `m_core`.
        m_consent = std::make_unique<logos::lcn::ConsentPromptService>(
            *m_window->sheets(), m_window.get(), m_hostTable, this);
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

        const auto frontChanged = [this]() {
            updateActiveView();
            updateConsentForeground();
        };
        connect(m_window->sheets(), &logos::dialogs::SheetGate::hiddenChanged, this, [this, frontChanged](bool hidden) {
            if (isQuitting() || !m_window) return;
            keepHidden(hidden, m_window->sheets()->hasTold());
            frontChanged();
        });
        connect(m_window->sheets(), &logos::dialogs::SheetGate::tell, this, [this]() {
            if (m_window && m_window->sheets()->isHidden()) keepHidden(true, true);
        });
        if (m_window->backend()) {
            connect(m_consent.get(), &logos::lcn::ConsentPromptService::waitingAppsChanged, m_window->backend(),
                    [backend = m_window->backend()](const QSet<QString>& apps) { backend->setWaitingApps(apps); });
            connect(m_window->backend(), &MainUIBackend::workspaceAppChanged, this, frontChanged);
            connect(m_window->backend(), &MainUIBackend::currentActiveSectionIndexChanged, this, frontChanged);
        }

        // 6. Start async S1 Runtime Control event subscriptions (`logos.runtime_control.*`)
        //    and keep `PackageCoordinator` Q5 app inventory synced with live Runtime changes.
        if (m_runtime) {
            connect(m_runtime.get(), &ShellRuntimeAdapter::quitFailed, this, &ShellWindowController::quitFailed);
            connect(m_runtime.get(), &ShellRuntimeAdapter::modulesUpdated,
                    this, [this]() {
                        if (!m_window || !m_window->backend() || m_stopping.load(std::memory_order_acquire)) return;
                        const auto mods = m_runtime->cachedModules();
                        QStringList names;
                        names.reserve(static_cast<int>(mods.size()));
                        for (const auto& m : mods) names << m.instance;
                        names.sort();
                        m_window->backend()->closeWhatIsGone(names);   // before the list of apps is made anew
                        if (names != m_lastKnownInstances) {
                            m_lastKnownInstances = names;
                            m_window->backend()->whenAppsRead();
                        }
                        lookAtApps();
                    });
            connect(m_window->backend(), &MainUIBackend::dependencyDataReadyChanged, this, [this]() {
                if (m_window && m_window->backend() && m_window->backend()->dependencyDataReady()) qInfo() << "basecamp_shell: the installed apps are read";
                endWhatIsLeftOut();
                openWhatCame();
            });
            m_runtime->startAsyncDiscovery();
        }

        // 7. Register window with lcn-qt-host window guard and show!
        (void)m_window->winId();
        if (m_hostTable && m_hostTable->allow_view_window && m_window->windowHandle()) {
            m_hostTable->allow_view_window(m_hostTable->host_ctx, m_window->windowHandle());
        }
        const std::filesystem::path session = logos::lcn::pathOf(QString::fromStdString(m_config.session_dir));
        if (logos::lcn::wasHidden(session)) {
            qInfo() << "basecamp_shell: the window was hidden before, and stays so";
            m_window->startHidden(logos::lcn::wasTold(session));
        } else {
            m_window->show();
            m_window->activateWindow();
        }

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

        // An app that the window before this one was restarted for. The same door as a link (ReopenApp.h).
        if (const auto app = logos::lcn::takeToReopen(logos::lcn::pathOf(QString::fromStdString(m_config.session_dir)),
                                                      QDateTime::currentMSecsSinceEpoch())) {
            *m_restartedFor = QString::fromStdString(*app);
            m_window->restoreWindow();
            handleLinkUrlOnGui(LinkUrl::forApp(QString::fromStdString(*app)).toStdString(), [](bool ok, const std::string& why) {
                if (!ok) qWarning().noquote() << "basecamp_shell: the app that the window was restarted for does not open:" << QString::fromStdString(why);
            });
        }

        // 8. After an update of Basecamp the apps' grants go over to the present built-ins (BuiltInGrants.h).
        settleBuiltIns();

        // 9. What the person's own rules do that the person may not expect.
        lookAtApps();
        tellOwnRules();
    }

    // Once a run, and not before logosd has said who it is: without its id nothing can be retired.
    void settleBuiltIns() {
        if (!m_core->hasAnswered() || std::exchange(m_settledBuiltIns, true)) return;
        m_core->settleBuiltInsOffThread(this, [this](const auto& news) { unlessItEnds([this, news] { tellAppReach(news); }); });
    }

    // logosd's first answer came after the window: all that the start above took from it.
    void onLateAnswer() { unlessItEnds([this] { takeLateAnswer(); }); }
    void takeLateAnswer() {
        if (m_ownRules) m_ownRules->setRunSince(static_cast<std::int64_t>(m_core->startedAtMs()));
        if (m_consent) m_consent->setLocalRuntimeId(m_core->runtimeInstanceId().toStdString());
        if (!m_window || !m_window->backend()) return;   // not started yet: the rest comes with the start
        m_window->backend()->refreshNodeStatus();
        m_window->backend()->whenAppsRead();
        settleBuiltIns();
        lookAtApps();
        tellOwnRules();
        qInfo() << "basecamp_shell: the window has taken logosd's first answer";
    }

    void tellOwnRules() {
        if (!m_ownRules || !m_window || !m_window->backend()) return;
        const QString session = QString::fromStdString(m_config.session_dir);
        m_window->backend()->setOwnRules(logos::lcn::ownRulesNow(*m_ownRules, session));
        QSettings told(QDir(QString::fromStdString(m_config.user_dir)).filePath(QStringLiteral("own-rules.ini")), QSettings::IniFormat);
        const QVariantMap news = logos::lcn::ownRulesNews(*m_ownRules, session, told);
        if (!news.isEmpty()) emit m_window->backend()->ownRulesTold(news);
    }

    void tellGrown(const logos::ownrules::KnownApps::Grown& grown) {
        if (!m_window || !m_window->backend()) return;
        const QString session = QString::fromStdString(m_config.session_dir);
        m_window->backend()->setOwnRules(logos::lcn::ownRulesNow(*m_ownRules, session, grown.now));
        if (!grown.news.empty()) emit m_window->backend()->ownRulesTold(logos::lcn::ownRulesGrown(grown.news, session));
    }

    // Keeps the list of the apps that the launcher reads. And logosd can run an app that the shell would hold back: it is
    // not stopped, since the person may have started it by hand, but it is said.
    void lookAtApps() {
        if (!m_ownRules || !m_ownRules->isKept() || !m_runtime) return;
        if (m_looksAtApps) {
            m_lookAgain = true;
            return;
        }
        m_looksAtApps = true;
        struct Running { QString instance, module; };
        auto running = std::make_shared<std::vector<Running>>();
        for (const auto& m : m_runtime->cachedModules())
            if (m.running) running->push_back({m.instance, m.module});
        auto grown = std::make_shared<logos::ownrules::KnownApps::Grown>();
        logos::lcn::runOffThread(
            this,
            [rules = m_ownRules, guard = m_startGuard, running, grown](QString*) {
                *grown = rules->look();
                std::erase_if(*running, [&guard](const Running& r) { return !guard(r.instance, r.module, {}, {}); });
                return true;
            },
            [this, running, grown](bool, const QString&) {
                m_looksAtApps = false;
                unlessItEnds([this, running, grown, beforeTheQuit = isQuitting()] {
                    tellGrown(*grown);   // look() gives its news once
                    if (!beforeTheQuit)
                        for (const Running& r : *running) askWhichRuns(r.instance, r.module);
                    if (std::exchange(m_lookAgain, false)) lookAtApps();
                });
            });
    }

    // By its module alone nobody can say which version runs: the former one, which the rule covers, may still do.
    void askWhichRuns(const QString& instance, const QString& module) {
        QPointer<ShellWindowController> self(this);
        m_runtime->getExecutionSummaryPackageAsync(
            instance, [self, instance, module](bool ok, const QString& package, const QString& version, const QString&) {
                if (!self || !ok || package.isEmpty()) return;
                QMetaObject::invokeMethod(self, [self, instance, module, package, version]() {
                    if (!self || self->m_stopping.load(std::memory_order_acquire) || self->isQuitting() || !self->m_window || !self->m_window->backend())
                        return;
                    const auto held = self->m_startGuard(instance, module, package, version);
                    if (!held || self->m_toldUncovered.contains(held->app)) return;
                    self->m_toldUncovered.insert(held->app);
                    qWarning().noquote() << "own rules:" << held->app << version << "runs, but no rule of this start covers it";
                    emit self->m_window->backend()->appRunsUncovered(held->app);
                }, Qt::QueuedConnection);
            });
    }

    // What an app can no longer ask is said once for each new instance of the built-in: the app keeps its former grant,
    // so that every start finds it again.
    void tellAppReach(const std::vector<logos::lcn::GrantNews>& news) {
        if (!m_window || !m_window->backend()) return;
        using What = logos::lcn::GrantNews::What;
        QSettings store(QDir(QString::fromStdString(m_config.user_dir)).filePath(QStringLiteral("built-in-parts.ini")),
                        QSettings::IniFormat);
        const QString key = QStringLiteral("grants/told");
        const QStringList before = store.value(key).toStringList();
        QStringList told;
        QVariantList lines;
        for (const auto& n : news) {
            const QString target = QString::fromStdString(n.target);
            if (n.what == What::Gone) {
                told << QString::fromStdString(m_names.present(n.kind)) + QLatin1Char(' ') + target;
                if (before.contains(told.last())) continue;
            }
            const auto rec = m_runtime ? m_runtime->findByInstance(target) : std::nullopt;
            lines << QVariantMap{{QStringLiteral("app"), rec ? canonicalAppId(rec->module, target, rec->packageName) : target},
                                 {QStringLiteral("kind"), QString::fromStdString(n.kind)},
                                 {QStringLiteral("gone"), n.what == What::Gone}};
        }
        if (told != before) {
            if (told.isEmpty()) store.remove(key);
            else store.setValue(key, told);
        }
        if (!lines.isEmpty()) emit m_window->backend()->appReachChanged(lines);
    }

    void recordClaimedView(const QString& appName,
                           const QString& viewMod,
                           const QString& viewInst,
                           const QString& backendMod,
                           const QString& backendInst) {
        const QString key = viewMod + QLatin1Char('/') + viewInst;
        m_claimedViews.insert(key);
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        if (m_formA) m_formA->isAskedFor(viewMod, viewInst);
#endif
        if (!appName.isEmpty()) {
            if (const auto it = m_mountedViews.find(key); it != m_mountedViews.end()) it->second.appId = appName;
            if (!viewMod.isEmpty()) m_moduleAppIds[viewMod] = appName;
            if (!viewInst.isEmpty()) m_instanceAppIds[viewInst] = appName;
            if (!backendMod.isEmpty()) m_moduleAppIds[backendMod] = appName;
            if (!backendInst.isEmpty()) m_instanceAppIds[backendInst] = appName;
        }
    }

    QString canonicalAppId(const QString& moduleName,
                           const QString& instanceId,
                           const QString& packageName) const {
        if (!instanceId.isEmpty()) {
            if (auto it = m_instanceAppIds.find(instanceId); it != m_instanceAppIds.end()) {
                return it->second;
            }
        }
        if (!moduleName.isEmpty()) {
            if (auto it = m_moduleAppIds.find(moduleName); it != m_moduleAppIds.end()) {
                return it->second;
            }
        }
        return appIdForModule(moduleName, packageName);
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
        app.appId = canonicalAppId(rec->module, rec->instance, rec->packageName);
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
        mv.appId = canonicalAppId(moduleName, instanceId, pkgName);
        mv.widget = widget;
        m_mountedViews.emplace(key, mv);

        updateActiveView();
        // Nobody has asked for it in this window. The managers' pages take their views as they come; whose any other view is, the installed
        // apps' records say. The Runtime's list of modules does not.
        if (!m_claimedViews.contains(key) && m_window && m_window->backend()) {
            if (logos::builtin::isBuiltIn(appIdForModule(moduleName, {}))) {
                emit m_window->backend()->pluginWindowRequested(widget, mv.appId, true);
            } else {
                m_cameByItself.insert(key, {});
                openWhatCame();
                if (m_runtime) m_runtime->refreshModulesAsync([self = QPointer<ShellWindowController>(this)](bool) {
                    if (!self) return;
                    for (Came& came : self->m_cameByItself)
                        if (!came.ran) came.ran = self->whatRuns();
                    self->openWhatCame();
                });
            }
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
        m_cameByItself.remove(key);
        // Somebody has stopped it, or uninstalls the app: its opening does not start it again.
        if (const QString app = m_openedByItself.take(key); !app.isEmpty() && m_window && m_window->backend()) m_window->backend()->whatCameIsGone(app);
        m_mountedViews.erase(it);
        updateActiveView();
        updateConsentForeground();
    }

    // A view that came by itself ran on when the window crashed, or logosd or somebody else has started it. Its app is opened by the same door as
    // by a click, whenever the view comes, once the installed apps are read [G1517]. A view that no installed app has gets a tab of its own.
    void openWhatCame() {
        MainUIBackend* backend = m_window ? m_window->backend() : nullptr;
        if (!backend || m_cameByItself.isEmpty()) return;
        if (!backend->dependencyDataReady()) {
            qInfo().noquote() << "basecamp_shell: until the installed apps are read, these views wait:" << m_cameByItself.keys().join(QLatin1Char(' '));
            return;
        }
        QHash<QString, CameByItself> apps;
        std::vector<MountedView> asTheyAre;
        QStringList unknown;
        for (const auto& [key, view] : m_mountedViews) {
            const auto came = m_cameByItself.find(key);
            if (came == m_cameByItself.end() || !came->ran) continue;
            const QString app = backend->appOfView(view.moduleName);
            const QString shown = backend->viewInstanceOf(app);
            if (app.isEmpty() && !came->appsRead) {   // it may have been installed just now
                unknown << key;
                continue;
            }
            const QSet<QString> ran = *came->ran;
            m_cameByItself.erase(came);
            if (m_claimedViews.contains(key) || shown == view.instanceId) continue;   // the app's own surface takes it
            if (app.isEmpty() || !shown.isEmpty() || !isTheLastOf(view.moduleName, view.instanceId)) asTheyAre.push_back(view);
            else {
                m_openedByItself.insert(key, app);
                apps.insert(app, {view.instanceId, ran});
            }
        }
        for (auto it = apps.cbegin(); it != apps.cend(); ++it) backend->openWhatCame(it.key(), it.value());
        for (const MountedView& view : asTheyAre) {
            qWarning().noquote() << "basecamp_shell: no installed app is opened with the view" << view.moduleName << view.instanceId;
            if (view.widget) emit backend->pluginWindowRequested(view.widget, view.appId, true);
        }
        if (unknown.isEmpty()) return;
        backend->whenAppsRead([self = QPointer<ShellWindowController>(this), unknown] {
            if (!self) return;
            for (const QString& key : unknown)
                if (const auto it = self->m_cameByItself.find(key); it != self->m_cameByItself.end()) it->appsRead = true;
            self->openWhatCame();
        });
    }

    // The modules and instances that run, or that somebody wants to run.
    QSet<QString> whatRuns() const {
        QSet<QString> names;
        for (const auto& r : m_runtime ? m_runtime->cachedModules() : std::vector<ShellModuleRecord>())
            if (r.running || r.intentRevision) names << r.module << r.instance;
        return names;
    }

    // An app is opened with the last instance of its view module. Somebody may have made more of them by command.
    bool isTheLastOf(const QString& module, const QString& instance) const {
        bool isThere = false, isLast = true;
        for (const auto& r : m_runtime ? m_runtime->cachedModules() : std::vector<ShellModuleRecord>()) {
            if (r.instance == instance) isThere = true;
            else if (isThere && r.module == module) isLast = false;
        }
        return isLast;
    }

    // An app that came back to a window that soon ended too (AppsComeBack.h). It is closed, as by the person.
    void closeWhatIsLeftOut(const QString& moduleName, const QString& instanceId) {
        if (m_runtime) m_runtime->stopModuleAsync(instanceId, {}, std::nullopt, moduleName);
        m_leftOut << moduleName;
        endWhatIsLeftOut();
        if (!m_window || !m_window->backend() || std::exchange(m_toldOfLeftOut, true)) return;
        emit m_window->backend()->startupNoticeRequested(
            QStringLiteral("Logos Basecamp — Apps Not Reopened"), QStringLiteral("Your open apps were closed"),
            QStringLiteral("This window stopped twice in a short time, so your apps were not opened again. To open one, click it in the sidebar."));
    }

    // Which app has the view, and what else came with it, is known once the installed apps are read [G1547].
    void endWhatIsLeftOut() {
        MainUIBackend* backend = m_window ? m_window->backend() : nullptr;
        if (!backend || !backend->dependencyDataReady()) return;
        for (const QString& view : std::exchange(m_leftOut, {})) backend->leftOut(view);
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

    // Whether its view runs or not, and whichever was mounted last.
    QString appInFront() const {
        const MainUIBackend* backend = m_window ? m_window->backend() : nullptr;
        return backend ? logos::appInFront(backend->currentActiveSectionIndex(), backend->workspaceApp()) : QString();
    }

    // The view that the person looks at, a section's page or the workspace's front tab, has `Host.active` and may open a file
    // dialog. No other does: not one that is mounted behind it, and not one that was left, for another section too. And none while the
    // window is hidden, which also ends a file dialog that is just coming: it would stand alone on the screen.
    void updateActiveView() {
        const QString app = m_window && m_window->sheets()->isHidden() ? QString() : appInFront();
        const MountedView* view = nullptr;
        for (const auto& kv : m_mountedViews) {
            if (!app.isEmpty() && kv.second.appId == app) {
                view = &kv.second;
                break;
            }
        }
        // Refused, as for a view that is just going: then nobody has it, and not the one before.
        if (m_formB && !(view && m_formB->setActiveView(view->moduleName, view->instanceId))) m_formB->clearActiveView();
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        if (m_formA) {
            if (view) m_formA->setActiveView(view->moduleName, view->instanceId);
            else m_formA->clearActiveView();
        }
#endif
    }

    void updateConsentForeground() {
        if (!m_consent) return;
        const bool isOffscreen = (QGuiApplication::platformName() == QLatin1String("offscreen"));
        const bool winActive = m_window && m_window->isVisible() &&
                               (m_window->isActiveWindow() || isOffscreen);
        m_consent->setForegroundState(appInFront(), winActive);
    }

    ::basecamp_shell_config::Config m_config;
    logos::builtin::InstanceNames m_names;
    std::shared_ptr<logos::ownrules::KnownApps> m_ownRules;
    logos::lcn::StartGuard m_startGuard;   // only with rules that this session keeps
    bool m_looksAtApps = false, m_lookAgain = false;
    bool m_settledBuiltIns = false;
    QSet<QString> m_toldUncovered;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    const lcn_form_b_host_v1_t* m_formBHost = nullptr;
    bool m_useFormB = false;
    std::string m_nodeMode;

    std::atomic<bool> m_windowReady{false};
    std::atomic<bool> m_quitting{false};
    std::atomic<bool> m_stopping{false};
    std::mutex m_waitMu;
    std::vector<std::function<void(bool)>> m_windowWaiters;
    std::vector<std::shared_ptr<LinkAnswer>> m_linksWaiting;   // GUI thread; for the list of the installed apps

    std::unique_ptr<ShellRuntimeAdapter> m_runtime;
    std::unique_ptr<logos::lcn::LcnCoreRuntime> m_core;
    QPointer<IntentsModuleHost> m_intentsHost;  // the window's backend owns it once there is a window
    std::unique_ptr<Window> m_window;
    std::unique_ptr<logos::lcn::ConsentPromptService> m_consent;
    std::unique_ptr<logos::views::FormBViewManager> m_formB;
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
    std::unique_ptr<logos::views::FormAViewManager> m_formA;
#endif

    std::map<QString, MountedView> m_mountedViews;
    std::shared_ptr<QString> m_restartedFor = std::make_shared<QString>();
    std::map<QString, QString> m_moduleAppIds;
    std::map<QString, QString> m_instanceAppIds;
    QSet<QString> m_claimedViews;
    struct Came {
        std::optional<QSet<QString>> ran;   // whatRuns() right after it came
        bool appsRead = false;              // the list of apps was read for it
    };
    QMap<QString, Came> m_cameByItself;   // mounted, and not in a tab yet
    QHash<QString, QString> m_openedByItself;   // and then the app that is opened with it
    QStringList m_leftOut;   // the views' modules
    bool m_toldOfLeftOut = false;
    QStringList m_lastKnownInstances;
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
    if (!m_controller || m_controller->isQuitting()) {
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
            ctrl->handleLinkUrlOnGui(url, [finish](bool ok, const std::string& why) { finish({ok, why}); });
        },
        Qt::QueuedConnection);

    auto [accepted, reason] = co_await *cell;
    out.accepted = accepted;
    if (!reason.empty()) out.reason = std::move(reason);
    co_return out;
}

logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Other_version_started_response>>
BasecampShellModule::other_version_started(logos::sdk::Invocation /*inv*/,
                                           ::basecamp_shell_link::Other_version_started_request req) {
    std::function<bool(ShellWindowController&)> show =
        [version = std::move(req.version)](ShellWindowController& c) { return c.showOtherVersion(version); };
    ::basecamp_shell_link::Other_version_started_response out;
    out.shown = co_await inWindow(std::move(show));
    co_return out;
}

logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Session_renewed_response>>
BasecampShellModule::session_renewed(logos::sdk::Invocation /*inv*/, ::basecamp_shell_link::Session_renewed_request req) {
    std::function<bool(ShellWindowController&)> show = [req = std::move(req)](ShellWindowController& c) {
        return c.showRenewed(req.version, req.parts, req.left_out.value_or(0u));
    };
    ::basecamp_shell_link::Session_renewed_response out;
    out.shown = co_await inWindow(std::move(show));
    co_return out;
}

// Runs `show` in the window's thread. False where there is no window any more.
logos::sdk::Task<bool> BasecampShellModule::inWindow(std::function<bool(ShellWindowController&)> show) {
    logos::sdk::Executor* ex = m_controller && m_services.core_ptr()
        ? m_services.core_ptr()->resume_executor_ensure_started()
        : nullptr;
    if (!ex) co_return false;
    auto cell = std::make_shared<logos::sdk::CompletionCell<bool>>(*ex);
    QMetaObject::invokeMethod(
        m_controller.get(),
        [ctrl = QPointer<ShellWindowController>(m_controller.get()), cell, show = std::move(show)]() {
            cell->complete(ctrl && show(*ctrl));
        },
        Qt::QueuedConnection);
    co_return co_await *cell;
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

    // Extract authenticated caller identity (`SPEC INTERFACE §2.6`, `CONSENT-PROMPT.md` §2.1).
    // `basecamp_shell` sets `accepts_admission_reference == false` in its generated descriptor,
    // so the Runtime and SDK already reject Open Admission callers; enforce defense-in-depth here.
    auto callerRes = inv.caller();
    if (!callerRes) {
        co_return makeFailure(::consent_prompt::Failure_Code::Not_local, "caller identity unavailable");
    }
    if (callerRes->kind == logos::sdk::CallerKind::Admission) {
        co_return makeFailure(::consent_prompt::Failure_Code::Not_local,
                              "admission callers are not permitted for consent_prompt");
    }

    logos::lcn::ConsentCallerIdentity caller;
    caller.runtimeId = callerRes->runtime_instance;
    caller.isSystemService = (callerRes->kind == logos::sdk::CallerKind::SystemService);
    caller.isAdmission = (callerRes->kind == logos::sdk::CallerKind::Admission);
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
    // [Q2-C1, G1261, P6-C3] Fail closed unless hosted inside `lcn-qt-host` with valid single-image table!
#if defined(_WIN32)
    using TrustedHostFn = const lcn_trusted_qt_host_v1_t* (*)();
    FARPROC trustedSym = ::GetProcAddress(::GetModuleHandleW(nullptr), "lcn_trusted_qt_host_v1");
    const lcn_trusted_qt_host_v1_t* hostTable =
        trustedSym ? reinterpret_cast<TrustedHostFn>(trustedSym)() : nullptr;
#else
    const lcn_trusted_qt_host_v1_t* hostTable = lcn_trusted_qt_host_v1();
#endif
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
