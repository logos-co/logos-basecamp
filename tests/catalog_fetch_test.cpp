#include <QtTest/QtTest>

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

// On logos-core-nim, PackageCoordinator queries the catalog via LcnCoreRuntime
// (`logos_package_manager` through `basecamp_shell`) and never uses legacy QtRO
// `invokeRemoteMethod` calls.
class CatalogFetchTest : public QObject {
    Q_OBJECT

    static QString coordinatorCode()
    {
        const QString app = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + QStringLiteral("/../app");
        QFile file(app + QStringLiteral("/PackageCoordinator.cpp"));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
        QString text = QString::fromUtf8(file.readAll());
        text.remove(QRegularExpression(QStringLiteral(R"(/\*.*?\*/)"),
                                       QRegularExpression::DotMatchesEverythingOption));
        text.remove(QRegularExpression(QStringLiteral(R"(//[^\n]*)")));
        return text;
    }

private slots:
    void catalog_uses_lcn_package_manager_and_no_legacy_ipc()
    {
        const QString code = coordinatorCode();
        QVERIFY(!code.isEmpty());
        QVERIFY(code.contains(QStringLiteral("listAvailablePackages(")));
        QVERIFY(code.contains(QStringLiteral("listInstalledPackages(")));
        QVERIFY(!code.contains(QStringLiteral("invokeRemoteMethod")));
        QVERIFY(!code.contains(QStringLiteral("LogosModules(")));
    }

    void trust_reload_uses_daemon_ctl_live_reload()
    {
        const QString code = coordinatorCode();
        QVERIFY(code.contains(QStringLiteral("reloadPackageTrust(")));
        QVERIFY(code.contains(QStringLiteral("trust.cbor")));
    }
};

QTEST_GUILESS_MAIN(CatalogFetchTest)
#include "catalog_fetch_test.moc"
