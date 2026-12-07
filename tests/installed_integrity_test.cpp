// srcdeps: utils/InstalledIntegrity.cpp utils/InstalledPlacement.cpp

#include "../app/utils/InstalledIntegrity.h"

#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class InstalledIntegrityTest : public QObject {
    Q_OBJECT
private slots:
    void blake3VerifyArtifactsPassesAndDetectsTamper()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nItem {}\n");
        f.close();

        const QByteArray digest = logos::integrity::blake3File(qmlPath);
        QCOMPARE(digest.size(), 32);

        logos::integrity::InstalledArtifactRecord rec;
        rec.id = QStringLiteral("qml-main");
        rec.kind = QStringLiteral("resource");
        rec.localPath = qmlPath;
        rec.expectedBlake3 = digest;

        QString failedId;
        auto ok = logos::integrity::verifyArtifacts({rec}, &failedId);
        QVERIFY(ok.isEmpty());
        QVERIFY(failedId.isEmpty());

        // Tamper 1 byte -> must fail closed!
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("import QtQuick\nItem { property int pwn: 1 }\n");
        f.close();

        auto bad = logos::integrity::verifyArtifacts({rec}, &failedId);
        QVERIFY(!bad.isEmpty());
        QCOMPARE(failedId, QStringLiteral("qml-main"));
    }

    void examineRejectsCorruptBlake3Manifest()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString pkgDir = tmp.filePath(QStringLiteral("demo_ui"));
        QDir().mkpath(pkgDir);

        const QString fileA = QDir(pkgDir).filePath(QStringLiteral("Main.qml"));
        QFile f(fileA);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("Item {}\n");
        f.close();

        using namespace logos::sdk::cbor;
        const QByteArray hash = logos::integrity::blake3File(fileA);
        std::vector<std::uint8_t> hashVec(
            reinterpret_cast<const std::uint8_t*>(hash.constData()),
            reinterpret_cast<const std::uint8_t*>(hash.constData()) + hash.size());
        const auto artBytes = encode(Value::array({
            Value::map({
                Entry{Value::text("hash"), Value::bytes(std::move(hashVec))},
                Entry{Value::text("id"), Value::text("qml-main")},
                Entry{Value::text("kind"), Value::text("resource")},
                Entry{Value::text("local_path"), Value::text("Main.qml")},
            }),
        }));
        QFile mf(QDir(pkgDir).filePath(QStringLiteral("artifacts.cbor")));
        QVERIFY(mf.open(QIODevice::WriteOnly));
        mf.write(reinterpret_cast<const char*>(artBytes.data()), static_cast<qint64>(artBytes.size()));
        mf.close();

        QVERIFY(logos::integrity::examine(pkgDir).isEmpty());

        // Mutate file -> examine detects BLAKE3 mismatch
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("Item { visible: false }\n");
        f.close();
        QVERIFY(!logos::integrity::examine(pkgDir).isEmpty());
    }
};

QTEST_GUILESS_MAIN(InstalledIntegrityTest)
#include "installed_integrity_test.moc"
