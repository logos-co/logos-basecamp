#include "LinkInstallWiring.h"

#include "LinkInstallFlow.h"
#include "LinkInstallHost.h"

#include "FrameService.h"
#include "PackageCoordinator.h"
#include "ShellSections.h"
#include "UIPluginManager.h"
#include "intents/IntentsModuleHost.h"

#include <QPointer>

LinkInstallFlow* makeLinkInstallFlow(PackageCoordinator* packages, UIPluginManager* apps, FrameService* frame,
                                     IntentsModuleHost* intents, QObject* parent)
{
    LinkInstallHost::Needs needs;
    needs.whenCatalogLoaded = [packages](std::function<void()> then) { packages->whenCatalogLoaded(std::move(then)); };
    needs.repositories = [packages]() { return packages->repositories(); };
    needs.installedVersion = [packages](const QString& name) { return packages->installedVersionOf(name); };
    needs.installedIcon = [apps](const QString& name) { return apps->pluginIconUrl(name); };
    needs.judge = [packages](const QVariantMap& plans, std::function<void(const QVariantMap&)> done) {
        packages->judgeLinkApps(plans, std::move(done));
    };
    needs.addRepository = [packages](const QString& url) { packages->addRepository(url); };
    needs.enableRepository = [packages](const QString& url) { packages->setRepositoryEnabled(url, true); };
    needs.catalogLists = [packages](const QString& url, const QString& name) { return packages->catalogLists(url, name); };
    needs.refreshCatalogs = [packages]() { packages->refreshCatalogs(); };
    needs.approve = [packages](const QString& url, const QVariantMap& shown) { packages->approveLinkInstalls(url, shown); };
    needs.revoke = [packages](const QString& url) { packages->revokeLinkApproval(url); };
    // Basecamp's own request, not a link's (asLink false): the person
    // confirmed in Basecamp's dialog, and App Manager takes a batch only from
    // Basecamp. The deep-link invariant (a link submits under its own name)
    // holds for the link itself; see docs/app-to-app-intents.md.
    needs.request = [host = QPointer<IntentsModuleHost>(intents)](const QString& intent, const QVariantMap& params,
                                                                  std::function<void(const QVariantMap&)> done) {
        if (!host) {
            done({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("unavailable")}});
            return;
        }
        host->shellRequest(intent, params, /*asLink=*/false, std::move(done));
    };
    needs.showApps = [frame]() { frame->goTo(ShellSection::AppManager); };
    needs.openApp = [packages](const QString& name) { packages->openApp(name, {}, true); };

    auto* host = new LinkInstallHost(std::move(needs));
    auto* flow = new LinkInstallFlow(host->host(), parent);
    host->setParent(flow);
    QObject::connect(packages, &PackageCoordinator::repositoryOperationCompleted,
                     host, &LinkInstallHost::repositoryOperationCompleted);
    // What Basecamp sees of the installs, for the dialog's progress.
    QObject::connect(packages, &PackageCoordinator::packageDownloadProgress, flow, &LinkInstallFlow::packageProgress);
    QObject::connect(packages, &PackageCoordinator::installedPackagesRead, flow, [flow]() { flow->installedChanged(); });
    QObject::connect(apps, &UIPluginManager::uiModulesChanged, flow, &LinkInstallFlow::installedChanged);
    return flow;
}
