// srcdeps: utils/PublisherKeyring.cpp utils/InstallTrust.cpp utils/BuiltInApps.cpp utils/InstalledPlacement.cpp
// libdeps: basecamp_installer_trust

#include "../app/utils/PublisherKeyring.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace logos::trust;

class PublisherKeyringTest : public QObject {
    Q_OBJECT
private slots:
    void addPublisherReloadsLiveAndWithdrawalSetsRestartRequired()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString trustPath = tmp.filePath(QStringLiteral("trust.cbor"));

        PublisherKeyring keyring;
        keyring.setTrustFilePath(trustPath);

        int liveReloadCalls = 0;
        keyring.setLiveReloadCallback([&](const std::vector<std::uint8_t>& cbor, QString*) {
            ++liveReloadCalls;
            return !cbor.empty();
        });

        const QString keyHex = encodePublicKeyHex(std::vector<std::uint8_t>(kSlhDsa192sPublicKeyBytes, 0x77));
        QString err;
        QVERIFY2(keyring.addPublisher(QStringLiteral("community-1"), keyHex,
                                      {QStringLiteral("demo_ui")},
                                      QStringLiteral("Community Publisher"),
                                      QStringLiteral("https://example.org"), &err),
                 qUtf8Printable(err));
        QCOMPARE(liveReloadCalls, 1);
        QVERIFY(!keyring.restartRequired());
        QCOMPARE(keyring.publishers().size(), 1);
        QCOMPARE(keyring.document().revision, quint64(2));

        // Reload from disk in a fresh PublisherKeyring instance
        PublisherKeyring reloaded;
        reloaded.setTrustFilePath(trustPath);
        reloaded.refresh();
        QVERIFY(reloaded.readable());
        QCOMPARE(reloaded.publishers().size(), 1);
        QCOMPARE(reloaded.document().revision, quint64(2));

        // Withdrawal bumps revision and flags restartRequired ([I179]) without calling live reload
        QSignalSpy restartSpy(&keyring, &PublisherKeyring::restartRequiredChanged);
        QVERIFY2(keyring.removePublisher(QStringLiteral("community-1"), &err), qUtf8Printable(err));
        QCOMPARE(liveReloadCalls, 1);
        QVERIFY(keyring.restartRequired());
        QCOMPARE(restartSpy.count(), 1);
        QCOMPARE(keyring.document().revision, quint64(3));
        QCOMPARE(keyring.publishers().size(), 0);
    }
};

QTEST_GUILESS_MAIN(PublisherKeyringTest)
#include "publisher_keyring_test.moc"
