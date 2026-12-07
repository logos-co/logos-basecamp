// srcdeps: utils/InstallTrust.cpp utils/BuiltInApps.cpp utils/InstalledPlacement.cpp
// libdeps: basecamp_installer_trust

#include "../app/utils/InstallTrust.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace logos::trust;

namespace {

std::vector<std::uint8_t> fakeSlhDsaKey(std::uint8_t fill)
{
    return std::vector<std::uint8_t>(kSlhDsa192sPublicKeyBytes, fill);
}

}  // namespace

class InstallTrustTest : public QObject {
    Q_OBJECT
private slots:
    void decodeAndFingerprintSlhDsa192sKey()
    {
        const auto key = fakeSlhDsaKey(0xAB);
        const QString hex = encodePublicKeyHex(key);
        QCOMPARE(hex.size(), static_cast<int>(kSlhDsa192sPublicKeyBytes * 2));
        QCOMPARE(decodePublicKey(hex), key);
        QCOMPARE(decodePublicKey(QStringLiteral("0x") + hex), key);
        QVERIFY(!fingerprintOfKey(hex).isEmpty());
        QVERIFY(decodePublicKey(QStringLiteral("deadbeef")).empty());
    }

    void blake3HashOfLocalFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("app.lgx"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("lgx-v1-payload");
        f.close();

        const QString digest = blake3OfFile(path);
        QCOMPARE(digest.size(), 64);
        QCOMPARE(blake3OfFile(dir.filePath(QStringLiteral("gone.lgx"))), QString());
    }

    void localPackagePathRefusesUncAndRelativePaths()
    {
        QCOMPARE(localPackagePath(QStringLiteral("/home/u/app.lgx"), true), QStringLiteral("/home/u/app.lgx"));
        QCOMPARE(localPackagePath(QStringLiteral("/home/u/app.lgx"), false), QString());
        for (const QString& refused : {QStringLiteral("//server/share/app.lgx"),
                                       QStringLiteral("\\\\server\\share\\app.lgx"),
                                       QStringLiteral("/\\server/app.lgx"),
                                       QStringLiteral("relative/app.lgx"),
                                       QString()}) {
            QCOMPARE(localPackagePath(refused, true), QString());
        }
    }

    void asReplacementProtectsBuiltInsAndDetectsSignerSwitch()
    {
        const auto logosKey = fakeSlhDsaKey(0x11);
        const auto otherKey = fakeSlhDsaKey(0x22);
        LogosKeys logos;
        logos.public_keys.push_back(logosKey);

        Package builtIn;
        builtIn.name = "main_ui";
        builtIn.status = Status::Trusted;
        builtIn.signer_public_key = otherKey;
        const Package rBuiltIn = asReplacement(builtIn, {}, {}, logos);
        QCOMPARE(rBuiltIn.status, Status::Invalid);
        QVERIFY(rBuiltIn.built_in);

        Package swap;
        swap.name = "wallet_ui";
        swap.status = Status::Trusted;
        swap.signer_public_key = otherKey;
        const QVariantMap existing{
            {QStringLiteral("installType"), QStringLiteral("user")},
            {QStringLiteral("signerPublicKey"), encodePublicKeyHex(logosKey)},
        };
        const Package rSwap = asReplacement(swap, existing, {}, logos);
        QCOMPARE(rSwap.replaces_signed_by, logosKey);
    }

    void consentDialogModelSeparatesAuthenticatedFactsFromClaims()
    {
        const auto key = fakeSlhDsaKey(0x42);
        TrustDocument doc;
        doc.revision = 1;
        TrustAnchor a;
        const std::string kidStr = "alice-key";
        a.kid.assign(kidStr.begin(), kidStr.end());
        a.public_key = key;
        a.packages = {"storage_ui"};
        a.display_name = "Alice Dev";
        doc.anchors.push_back(a);

        Package pkg;
        pkg.name = "storage_ui";
        pkg.version = "1.0.0";
        pkg.status = Status::Trusted;
        pkg.signer_kid = a.kid;
        pkg.signer_public_key = key;

        const QVariantMap model = buildConsentDialogModel(
            pkg, {}, doc, QString(), QStringLiteral("Fake Logos Claim"), QStringLiteral("Desc"));
        QVERIFY(model.contains(QStringLiteral("authenticatedFacts")));
        QVERIFY(model.contains(QStringLiteral("untrustedPublisherClaims")));
        const QVariantMap facts = model.value(QStringLiteral("authenticatedFacts")).toMap();
        const QVariantMap claims = model.value(QStringLiteral("untrustedPublisherClaims")).toMap();
        QCOMPARE(facts.value(QStringLiteral("packageName")).toString(), QStringLiteral("storage_ui"));
        QCOMPARE(claims.value(QStringLiteral("claimedDisplayName")).toString(), QStringLiteral("Fake Logos Claim"));
    }
};

QTEST_GUILESS_MAIN(InstallTrustTest)
#include "install_trust_test.moc"
