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
    void addGoesOnlyThroughTheNodeAndTheShellNeverWritesTrust()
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
        QCOMPARE(keyring.publishers().size(), 1);
        QCOMPARE(keyring.document().revision, quint64(2));

        // Reload from disk in a fresh PublisherKeyring instance
        PublisherKeyring reloaded;
        reloaded.setTrustFilePath(trustPath);
        reloaded.refresh();
        QVERIFY(reloaded.readable());
        QCOMPARE(reloaded.publishers().size(), 1);
        QCOMPARE(reloaded.document().revision, quint64(2));

        auto readTrust = [&]() {
            QFile f(trustPath);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const QByteArray afterAdd = readTrust();
        QVERIFY(!afterAdd.isEmpty());

        // A refusal by the node writes nothing.
        keyring.setLiveReloadCallback([&](const std::vector<std::uint8_t>&, QString* e) {
            if (e) *e = QStringLiteral("non-additive trust rejected");
            return LiveReloadStatus::Rejected;
        });
        const QString keyHex2 = encodePublicKeyHex(std::vector<std::uint8_t>(kSlhDsa192sPublicKeyBytes, 0x88));
        QVERIFY(!keyring.addPublisher(QStringLiteral("rejected-1"), keyHex2,
                                      {QStringLiteral("bad_ui")}, QString(), QString(), &err));
        QCOMPARE(keyring.document().revision, quint64(2));
        QCOMPARE(readTrust(), afterAdd);

        // With no running node an addition fails and the shell writes nothing (it used to fall
        // back to writing trust.cbor itself).
        keyring.setLiveReloadCallback([&](const std::vector<std::uint8_t>&, QString*) {
            return LiveReloadStatus::DaemonUnavailable;
        });
        QVERIFY(!keyring.addPublisher(QStringLiteral("offline-1"), keyHex2,
                                      {QStringLiteral("offline_ui")}, QString(), QString(), &err));
        QVERIFY(err.contains(QStringLiteral("logosctl trust anchor add")));
        QCOMPARE(keyring.document().revision, quint64(2));
        QCOMPARE(readTrust(), afterAdd);

        // A removal is a withdrawal: always refused here, naming the offline command, and nothing
        // is written.
        QSignalSpy failedSpy(&keyring, &PublisherKeyring::changeFailed);
        QVERIFY(!keyring.removePublisher(QStringLiteral("community-1"), &err));
        QVERIFY(err.contains(QStringLiteral("trust anchor remove --kid community-1")));
        QCOMPARE(failedSpy.count(), 1);
        QCOMPARE(liveReloadCalls, 1);
        QCOMPARE(keyring.document().revision, quint64(2));
        QCOMPARE(keyring.publishers().size(), 1);
        QCOMPARE(readTrust(), afterAdd);
    }

    void noNodeNoWrite()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString trustPath = tmp.filePath(QStringLiteral("trust.cbor"));
        PublisherKeyring keyring;
        keyring.setTrustFilePath(trustPath);
        const QString keyHex = encodePublicKeyHex(std::vector<std::uint8_t>(kSlhDsa192sPublicKeyBytes, 0x55));
        QString err;
        QVERIFY(!keyring.addPublisher(QStringLiteral("nobody-1"), keyHex, {QStringLiteral("x_ui")},
                                      QString(), QString(), &err));
        QVERIFY(!QFile::exists(trustPath));
    }
};

QTEST_GUILESS_MAIN(PublisherKeyringTest)
#include "publisher_keyring_test.moc"
