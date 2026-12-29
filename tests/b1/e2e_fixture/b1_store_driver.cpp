// b1_store_driver.cpp: Live E2E driver exercising the REAL production `LcnCoreRuntime` +
// `StoreOrder` + `ViewPackageVerifier` + `D1` `configure-module-install` + `UninstallOrder`
// (`B1A-R1`, `B1-C1`, `B1-C6`) against a live `logosd` session!
//
// Commands:
//   install-expect-reject <session_dir> <decl_cbor> <pkg> <ver> <request_key>
//   install-expect-ok     <session_dir> <decl_cbor> <pkg> <ver> <request_key>
//   install-expect-taken-back <session_dir> <decl_cbor> <pkg> <ver> <request_key> <second-create|configure|grants>
//     Every step is the production one, but the named one says that it failed: the second create without being
//     asked, the configuration of the last module and the grants after they were done.
//   uninstall-expect-ok   <session_dir> <decl_cbor> <pkg> <ver>
// In a session that was renewed BASECAMP_PRESENT_NAMES has the built-ins' names as the shell has them from its
// configuration: "intents=intents_g3 shell=shell_g3".

#include "lcn/LcnCoreRuntime.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <iostream>
#include <utility>
#include <vector>

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    if (argc < 6) {
        std::cerr << "usage: b1_store_driver <cmd> <session_dir> <decl_cbor> <pkg> <ver> [request_key] [failing_step]\n";
        return 2;
    }

    const QString cmd = QString::fromLocal8Bit(argv[1]);
    const QString sessionDir = QString::fromLocal8Bit(argv[2]);
    const QString declCbor = QString::fromLocal8Bit(argv[3]);
    const QString pkg = QString::fromLocal8Bit(argv[4]);
    const QString ver = QString::fromLocal8Bit(argv[5]);
    const QString reqKey = (argc >= 7) ? QString::fromLocal8Bit(argv[6]) : QStringLiteral("b1-driver-req");

    logos::lcn::NodeConnectionConfig cfg;
    cfg.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
    cfg.sessionDir = sessionDir;
    cfg.qtViewConfigDeclPath = declCbor;
    std::vector<logos::builtin::InstanceNames::Named> names;
    for (const QString& one : qEnvironmentVariable("BASECAMP_PRESENT_NAMES").split(QLatin1Char(' '), Qt::SkipEmptyParts))
        names.push_back({one.section(QLatin1Char('='), 0, 0).toStdString(), one.section(QLatin1Char('='), 1).toStdString(), {}});
    cfg.names = logos::builtin::InstanceNames(std::move(names));

    logos::lcn::LcnCoreRuntime rt(cfg);
    rt.start();
    if (!rt.isConnected()) {
        std::cerr << "FAIL: LcnCoreRuntime failed to attach: " << rt.lastError().toStdString() << "\n";
        return 1;
    }

    const bool takenBack = cmd == QLatin1String("install-expect-taken-back");
    if (cmd == QLatin1String("install-expect-reject") || cmd == QLatin1String("install-expect-ok") || takenBack) {
        QString inspErr;
        const auto insp = rt.inspectPackage(pkg, ver, std::nullopt, &inspErr);
        if (!insp) {
            std::cerr << "FAIL: inspectPackage(" << pkg.toStdString() << "@" << ver.toStdString()
                      << ") failed: " << inspErr.toStdString() << "\n";
            return 1;
        }
        logos::lcn::InstallPlan plan;
        plan.package = pkg;
        plan.version = ver;
        plan.approved = insp->commitment;
        plan.signer = insp->signerPublicKey;
        plan.requestKey = reqKey;

        if (takenBack) {
            const QString place = argc >= 8 ? QString::fromLocal8Bit(argv[7]) : QString();
            const QString planted = QStringLiteral("planted: ") + place;
            logos::lcn::StoreOps ops = rt.storeOps();
            QStringList made, modules;
            int configured = 0, granted = 0;
            bool failed = false;
            // The active grants for what was made; -1 when they cannot be read.
            const auto activeGrants = [&]() {
                int n = 0;
                for (const QString& instance : std::as_const(made)) {
                    QString why;
                    for (const QVariant& g : rt.listGrants(instance, &why))
                        n += g.toMap().value(QStringLiteral("status")).toString() == QLatin1String("active");
                    if (!why.isEmpty()) return -1;
                }
                return n;
            };
            const auto fails = [&](const char* here, QString* err) {
                if (place != QLatin1String(here)) return false;
                *err = planted;
                return failed = true;
            };
            ops.create = [&, real = ops.create](const QString& m, const QString& key, QString* err) -> std::optional<QString> {
                modules << m;
                if (made.size() == 1 && fails("second-create", err)) return std::nullopt;
                const auto instance = real(m, key, err);
                if (instance) made << *instance;
                return instance;
            };
            ops.configureInstall = [&, real = ops.configureInstall](const QString& m, const QString& i, QString* err) {
                return real(m, i, err) && !(++configured == made.size() && fails("configure", err));
            };
            ops.issueGrants = [&, real = ops.issueGrants](const QJsonObject& r, const QMap<QString, QString>& c, QString* err) {
                const bool ok = real(r, c, err);
                granted = activeGrants();
                return ok && !fails("grants", err);
            };
            const logos::lcn::InstallOutcome out = logos::lcn::runApprovedInstall(ops, plan);
            QString err;
            const auto record = ops.installedRecord(pkg, ver, &err);
            int left = 0;  // a list that cannot be read counts as something left
            for (const QString& m : modules) left += ops.hasInstance(m, &err).value_or(true);
            const int grants = activeGrants();
            const bool noneGiven = place == QLatin1String("grants") && granted < 1;
            if (!failed || made.isEmpty() || out.ok || !out.removedAgain || !out.message.contains(planted)
                || left != 0 || !record || !record->isEmpty() || grants != 0
                || noneGiven) {
                std::cerr << "FAIL: planted=" << failed << " made=" << made.size() << " ok=" << out.ok
                          << " removedAgain=" << out.removedAgain << " modules left=" << left
                          << " package left=" << (record ? int(!record->isEmpty()) : -1) << " active grants=" << grants
                          << " and before " << granted
                          << " msg=" << out.message.toStdString() << " " << err.toStdString() << "\n";
                return 1;
            }
            std::cout << "TAKEN_BACK_OK " << made.size() << " instance(s) and " << granted
                      << " grant(s) made and gone again: " << out.message.toStdString() << "\n";
            return 0;
        }

        const logos::lcn::InstallOutcome out = rt.runApprovedInstall(plan);
        if (cmd == QLatin1String("install-expect-reject")) {
            if (out.ok) {
                std::cerr << "FAIL: expected ViewPackageVerifier rejection, but install succeeded (instance="
                          << out.instance.toStdString() << ")\n";
                return 1;
            }
            if (!out.removedAgain) {
                std::cerr << "FAIL: rejected package was NOT undone/removed! msg=" << out.message.toStdString()
                          << "\n";
                return 1;
            }
            std::cout << "REJECTED_OK: " << out.message.toStdString() << "\n";
            return 0;
        } else {
            if (!out.ok) {
                std::cerr << "FAIL: runApprovedInstall failed: " << out.message.toStdString() << "\n";
                return 1;
            }
            std::cout << "INSTALLED_OK module=" << out.module.toStdString()
                      << " instance=" << out.instance.toStdString();
            for (auto it = out.instances.cbegin(); it != out.instances.cend(); ++it) {
                std::cout << " " << it.key().toStdString() << "=" << it.value().toStdString();
            }
            std::cout << "\n";
            return 0;
        }
    }

    if (cmd == QLatin1String("uninstall-expect-ok")) {
        QString err;
        if (!rt.uninstallPackage(pkg, ver, &err)) {
            std::cerr << "FAIL: uninstallPackage failed: " << err.toStdString() << "\n";
            return 1;
        }
        std::cout << "UNINSTALLED_OK\n";
        return 0;
    }

    std::cerr << "FAIL: unknown command " << cmd.toStdString() << "\n";
    return 2;
}
