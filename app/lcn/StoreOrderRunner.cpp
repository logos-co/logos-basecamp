#include "StoreOrderRunner.h"

#include <QMetaObject>
#include <QThread>
#include <QUuid>

namespace logos::lcn {

StoreOrderRunner::StoreOrderRunner(QObject* context, Inspect inspect, Install install, Executor executor)
    : m_context(context), m_inspect(std::move(inspect)), m_install(std::move(install)),
      m_executor(std::move(executor)) {
    if (!m_executor) {
        m_executor = [](std::function<void()> work) {
            QThread* t = QThread::create(std::move(work));
            QObject::connect(t, &QThread::finished, t, &QObject::deleteLater);
            t->start();
        };
    }
}

void StoreOrderRunner::post(std::function<void()> fn) const {
    if (QObject* ctx = m_context.data())
        QMetaObject::invokeMethod(ctx, std::move(fn), Qt::QueuedConnection);
}

void StoreOrderRunner::prepare(const QString& id, const QString& package, const QString& version,
                               const std::optional<PackageSource>& source,
                               std::function<void(bool, const QString&)> done) {
    if (id.isEmpty() || package.isEmpty() || version.isEmpty() || !m_inspect) {
        post([done]() { done(false, QStringLiteral("bad_request")); });
        return;
    }
    m_preparing.insert(id);
    m_plans.remove(id);
    Inspect inspect = m_inspect;
    m_executor([this, ctx = m_context, inspect, id, package, version, source, done]() {
        QString err;
        const auto seen = inspect(package, version, source, &err);
        if (!ctx) return;
        QMetaObject::invokeMethod(ctx.data(), [this, id, package, version, source, seen, err, done]() {
            if (!m_preparing.remove(id)) return;  // forgotten meanwhile
            if (!seen) {
                done(false, QStringLiteral("%1 %2 cannot be shown: %3").arg(package, version, err));
                return;
            }
            InstallPlan plan;
            plan.package = package;
            plan.version = version;
            plan.approved = seen->commitment;
            plan.signer = seen->signerPublicKey;
            plan.source = source;
            // One per approved request: a create whose answer was lost and is sent again returns the
            // same instance.
            plan.requestKey = QStringLiteral("bc-") + QUuid::createUuid().toString(QUuid::Id128);
            m_plans.insert(id, plan);
            done(true, QString());
        }, Qt::QueuedConnection);
    });
}

bool StoreOrderRunner::runApproved(const QString& id, std::function<void(const InstallOutcome&)> done) {
    if (!m_plans.contains(id) || !m_install) return false;
    const InstallPlan plan = m_plans.take(id);
    Install install = m_install;
    m_executor([this, ctx = m_context, install, plan, id, done]() {
        const InstallOutcome outcome = install(plan, [this, ctx, id, pkg = plan.package](InstallStep s) {
            if (!ctx) return;
            QMetaObject::invokeMethod(ctx.data(), [this, id, pkg, s]() {
                if (m_observer) m_observer(id, pkg, s);
            }, Qt::QueuedConnection);
        });
        if (!ctx) return;
        QMetaObject::invokeMethod(ctx.data(), [outcome, done]() { done(outcome); }, Qt::QueuedConnection);
    });
    return true;
}

void StoreOrderRunner::forget(const QString& id) {
    m_preparing.remove(id);
    m_plans.remove(id);
}

}  // namespace logos::lcn
