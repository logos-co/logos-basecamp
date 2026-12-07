//
// Unit tests for the macOS bundle's Info.plist template (app/macos/Info.plist.in),
// which both macOS bundles use (flake.nix). Without a usage text, macOS ends a
// process at its first Bluetooth use and blocks its local-network traffic.
// Modules run as Basecamp's processes, so only Basecamp can declare them (#527).
//
// Run: nix build .#unit-tests -L

#include <QtTest/QtTest>
#include <QXmlStreamReader>

class MacosInfoPlistTest : public QObject {
    Q_OBJECT

    // Top-level <key> → <string> pairs of the plist's dict.
    static QMap<QString, QString> strings(const QString& path, QString* error)
    {
        QMap<QString, QString> out;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("cannot open ") + path;
            return out;
        }
        QXmlStreamReader xml(&file);
        int depth = 0;
        QString key;
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement()) {
                ++depth;
                // plist > dict > key/string
                if (depth == 3 && xml.name() == QLatin1String("key")) {
                    key = xml.readElementText();
                    --depth;
                } else if (depth == 3 && xml.name() == QLatin1String("string") && !key.isEmpty()) {
                    out.insert(key, xml.readElementText());
                    --depth;
                    key.clear();
                } else if (depth == 3) {
                    key.clear();
                }
            } else if (xml.isEndElement()) {
                --depth;
            }
        }
        if (xml.hasError()) *error = xml.errorString();
        return out;
    }

private slots:
    void declares_the_usage_texts_modules_need_data()
    {
        QTest::addColumn<QString>("key");
        QTest::newRow("Bluetooth") << QStringLiteral("NSBluetoothAlwaysUsageDescription");
        QTest::newRow("local network") << QStringLiteral("NSLocalNetworkUsageDescription");
    }
    void declares_the_usage_texts_modules_need()
    {
        QFETCH(QString, key);
        const QString path = QFINDTESTDATA("../app/macos/Info.plist.in");
        QVERIFY2(!path.isEmpty(), "app/macos/Info.plist.in not found");
        QString error;
        const QMap<QString, QString> plist = strings(path, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY2(plist.contains(QStringLiteral("CFBundleExecutable")), "plist not parsed");
        QVERIFY2(!plist.value(key).trimmed().isEmpty(), qPrintable(key + " is missing or empty"));
    }

    void enforces_basecamp_naming_and_no_outer_app_sandbox_entitlement()
    {
        // Strict naming rule: "Logos Basecamp" / "LogosBasecamp" across bundle metadata.
        const QString plistPath = QFINDTESTDATA("../app/macos/Info.plist.in");
        QVERIFY2(!plistPath.isEmpty(), "app/macos/Info.plist.in not found");
        QString error;
        const QMap<QString, QString> plist = strings(plistPath, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(plist.value(QStringLiteral("CFBundleDisplayName")), QStringLiteral("Logos Basecamp"));
        QCOMPARE(plist.value(QStringLiteral("CFBundleName")), QStringLiteral("Logos Basecamp"));
        QCOMPARE(plist.value(QStringLiteral("CFBundleExecutable")), QStringLiteral("LogosBasecamp"));
        QCOMPARE(plist.value(QStringLiteral("CFBundleIdentifier")), QStringLiteral("co.logos.LogosBasecamp"));

        // [R2]: LogosBasecamp.entitlements MUST NOT enable `com.apple.security.app-sandbox`
        // so nested Seatbelt `sandbox_init` in child `logos-module-host` processes succeeds!
        const QString entPath = QFINDTESTDATA("../app/macos/LogosBasecamp.entitlements");
        QVERIFY2(!entPath.isEmpty(), "app/macos/LogosBasecamp.entitlements not found");
        QFile entFile(entPath);
        QVERIFY(entFile.open(QIODevice::ReadOnly));
        const QString entText = QString::fromUtf8(entFile.readAll());
        QVERIFY2(!entText.contains(QStringLiteral("com.apple.security.app-sandbox")),
                 "[R2] LogosBasecamp.entitlements must NOT enable com.apple.security.app-sandbox");
    }
};

QTEST_GUILESS_MAIN(MacosInfoPlistTest)
#include "macos_info_plist_test.moc"
