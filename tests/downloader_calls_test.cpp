#include <QtTest/QtTest>

#include <QFile>
#include <QRegularExpression>

// On logos-core-nim, PackageCoordinator NEVER invokes legacy `package_downloader`
// or `invokeRemoteMethod*` — package operations go through LcnCoreRuntime
// (`logos_package_manager` / `DaemonCtlClient`).
class DownloaderCallsTest : public QObject {
    Q_OBJECT

    static QString codeOf(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
        QString text = QString::fromUtf8(file.readAll());
        text.remove(QRegularExpression(QStringLiteral(R"(/\*.*?\*/)"),
                                       QRegularExpression::DotMatchesEverythingOption));
        text.remove(QRegularExpression(QStringLiteral(R"(//[^\n]*)")));
        return text;
    }

private slots:
    void package_coordinator_has_zero_legacy_downloader_or_qtro_calls()
    {
        const QString code = codeOf(QStringLiteral(BASECAMP_SRC_DIR "/PackageCoordinator.cpp"));
        QVERIFY(!code.isEmpty());
        QVERIFY(!code.contains(QStringLiteral("invokeRemoteMethod")));
        QVERIFY(!code.contains(QStringLiteral("LogosModules(")));
        QVERIFY(!code.contains(QStringLiteral("getDownloadSourceAsyncResult")));
        QVERIFY(code.contains(QStringLiteral("lcnRuntime()")));
    }
};

QTEST_GUILESS_MAIN(DownloaderCallsTest)
#include "downloader_calls_test.moc"
