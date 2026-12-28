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
    // Fable's F7 on 70b4d0a: the sheet for a package that is not installed yet shows the signer the
    // Package Manager's inspection verified, named as the keyring names it. Planted control: the
    // same key unknown to the keyring is shown by its fingerprint, with no publisher name.
    void inspectedSignerIsNamedByTheKeyring()
    {
        const auto key = fakeSlhDsaKey(0x5C);
        const QByteArray bytes(reinterpret_cast<const char*>(key.data()), static_cast<int>(key.size()));
        TrustDocument keyring;
        TrustAnchor anchor;
        anchor.kid = {'a', 'p', 'p', 's'};
        anchor.public_key = key;
        anchor.packages = {"chat_ui"};
        anchor.display_name = "Chat Makers";
        keyring.anchors.push_back(anchor);
        const LogosKeys noLogos;

        const QVariantMap v = inspectedSignerVerdict(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), bytes,
                                                     keyring, noLogos);
        QCOMPARE(v.value(QStringLiteral("status")).toString(), QString::fromStdString(statusName(Status::Trusted)));
        QCOMPARE(v.value(QStringLiteral("publisher")).toString(), QStringLiteral("Chat Makers"));
        QCOMPARE(v.value(QStringLiteral("signerPublicKey")).toString(), encodePublicKeyHex(key));
        QCOMPARE(v.value(QStringLiteral("version")).toString(), QStringLiteral("1.2.0"));

        const QVariantMap unknown = inspectedSignerVerdict(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"), bytes,
                                                           TrustDocument{}, noLogos);
        QVERIFY(!unknown.value(QStringLiteral("publisher")).toString().contains(QStringLiteral("Chat Makers")));
        QVERIFY(unknown.value(QStringLiteral("publisher")).toString().startsWith(QStringLiteral("key ")));
        QCOMPARE(unknown.value(QStringLiteral("signerFingerprint")).toString(), v.value(QStringLiteral("signerFingerprint")).toString());

        // A key of the wrong size is not shown as trusted.
        const QVariantMap bad = inspectedSignerVerdict(QStringLiteral("chat_ui"), QStringLiteral("1.2.0"),
                                                       bytes.left(20), keyring, noLogos);
        QCOMPARE(bad.value(QStringLiteral("status")).toString(), QString::fromStdString(statusName(Status::Unknown)));
        QVERIFY(bad.value(QStringLiteral("publisher")).toString().isEmpty());
    }

    void decodeAndFingerprintSlhDsa192sKey()
    {
        const auto key = fakeSlhDsaKey(0xAB);
        const QString hex = encodePublicKeyHex(key);
        QCOMPARE(hex.size(), static_cast<int>(kSlhDsa192sPublicKeyBytes * 2));
        QCOMPARE(decodePublicKey(hex), key);
        QCOMPARE(decodePublicKey(QStringLiteral("0x") + hex), key);
        QVERIFY(!fingerprintOfKey(hex).isEmpty());
        // The key of nix/catalogue/test.pub, with the fingerprint that make-catalogue.sh writes for it [G1479].
        QCOMPARE(fingerprintOfKey(QStringLiteral("ed48fc1db60ea81753c085d8284cd9e770561b5b367f8112"
                                                 "a32e03e8221ece066932cc688681a449fb6be14e2cf38164")),
                 QStringLiteral("4DC4 C845 7572 E87C"));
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
