#pragma once
// A package's uninstall, in Fable's order (basecamp-builtin-backends.md, the upgrade order, which
// uninstall shares; G975 for logosd's part), with each step's answer respected (Fable's F6 on
// 70b4d0a):
//
//   1. Every instance of the package is asked to stop; then each one's state is read until it is
//      stopped (`unloaded` or `error`) or gone. A stop is accepted at `stopping` and completes later
//      (RUNTIME l.3551-3556), so the state is what counts, not the stop's answer. One that is still
//      running at the deadline, or whose state cannot be read, ends the uninstall: nothing of the
//      app runs while its grants, its pin and its package go.
//   2. Per instance: logosd's revoke-auto-grants (for a UI app it removes the app's view pair), the
//      pin cleared (once per module), the instance retired, then the grants lcn_call issued to it
//      revoked. A pin that cannot be cleared, or an instance that cannot be retired, ends the
//      uninstall: an instance left unretired with its package removed would make every later install of
//      it look "running already".
//   3. The package removed, once, after every instance is done.
//
// A package whose version is not known cannot be removed, so nothing of the order begins then (G1507).
//
// Pure: the Runtime, logosd and the Package Manager are UninstallOps; LcnCoreRuntime wires them.
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace logos::lcn {

struct UninstallInstance {
    QString instance;
    QString module;   // empty when the Runtime's record did not say
};

// One row of the Runtime's module list, as the uninstall reads it.
struct InstanceRow {
    QString instance;
    QString module;
    QString packageName;
    QString packageVersion;
};

// The instances a package's uninstall stops (A2 on 8d64782): a UI app's paired backend
// (`pairedBackend`, empty when there is none) and every row that names the package, at `version` when
// one is given. `rows` is the list read whole just now; nullopt when it could not be read, and then
// so is the answer: the uninstall ends, and never picks its instances from an older list.
std::optional<std::vector<UninstallInstance>> instancesToStop(const std::optional<std::vector<InstanceRow>>& rows,
                                                              const QString& pairedBackend, const QString& package,
                                                              const QString& version);

struct UninstallOps {
    // Asks the Runtime to stop the instance. Its answer is not the end: the state read after it is.
    std::function<void(const UninstallInstance&)> stop;
    // The instance's lifecycle state now (RUNTIME `state`: unloaded, loaded, ready, stopping,
    // error); empty when the Runtime no longer lists it; nullopt, with `err`, when it cannot be read.
    std::function<std::optional<QString>(const UninstallInstance&, QString* err)> stateOf;
    // [B1-C6] Strict LIFO teardown hooks for D2 group membership (B1-B) and D1 module install config:
    //   1. stop & wait for stopped
    //   2. removeGroupMember (Stage B1-B macOS, BEFORE clearModuleInstall!)
    //   3. clearModuleInstall (D1 clear-module-install BEFORE clearPin / retire / removePackage!)
    std::function<bool(const QString& module, QString* err)> removeGroupMember;
    std::function<bool(const QString& module, const QString& instance, QString* err)> clearModuleInstall;
    // logosd's revoke-auto-grants for the instance (empty when there is none) and the package.
    std::function<bool(const QString& instance, const QString& package, QString* err)> revokeAutoGrants;
    std::function<bool(const QString& module, QString* err)> clearPin;
    std::function<bool(const QString& instance, QString* err)> retire;
    int retireTries = 8;   // the Runtime answers NOT_READY while the realization's cleanup runs
    // The grants lcn_call issued to the instance ([O2/G728]), read before anything is changed.
    std::function<QStringList(const QString& instance)> cliGrants;
    std::function<bool(const QString& grantId, QString* err)> revokeGrant;
    std::function<bool(const QString& package, const QString& version, QString* err)> removePackage;
    // Waits between reads of the state, and between tries of a retirement.
    std::function<void(int ms)> wait;
};

// How long an instance has to reach a stopped state, how often it is read meanwhile, and the pause between two tries of a retirement.
inline constexpr int kStopWaitMs = 30000;
inline constexpr int kStopPollMs = 250;
inline constexpr int kRetireRetryMs = 500;

// True when the lifecycle state counts as stopped for the uninstall.
bool isStoppedState(const QString& state);

// Runs the uninstall of `package@version` with its `instances` (none: its automatic grants revoked
// and the package removed). False, with the first reason in `errorOut`, when a step failed; a step
// that ends the uninstall leaves everything after it undone, the package included, and the reason says so where the package was to go.
bool runUninstall(const std::vector<UninstallInstance>& instances, const QString& package, const QString& version,
                  const UninstallOps& ops, QString* errorOut);

// Runs `work` away from the GUI thread (by default a thread of WorkerThreads.h, which the shell waits
// for at quit; tests may run it elsewhere),
// then `done(ok, error)` on the application's thread, where `context` lives, and not at all once `context` is gone. An uninstall
// waits on the Runtime and on lcn_call for up to minutes; on the GUI thread the window froze and a
// cancel could not be heard meanwhile (Fable's smaller point on 70b4d0a).
using WorkExecutor = std::function<void(std::function<void()> work)>;
void runOffThread(QObject* context, std::function<bool(QString* error)> work,
                  std::function<void(bool ok, const QString& error)> done, WorkExecutor executor = {});

}  // namespace logos::lcn
