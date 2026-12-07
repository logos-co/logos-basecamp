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
            // Simulate logosd atomically persisting trust.cbor online ([P2-C3]).
            QFile f(trustPath);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                return LiveReloadStatus::DaemonUnavailable;
            }
            f.write(reinterpret_cast<const char*>(cbor.data()), static_cast<qint64>(cbor.size()));
            return LiveReloadStatus::AppliedOnline;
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

        // Daemon rejection must NOT write to disk or flag restartRequired ([P2-C3]).
        keyring.setLiveReloadCallback([&](const std::vector<std::uint8_t>&, QString* e) {
            if (e) *e = QStringLiteral("non-additive trust rejected");
            return LiveReloadStatus::Rejected;
        });
        const QString keyHex2 = encodePublicKeyHex(std::vector<std::uint8_t>(kSlhDsa192sPublicKeyBytes, 0x88));
        QVERIFY(!keyring.addPublisher(QStringLiteral("rejected-1"), keyHex2,
                                      {QStringLiteral("bad_ui")}, QString(), QString(), &err));
        QVERIFY(!keyring.restartRequired());
        QCOMPARE(keyring.document().revision, quint64(2));

        // Offline daemon falls back to atomic QSaveFile persistence + restartRequired = true.
        keyring.setLiveReloadCallback([&](const std::vector<std::uint8_t>&, QString*) {
            return LiveReloadStatus::DaemonUnavailable;
        });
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
