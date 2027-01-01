#include "UninstallOrder.h"

#include "WorkerThreads.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QThread>

namespace logos::lcn {

namespace {

void firstError(QString* out, const QString& text) {
    if (out && out->isEmpty()) *out = text;
}

QString orUnknown(const QString& why) {
    return why.isEmpty() ? QStringLiteral("no reason given") : why;
}

}  // namespace

void runOffThread(QObject* context, std::function<bool(QString*)> work,
                  std::function<void(bool, const QString&)> done, WorkExecutor executor) {
    // A thread of its own, which the shell waits for at quit (WorkerThreads.h).
    if (!executor) executor = [](std::function<void()> job) { workers::start(std::move(job)); };
    QPointer<QObject> ctx(context);
    executor([ctx, work = std::move(work), done = std::move(done)]() {
        QString error;
        const bool ok = work ? work(&error) : false;
        // To the application: whether `context` is still there can only be asked on its own thread.
        if (QCoreApplication* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app, [ctx, done, ok, error]() {
                    if (ctx && done) done(ok, error);
                },
                Qt::QueuedConnection);
    });
}

bool isStoppedState(const QString& state) {
    return state == QLatin1String("unloaded") || state == QLatin1String("error");
}

std::optional<std::vector<UninstallInstance>> instancesToStop(const std::optional<std::vector<InstanceRow>>& rows,
                                                              const QString& pairedBackend, const QString& package,
                                                              const QString& version) {
    if (!rows) return std::nullopt;
    std::vector<UninstallInstance> instances;
    auto moduleOf = [&rows](const QString& instance) {
        for (const InstanceRow& r : *rows)
            if (r.instance == instance) return r.module;
        return QString();
    };
    auto add = [&instances](const QString& instance, const QString& module) {
        for (const auto& i : instances)
            if (i.instance == instance) return;
        instances.push_back({instance, module});
    };
    if (!pairedBackend.isEmpty()) add(pairedBackend, moduleOf(pairedBackend));
    for (const InstanceRow& r : *rows)
        if (r.packageName == package && (version.isEmpty() || r.packageVersion == version)) add(r.instance, r.module);
    return instances;
}

bool runUninstall(const std::vector<UninstallInstance>& instances, const QString& package, const QString& version,
                  const UninstallOps& ops, QString* errorOut) {
    if (!package.isEmpty() && ops.removePackage && version.isEmpty()) {   // step 3 would be refused, after the instances are gone
        firstError(errorOut, QStringLiteral("the installed version of %1 is not known. Nothing was removed.").arg(package));
        return false;
    }
    auto wait = [&ops](int ms) {
        if (ops.wait) ops.wait(ms);
    };

    // The grants lcn_call issued, read while the instances still exist.
    std::vector<QStringList> cliGrants;
    for (const UninstallInstance& i : instances)
        cliGrants.push_back(ops.cliGrants ? ops.cliGrants(i.instance) : QStringList());

    // 1. Every instance stopped, and seen stopped or gone, before anything else changes.
    for (const UninstallInstance& i : instances)
        if (ops.stop) ops.stop(i);
    for (const UninstallInstance& i : instances) {
        QString last;
        for (int waited = 0;; waited += kStopPollMs) {
            QString why;
            const std::optional<QString> state = ops.stateOf ? ops.stateOf(i, &why) : std::optional<QString>();
            if (!state) {
                firstError(errorOut, QStringLiteral("whether %1 stopped could not be read: %2. Nothing was removed.")
                                         .arg(i.instance, orUnknown(why)));
                return false;
            }
            if (state->isEmpty() || isStoppedState(*state)) break;
            last = *state;
            if (waited >= kStopWaitMs) {
                firstError(errorOut, QStringLiteral("%1 did not stop (it is %2). Nothing was removed.")
                                         .arg(i.instance, last));
                return false;
            }
            wait(kStopPollMs);
        }
    }

    // 2. Per instance: automatic grants, the pin (once per module), the retirement, lcn_call's grants.
    bool allOk = true;
    QSet<QString> cleared;
    // A revoke-auto-grants that fails ends the uninstall (Fable's smaller point on 8d64782): for a UI
    // app it also removes the view pair, so going on would remove the package with its grants or pair
    // still in place, and answer "not uninstalled" for a package that is gone.
    // One instance's teardown ends before the next one's starts (Fable's smaller point on f6fe657):
    // a step that fails for a later instance leaves the earlier ones retired, and says so. The
    // instance list is read again on the next uninstall, so it finishes the rest.
    QStringList retiredSoFar;
    const auto notRemoved = [&retiredSoFar, &ops]() {
        if (!ops.removePackage) return QString();   // nobody wanted it to go
        if (retiredSoFar.isEmpty()) return QStringLiteral(" The package was not removed.");
        return QStringLiteral(" The package was not removed; %1 already retired. Uninstalling it again finishes the rest.")
            .arg(retiredSoFar.join(QStringLiteral(", ")));
    };
    if (instances.empty() && !package.isEmpty() && ops.revokeAutoGrants) {
        QString why;
        if (!ops.revokeAutoGrants(QString(), package, &why)) {
            firstError(errorOut, QStringLiteral("the automatic grants of %1 could not be revoked: %2.%3")
                                     .arg(package, orUnknown(why), notRemoved()));
            return false;
        }
    }
    for (std::size_t n = 0; n < instances.size(); ++n) {
        const UninstallInstance& i = instances[n];
        // [B1-C6] Strict LIFO: remove D2 group membership FIRST (before clear-module-install),
        // then clear D1 module install bindings BEFORE revoking grants / clearing pins / retiring!
        if (!i.module.isEmpty() && ops.removeGroupMember) {
            QString why;
            if (!ops.removeGroupMember(i.module, &why)) {
                firstError(errorOut, QStringLiteral("the host-group entry of %1 could not be removed: %2.%3")
                                         .arg(i.module, orUnknown(why), notRemoved()));
                return false;
            }
        }
        if (!i.module.isEmpty() && ops.clearModuleInstall) {
            QString why;
            if (!ops.clearModuleInstall(i.module, i.instance, &why)) {
                firstError(errorOut, QStringLiteral("the install configuration of %1 could not be cleared: %2.%3")
                                         .arg(i.module, orUnknown(why), notRemoved()));
                return false;
            }
        }
        if (ops.revokeAutoGrants) {
            QString why;
            if (!ops.revokeAutoGrants(i.instance, package, &why)) {
                firstError(errorOut, QStringLiteral("the automatic grants of %1 could not be revoked: %2.%3")
                                         .arg(i.instance, orUnknown(why), notRemoved()));
                return false;
            }
        }
        if (!i.module.isEmpty() && !cleared.contains(i.module)) {
            QString why;
            if (ops.clearPin && !ops.clearPin(i.module, &why)) {
                firstError(errorOut, QStringLiteral("the pin of %1 could not be cleared: %2.%3")
                                         .arg(i.module, orUnknown(why), notRemoved()));
                return false;
            }
            cleared.insert(i.module);
        }
        if (ops.retire) {
            QString why;
            bool retired = false;
            for (int t = 0; t < ops.retireTries && !retired; ++t) {
                if (t > 0) wait(kRetireRetryMs);
                why.clear();
                retired = ops.retire(i.instance, &why);
            }
            if (!retired) {
                firstError(errorOut, QStringLiteral("%1 could not be retired: %2.%3")
                                         .arg(i.instance, orUnknown(why), notRemoved()));
                return false;
            }
            retiredSoFar << i.instance;
        }
        for (const QString& grant : cliGrants[n]) {
            QString why;
            if (ops.revokeGrant && !ops.revokeGrant(grant, &why)) {
                firstError(errorOut, orUnknown(why));
                allOk = false;
            }
        }
    }

    // 3. The package, once.
    if (!package.isEmpty() && ops.removePackage) {
        QString why;
        if (!ops.removePackage(package, version, &why)) {
            firstError(errorOut, orUnknown(why));
            allOk = false;
        }
    }
    return allOk;
}

}  // namespace logos::lcn
