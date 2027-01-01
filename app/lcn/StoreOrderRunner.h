#pragma once

// Runs StoreOrder.h's steps for the shell, off the GUI thread: the inspection a
// `basecamp.confirm_install` sheet is shown for, and, once the person approves that sheet, the
// store step for exactly what was inspected. A request that is denied, withdrawn or expires before
// it is approved is forgotten and changes nothing.

#include "StoreOrder.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

namespace logos::lcn {

class StoreOrderRunner {
public:
    using Inspect = std::function<std::optional<PackageInspection>(
        const QString& package, const QString& version, const std::optional<PackageSource>& source,
        QString* errorOut)>;
    using Install = std::function<InstallOutcome(const InstallPlan& plan,
                                                 const std::function<void(InstallStep)>& progress)>;
    // Runs `work` away from the GUI thread (by default a thread of WorkerThreads.h, which the shell
    // waits for at quit; tests run it in place).
    using Executor = std::function<void(std::function<void()> work)>;

    // Answers come back on `context`'s thread, and not at all once it is gone.
    StoreOrderRunner(QObject* context, Inspect inspect, Install install, Executor executor = {});

    // Told each step as it starts, on `context`'s thread.
    void setStepObserver(std::function<void(const QString& id, const QString& package, InstallStep)> observer) {
        m_observer = std::move(observer);
    }

    // Before the sheet: what `package@version` (from `source` when given) is now. `done(ok, error)`
    // once it is known; not at all if forget(id) came first. The install uses the same source.
    // `inspect`, where it is given, looks at it in place of the runner's own.
    void prepare(const QString& id, const QString& package, const QString& version,
                 const std::optional<PackageSource>& source, std::function<void(bool ok, const QString& error)> done,
                 Inspect inspect = {});
    // Whether an inspection is on the way.
    bool preparing() const { return !m_preparing.isEmpty(); }
    // Inspected and waiting for the person's answer.
    bool prepared(const QString& id) const { return m_plans.contains(id); }
    // The package a prepared request installs; empty when there is none.
    QString packageOf(const QString& id) const { return m_plans.value(id).package; }
    // The signer the inspection verified, for the sheet (Fable's F7); empty when there is none.
    QByteArray signerOf(const QString& id) const { return m_plans.value(id).signer; }
    // What the app stored before, for the sheet.
    KeptOffer keptOf(const QString& id) const { return m_plans.value(id).kept; }
    // What the person chose of it, the instance of one of its choices; empty: the app starts empty. False, and the request is not prepared
    // any more, when it was not offered: an install without the data is not what the person said yes to.
    bool chooseKept(const QString& id, const QString& instance);
    // The person approved: the store step for what was inspected. False when `id` was not prepared.
    bool runApproved(const QString& id, std::function<void(const InstallOutcome&)> done);
    // Denied, withdrawn or expired: nothing is done for it. A store step already running goes on.
    void forget(const QString& id);

private:
    void post(std::function<void()> fn) const;

    QPointer<QObject> m_context;
    Inspect m_inspect;
    Install m_install;
    Executor m_executor;
    std::function<void(const QString&, const QString&, InstallStep)> m_observer;
    QSet<QString> m_preparing;
    QHash<QString, InstallPlan> m_plans;
};

}  // namespace logos::lcn
