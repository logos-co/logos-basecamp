// b1_store_driver.cpp: Live E2E driver exercising the REAL production `LcnCoreRuntime` +
// `StoreOrder` + `ViewPackageVerifier` + `D1` `configure-module-install` + `UninstallOrder`
// (`B1A-R1`, `B1-C1`, `B1-C6`) against a live `logosd` session!
//
// Commands:
//   install-expect-reject <session_dir> <decl_cbor> <pkg> <ver> <request_key>
//   install-expect-ok     <session_dir> <decl_cbor> <pkg> <ver> <request_key>
//   uninstall-expect-ok   <session_dir> <decl_cbor> <pkg> <ver>

#include "lcn/LcnCoreRuntime.h"

#include <QCoreApplication>
#include <QString>

#include <iostream>

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    if (argc < 6) {
        std::cerr << "usage: b1_store_driver <cmd> <session_dir> <decl_cbor> <pkg> <ver> [request_key]\n";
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

    logos::lcn::LcnCoreRuntime rt(cfg);
    rt.start();
    if (!rt.isConnected()) {
        std::cerr << "FAIL: LcnCoreRuntime failed to attach: " << rt.lastError().toStdString() << "\n";
        return 1;
    }

    if (cmd == QLatin1String("install-expect-reject") || cmd == QLatin1String("install-expect-ok")) {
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
