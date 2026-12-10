#include "StoreOrder.h"

#include <QJsonArray>
#include <QStringList>
#include <QRegularExpression>

namespace logos::lcn {

namespace {

void setError(QString* errorOut, const QString& text) {
    if (errorOut) *errorOut = text;
}

std::optional<QByteArray> hexBytes(const QJsonValue& v, int size) {
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]*$"));
    const QString s = v.toString();
    if (s.size() != size * 2 || !hex.match(s).hasMatch()) return std::nullopt;
    return QByteArray::fromHex(s.toLatin1());
}

}  // namespace

std::optional<ManifestCommitment> commitmentFromJson(const QJsonObject& c, QString* errorOut) {
    ManifestCommitment m;
    m.model = c.value(QStringLiteral("commitment_model")).toString();
    m.profile = c.value(QStringLiteral("hash_profile")).toString();
    m.suite = c.value(QStringLiteral("hash_suite")).toString();
    const auto root = hexBytes(c.value(QStringLiteral("value_root")), 32);
    if (m.model.isEmpty() || m.profile.isEmpty() || m.suite.isEmpty() || !root) {
        setError(errorOut, QStringLiteral("the package's manifest commitment is incomplete"));
        return std::nullopt;
    }
    m.valueRoot = *root;
    return m;
}

std::optional<PackageInspection> inspectionFromJson(const QJsonObject& result, QString* errorOut) {
    const QJsonObject inspection = result.value(QStringLiteral("inspection")).toObject();
    if (inspection.isEmpty()) {
        setError(errorOut, QStringLiteral("the Package Manager gave no inspection"));
        return std::nullopt;
    }
    PackageInspection out;
    const auto c = commitmentFromJson(inspection.value(QStringLiteral("manifest_commitment")).toObject(), errorOut);
    if (!c) return std::nullopt;
    out.commitment = *c;
    const auto key =
        hexBytes(inspection.value(QStringLiteral("signer")).toObject().value(QStringLiteral("public_key")), 48);
    if (!key) {
        setError(errorOut, QStringLiteral("the package's signer is missing"));
        return std::nullopt;
    }
    out.signerPublicKey = *key;
    return out;
}

std::optional<QString> moduleToCreate(
    const QJsonObject& record,
    const std::function<std::optional<QString>(const QString& localPath, QString* errorOut)>& readMeta,
    QString* errorOut) {
    QStringList modules;
    for (const QJsonValue& m : record.value(QStringLiteral("modules")).toArray()) {
        const QString name = m.toObject().value(QStringLiteral("module")).toString();
        if (!name.isEmpty()) modules << name;
    }
    for (const QJsonValue& a : record.value(QStringLiteral("artifacts")).toArray()) {
        const QJsonObject art = a.toObject();
        if (art.value(QStringLiteral("id")).toString() != QLatin1String("basecamp-app-meta")) continue;
        const QString path = art.value(QStringLiteral("local_path")).toString();
        if (path.isEmpty() || !readMeta) {
            setError(errorOut, QStringLiteral("the app's metadata is not readable"));
            return std::nullopt;
        }
        QString metaErr;
        const auto backend = readMeta(path, &metaErr);
        if (!backend || backend->isEmpty()) {
            setError(errorOut, QStringLiteral("the app's metadata names no backend module: %1").arg(metaErr));
            return std::nullopt;
        }
        if (!modules.contains(*backend)) {
            setError(errorOut, QStringLiteral("the app's metadata names %1, which the package does not declare")
                                   .arg(*backend));
            return std::nullopt;
        }
        return backend;
    }
    if (modules.size() == 1) return modules.first();
    setError(errorOut, modules.isEmpty()
                           ? QStringLiteral("the package declares no module")
                           : QStringLiteral("the package declares %1 modules and no app metadata names one")
                                 .arg(modules.size()));
    return std::nullopt;
}

InstallOutcome runApprovedInstall(const StoreOps& ops, const InstallPlan& plan,
                                  const std::function<void(InstallStep)>& progress) {
    InstallOutcome out;
    auto step = [&](InstallStep s) {
        if (progress) progress(s);
    };
    auto fail = [&](const QString& code, const QString& message) {
        out.ok = false;
        out.errorCode = code;
        out.message = message;
        return out;
    };

    // Before anything is written: was this exact version here already? Only what this install
    // added is removed again on a failure.
    QString err;
    const auto before = ops.installedRecord(plan.package, plan.version, &err);
    if (!before) return fail(QStringLiteral("failed"), QStringLiteral("The installed packages could not be read: %1").arg(err));
    const bool added = before->isEmpty();
    auto undo = [&]() {
        if (!added) return;
        QString rmErr;
        out.removedAgain = ops.remove(plan.package, plan.version, &rmErr);
    };

    // 1. Install, through lcn_call; a version installed already is compared as it is.
    std::optional<QJsonObject> record = *before;
    if (added) {
        step(InstallStep::Installing);
        record = ops.install(plan.package, plan.version, &err);
        if (!record || record->isEmpty())
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 was not installed: %3").arg(plan.package, plan.version, err));
    }

    // 2. The installed package is the one the sheet was shown for, or nothing is created.
    step(InstallStep::Comparing);
    const QJsonObject identity = record->value(QStringLiteral("identity")).toObject();
    const auto installed = commitmentFromJson(record->value(QStringLiteral("manifest_commitment")).toObject(), &err);
    if (identity.value(QStringLiteral("package")).toString() != plan.package
        || identity.value(QStringLiteral("version")).toString() != plan.version || !installed
        || *installed != plan.approved) {
        out.changedSinceApproval = true;
        undo();
        return fail(QStringLiteral("failed"),
                    QStringLiteral("%1 %2 changed after it was approved; nothing was set up. Ask again to see it as it is now.")
                        .arg(plan.package, plan.version));
    }

    const auto module = ops.module(*record, &err);
    if (!module) {
        undo();
        return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 cannot be set up: %3").arg(plan.package, plan.version, err));
    }
    out.module = *module;

    // 3. The pin carries the approved root: logosd retires an instance whose verified handoff
    //    carries another.
    step(InstallStep::Pinning);
    if (!ops.setPin(*module, plan.package, plan.version, plan.approved.valueRoot, &err)) {
        undo();
        return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 cannot be set up: %3").arg(plan.package, plan.version, err));
    }

    // 4. The instance (for a UI app, logosd pairs its view and issues the automatic grants).
    step(InstallStep::Creating);
    const auto instance = ops.create(*module, plan.requestKey, &err);
    if (!instance || instance->isEmpty()) {
        const QString why = err;
        // The pin goes when nothing else runs that module; then the package, if this added it.
        QString e2;
        const auto others = ops.hasInstance(*module, &e2);
        if (added && others && !*others) ops.clearPin(*module, &e2);
        undo();
        return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 was not started: %3").arg(plan.package, plan.version, why));
    }
    out.ok = true;
    out.instance = *instance;
    return out;
}

}  // namespace logos::lcn
