// srcdeps: IntentChoices.cpp
//
// Remembered chooser answers (#612): which rule routes a request and when one
// stops applying. Persistence is checked through a second store over the same
// file, as a restart reads it.

#include "../app/IntentChoices.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

class IntentChoicesTest : public QObject {
    Q_OBJECT

private slots:
    void noRuleOpensTheChooser()
    {
        IntentChoices choices;
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}), QString());
    }

    void requesterRuleBeatsAnyApp()
    {
        IntentChoices choices;
        choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a");
        choices.remember("wallet.send", "chat_ui", "wallet_b");
        const QStringList offered{"wallet_a", "wallet_b"};
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", offered), QStringLiteral("wallet_b"));
        QCOMPARE(choices.providerFor("wallet.send", "notes_ui", offered), QStringLiteral("wallet_a"));
        // Another intent is untouched.
        QCOMPARE(choices.providerFor("wallet.sign", "chat_ui", offered), QString());
    }

    void appliesOnlyToAnOfferedProvider()
    {
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b");
        // wallet_b no longer installed or no longer declares it: the chooser.
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a"}), QString());
        // An "any app" rule still applies when the requester's own can't.
        choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a");
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a"}), QStringLiteral("wallet_a"));
    }

    void rememberReplacesAndRevokeRemoves()
    {
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_a");
        choices.remember("wallet.send", "chat_ui", "wallet_b");
        QCOMPARE(choices.rules().size(), 1);
        QCOMPARE(choices.rules().first().provider, QStringLiteral("wallet_b"));
        QVERIFY(choices.revoke("wallet.send", "chat_ui"));
        QVERIFY(!choices.revoke("wallet.send", "chat_ui"));
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_b"}), QString());
    }

    void anIncompleteChoiceIsNotKept()
    {
        IntentChoices choices;
        choices.remember("", "chat_ui", "wallet_a");
        choices.remember("wallet.send", "", "wallet_a");
        choices.remember("wallet.send", "chat_ui", "");
        QVERIFY(choices.rules().isEmpty());
    }

    void pruneDropsUninstalledAndUndeclared()
    {
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_a");      // uninstalled
        choices.remember("wallet.sign", "chat_ui", "wallet_b");      // no longer declares it
        choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_b");   // still fine
        const int gone = choices.prune([](const QString& provider, const QString& intent) {
            return provider == "wallet_b" && intent == "wallet.send";
        });
        QCOMPARE(gone, 2);
        QCOMPARE(choices.rules().size(), 1);
        // A new provider for the intent inherits nothing.
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_c"}), QString());
    }

    void survivesARestart()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("profile/intent-choices.json");
        {
            IntentChoices choices(path);
            choices.remember("wallet.send", "chat_ui", "wallet_b");
        }
        IntentChoices again(path);
        QCOMPARE(again.providerFor("wallet.send", "chat_ui", {"wallet_b"}), QStringLiteral("wallet_b"));
    }

    // A hand-edited file never yields a rule that names no provider or no
    // intent: such a rule would answer for nobody, or for everything.
    void aBadRuleOnDiskIsDropped()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"rules":[
            {"intent":"wallet.send","requester":"*","provider":""},
            {"intent":"","requester":"chat_ui","provider":"wallet_a"},
            {"intent":"wallet.sign","requester":"","provider":"wallet_a"},
            {"intent":"wallet.sign","requester":"chat_ui","provider":"wallet_a"}
        ]})");
        file.close();
        IntentChoices edited(path);
        QCOMPARE(edited.rules().size(), 1);
        QCOMPARE(edited.rules().first().intent, QStringLiteral("wallet.sign"));
    }
};

QTEST_GUILESS_MAIN(IntentChoicesTest)
#include "intent_choices_test.moc"
