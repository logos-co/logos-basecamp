#include "CatalogueOps.h"

#include "LcnCoreRuntime.h"

#include <QThread>

namespace logos::lcn {

namespace {

// Each of the two stops the Package Manager and starts it again before it answers.
constexpr int kReloadMs = 120'000;
// SLH-DSA is quick to verify; a package of the largest size takes its time to be read.
constexpr int kLcnPkgMs = 120'000;
constexpr qint64 kLcnPkgBytes = qint64{4} << 20;

std::span<const std::uint8_t> spanOf(const QByteArray& b) {
    return {reinterpret_cast<const std::uint8_t*>(b.constData()), static_cast<std::size_t>(b.size())};
}

}  // namespace

CatalogueOps catalogueOps(const LcnCoreRuntime& node, const QString& lcnPkg) {
    CatalogueOps ops;
    ops.lcnPkg = [lcnPkg](const QStringList& args, const QString& folder) {
        if (lcnPkg.isEmpty()) {
            ChildAnswer missing;
            missing.failure = QStringLiteral("this package of Logos Basecamp comes without it");
            return missing;
        }
        return runBounded(lcnPkg, args, folder, kLcnPkgMs, kLcnPkgBytes);
    };
    const DaemonCtlClient* ctl = node.ctlClient();
    ops.reloadTrust = [ctl](const std::vector<std::uint8_t>& trustCbor, QString* err) {
        std::string why;
        const bool ok = ctl && ctl->reloadPackageTrust(trustCbor, &why, kReloadMs).has_value();
        if (!ok && err) *err = QString::fromStdString(why);
        return ok;
    };
    ops.reloadCatalog = [ctl](const CataloguePin& pin, QString* err) {
        if (!ctl) return false;
        const CtlReply r = ctl->reloadPackageCatalog(pin.storage.toStdString(), spanOf(pin.object), spanOf(pin.digest), kReloadMs);
        if (!r.ok && err) *err = QString::fromStdString(r.error_message);
        return r.ok;
    };
    ops.listed = [&node](QString* err) -> std::optional<QStringList> {
        QString why;
        const QVariantList rows = node.listAvailablePackages(&why);
        if (!why.isEmpty()) {
            if (err) *err = why;
            return std::nullopt;
        }
        QStringList out;
        for (const QVariant& row : rows) {
            const QVariantMap identity = row.toMap().value(QStringLiteral("identity")).toMap();
            out << identity.value(QStringLiteral("package")).toString() + QLatin1Char(' ') +
                       identity.value(QStringLiteral("version")).toString();
        }
        return out;
    };
    ops.pause = [](int ms) { QThread::msleep(static_cast<unsigned long>(ms)); };
    return ops;
}

}  // namespace logos::lcn
