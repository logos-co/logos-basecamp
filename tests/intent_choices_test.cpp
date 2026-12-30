// srcdeps: IntentChoices.cpp
//
// Remembered chooser answers (#612): which rule routes a request and when one
// stops applying. Persistence is checked through a second store over the same
// file, as a restart reads it.
//
// Who an app is beyond its name comes from a map here: in Basecamp it is its
// publisher, or for an unsigned package its exact build
// (logos::trust::installedIdentity(), tested in install_trust_test.cpp).

#include "../app/IntentChoices.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QTemporaryDir>
#include <QTest>

namespace {

// Who each installed app is; a name not in it is not installed.
struct Installed {
    QHash<QString, QString> who{{"chat_ui", "key:alice"},
                                {"notes_ui", "key:alice"},
                                {"wallet_a", "logos"},
                                {"wallet_b", "key:bob"},
                                {"wallet_c", "build:c1"}};
    IntentChoices::IdentityOf identity() const
    {
        return [this](const QString& name) { return who.value(name); };
    }
};

// While it lives the rules file can't be written: a folder is where it goes.
// The file itself waits beside it, and is back afterwards as it was.
struct Unwritable {
    explicit Unwritable(QString file) : path(std::move(file)), aside(path + ".aside")
    {
        ready = QFile::rename(path, aside) && QDir().mkdir(path);
    }
    ~Unwritable()
    {
        QDir().rmdir(path);
        QFile::rename(aside, path);
    }
    Q_DISABLE_COPY(Unwritable)
    const QString path;
    const QString aside;
    bool ready = false;
};

} // namespace

class IntentChoicesTest : public QObject {
    Q_OBJECT

private slots:
    void noRuleOpensTheChooser()
    {
        Installed installed;
        IntentChoices choices;
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QString());
    }

    void requesterRuleBeatsAnyApp()
    {
        Installed installed;
        IntentChoices choices;
        QVERIFY(choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a", installed.identity()));
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
        const QStringList offered{"wallet_a", "wallet_b"};
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", offered, installed.identity()),
                 QStringLiteral("wallet_b"));
        QCOMPARE(choices.providerFor("wallet.send", "notes_ui", offered, installed.identity()),
                 QStringLiteral("wallet_a"));
        // Another intent is untouched.
        QCOMPARE(choices.providerFor("wallet.sign", "chat_ui", offered, installed.identity()), QString());
    }

    void appliesOnlyToAnOfferedProvider()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        // wallet_b no longer installed or no longer declares it: the chooser.
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a"}, installed.identity()), QString());
        // An "any app" rule still applies when the requester's own can't.
        choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a", installed.identity());
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a"}, installed.identity()),
                 QStringLiteral("wallet_a"));
    }

    void rememberReplacesAndRevokeRemoves()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity());
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        QCOMPARE(choices.rules().size(), 1);
        QCOMPARE(choices.rules().first().provider, QStringLiteral("wallet_b"));
        QVERIFY(choices.revoke("wallet.send", "chat_ui"));
        QVERIFY(!choices.revoke("wallet.send", "chat_ui"));
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_b"}, installed.identity()), QString());
    }

    // Settings' "Revoke all": nothing is remembered after it, on disk too.
    void revokeAllRemovesEveryRule()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        {
            IntentChoices choices(path);
            choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
            choices.remember("wallet.sign", IntentChoices::kAnyApp, "wallet_a", installed.identity());
            QVERIFY(choices.revokeAll());
            QVERIFY(choices.rules().isEmpty());
            QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_b"}, installed.identity()),
                     QString());
            QVERIFY(!choices.revokeAll());
        }
        QVERIFY(IntentChoices(path).rules().isEmpty());
    }

    // Settings lists the rules as they are: told after every change, by
    // whatever made it, and not when nothing changed.
    void everyChangeIsToldAndNothingElse()
    {
        Installed installed;
        IntentChoices choices;
        int told = 0;
        choices.setOnChanged([&told]() { ++told; });
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
        QCOMPARE(told, 1);
        // Another answer in its place is one change, not a revoke and a choice.
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
        QCOMPARE(told, 2);
        QCOMPARE(choices.rules().size(), 1);
        // One that can't be kept still takes the old one away.
        QVERIFY(!choices.remember("wallet.send", "chat_ui", "not_installed", installed.identity()));
        QCOMPARE(told, 3);
        QVERIFY(choices.rules().isEmpty());
        QVERIFY(!choices.remember("wallet.send", "chat_ui", "not_installed", installed.identity()));
        QCOMPARE(told, 3);

        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
        choices.remember("wallet.sign", "chat_ui", "wallet_a", installed.identity());
        choices.remember("wallet.pay", "chat_ui", "wallet_a", installed.identity());

        // Nothing to change: nothing told.
        told = 0;
        QVERIFY(!choices.revoke("wallet.send", "notes_ui"));
        QVERIFY(!choices.forget("notes_ui"));
        QVERIFY(!choices.dropUndeclared([](const QString&) { return std::optional<QStringList>(); }));
        QCOMPARE(told, 0);

        QVERIFY(choices.revoke("wallet.send", "chat_ui"));
        QCOMPARE(told, 1);
        QVERIFY(choices.dropUndeclared([](const QString&) { return std::optional<QStringList>({"wallet.pay"}); }));
        QCOMPARE(told, 2);
        QVERIFY(choices.forget("wallet_a"));
        QCOMPARE(told, 3);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
        told = 0;
        QVERIFY(choices.revokeAll());
        QCOMPARE(told, 1);
        QVERIFY(!choices.revokeAll());
        QCOMPARE(told, 1);
    }

    void anIncompleteChoiceIsNotKept()
    {
        Installed installed;
        IntentChoices choices;
        QVERIFY(!choices.remember("", "chat_ui", "wallet_a", installed.identity()));
        QVERIFY(!choices.remember("wallet.send", "", "wallet_a", installed.identity()));
        QVERIFY(!choices.remember("wallet.send", "chat_ui", "", installed.identity()));
        QVERIFY(choices.rules().isEmpty());
    }

    // Who either side is, kept with the rule. An app that can't be told apart
    // from another package under its name gets nothing remembered for it.
    void aChoiceIsKeptOnlyWithWhoBothSidesAre()
    {
        Installed installed;
        installed.who.remove("chat_ui");     // not read yet
        installed.who.remove("wallet_c");
        IntentChoices choices;
        QVERIFY(!choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
        QVERIFY(!choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_c", installed.identity()));
        QVERIFY(choices.rules().isEmpty());
        // "Any app" holds to the provider alone.
        QVERIFY(choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_b", installed.identity()));
        QCOMPARE(choices.rules().first().requesterId, QString());
        QCOMPARE(choices.rules().first().providerId, QStringLiteral("key:bob"));
    }

    // The person answered the apps the chooser showed them. One that changed
    // while it was open (an install finishing, a name taken back) isn't the
    // one they saw: nothing is remembered for it. Nor for one that couldn't
    // be told when it came up and can now.
    void aChoiceIsNotKeptForAnAppThatChangedWhileTheChooserWasOpen()
    {
        Installed installed;
        installed.who.remove("wallet_c");    // not read yet when shown
        const IntentChoices::Parties shown = IntentChoices::whoTheyAre(
            {"chat_ui", "wallet_a", "wallet_b", "wallet_c"}, installed.identity());
        installed.who["wallet_b"] = "key:mallory";
        installed.who["wallet_c"] = "build:c1";
        const auto asShown = IntentChoices::stillWhoTheyWere(shown, installed.identity());

        IntentChoices choices;
        QVERIFY(!choices.remember("wallet.send", "chat_ui", "wallet_b", asShown));
        QVERIFY(!choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_b", asShown));
        QVERIFY(!choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_c", asShown));
        QVERIFY(choices.rules().isEmpty());

        // The requester changed: "this app" isn't the one that asked.
        installed.who["chat_ui"] = "build:x2";
        QVERIFY(!choices.remember("wallet.send", "chat_ui", "wallet_a", asShown));
        QVERIFY(choices.rules().isEmpty());

        // Unchanged: kept, held to who it was.
        QVERIFY(choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a", asShown));
        QCOMPARE(choices.rules().first().providerId, QStringLiteral("logos"));
    }

    // Another package under the provider's name, signed by someone else or an
    // unsigned build that isn't the one chosen: the chooser, as for a
    // provider never chosen.
    void anotherProviderUnderTheSameNameGetsTheChooser()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        choices.remember("wallet.sign", IntentChoices::kAnyApp, "wallet_c", installed.identity());
        installed.who["wallet_b"] = "key:mallory";
        installed.who["wallet_c"] = "build:c2";
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QString());
        QCOMPARE(choices.providerFor("wallet.sign", "chat_ui", {"wallet_c"}, installed.identity()), QString());
        // Not read yet is no better.
        installed.who.remove("wallet_b");
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QString());
    }

    // An update from the same publisher is the same app, on either side.
    void anUpdateFromTheSamePublisherKeepsTheRule()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        // Both updated: new builds, the same keys.
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QStringLiteral("wallet_b"));
    }

    // An app updates by being uninstalled, then installed: in between it is
    // neither offered nor known, and nothing forgets it (forget() is for an
    // uninstall the person asked for). Its rule is there for it after.
    void aRuleSurvivesAnUninstallFollowedByAnInstall()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());

        const QString wallet = installed.who.take("wallet_b");   // uninstalled
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a"}, installed.identity()), QString());
        QCOMPARE(choices.rules().size(), 1);

        installed.who.insert("wallet_b", wallet);                 // installed again
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QStringLiteral("wallet_b"));
        QCOMPARE(IntentChoices(path).providerFor("wallet.send", "chat_ui", {"wallet_b"}, installed.identity()),
                 QStringLiteral("wallet_b"));
    }

    // #612: the person uninstalled an app (not an update's uninstall, which
    // keeps its rules, above): every rule naming it goes, on either side.
    void anUninstallForgetsTheAppOnEitherSide()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        choices.remember("wallet.sign", IntentChoices::kAnyApp, "wallet_b", installed.identity());
        choices.remember("wallet.send", "notes_ui", "wallet_a", installed.identity());
        choices.remember("chat.open", IntentChoices::kAnyApp, "chat_ui", installed.identity());

        QVERIFY(choices.forget("chat_ui"));
        QCOMPARE(choices.rules().size(), 2);
        QVERIFY(choices.forget("wallet_b"));
        QCOMPARE(choices.rules().size(), 1);
        QCOMPARE(choices.rules().first().provider, QStringLiteral("wallet_a"));
        QVERIFY(!choices.forget("wallet_b"));
        QCOMPARE(IntentChoices(path).rules().size(), 1);
    }

    // Installed again after an uninstall, by the same publisher: the chooser,
    // as for an app never chosen.
    void reinstalledAfterAnUninstallItIsAskedAgain()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        const QString wallet = installed.who.take("wallet_b");
        choices.forget("wallet_b");
        installed.who.insert("wallet_b", wallet);
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QString());
    }

    // #612: a provider that no longer declares the intent loses its rule for
    // it. One that is missing (mid-update, its folder moved) or whose
    // declaration can't be read keeps it.
    void aProviderThatNoLongerDeclaresTheIntentLosesItsRule()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        choices.remember("wallet.sign", IntentChoices::kAnyApp, "wallet_b", installed.identity());
        choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a", installed.identity());
        choices.remember("wallet.send", "notes_ui", "wallet_c", installed.identity());
        choices.remember("chat.open", IntentChoices::kAnyApp, "chat_ui", installed.identity());

        const QHash<QString, QStringList> declared{{"wallet_b", {"wallet.sign"}},   // dropped wallet.send
                                                   {"chat_ui", {}}};                // declares nothing now
        // wallet_a missing, wallet_c unreadable: neither can be told.
        const auto declaredBy = [&](const QString& provider) -> std::optional<QStringList> {
            if (!declared.contains(provider)) return std::nullopt;
            return declared.value(provider);
        };
        QVERIFY(choices.dropUndeclared(declaredBy));
        QCOMPARE(choices.rules().size(), 3);
        for (const IntentChoices::Rule& rule : choices.rules())
            QVERIFY2(!(rule.provider == "wallet_b" && rule.intent == "wallet.send") && rule.provider != "chat_ui",
                     qPrintable(rule.provider + " " + rule.intent));
        QVERIFY(!choices.dropUndeclared(declaredBy));
        QCOMPARE(IntentChoices(path).rules().size(), 3);
    }

    // The requester uninstalled, and a new app installed under its name by
    // someone else: "Always for this app" was said of the other one.
    void anUninstalledRequestersRuleDoesNotPassToANewAppWithItsName()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        installed.who["chat_ui"] = "key:mallory";
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QString());
        installed.who["chat_ui"] = "build:x1";
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QString());
        // Any app's rule is any app's.
        choices.remember("wallet.send", IntentChoices::kAnyApp, "wallet_a", installed.identity());
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"}, installed.identity()),
                 QStringLiteral("wallet_a"));
    }

    void aNewProviderInheritsNothing()
    {
        Installed installed;
        IntentChoices choices;
        choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_c"}, installed.identity()),
                 QString());
    }

    void survivesARestart()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("profile/intent-choices.json");
        {
            IntentChoices choices(path);
            choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity());
        }
        IntentChoices again(path);
        QCOMPARE(again.providerFor("wallet.send", "chat_ui", {"wallet_b"}, installed.identity()),
                 QStringLiteral("wallet_b"));
        QCOMPARE(again.rules().first().requesterId, QStringLiteral("key:alice"));
        QCOMPARE(again.rules().first().providerId, QStringLiteral("key:bob"));
    }

    // A revoke that can't be saved still holds for this session, and
    // unsaved() says how many choices a restart changes: one here, all three
    // once the rest go too. A save that works writes them all.
    void unsavedRevokesAreCounted()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("profile/intent-choices.json");
        {
            IntentChoices choices(path);
            QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
            QVERIFY(choices.remember("wallet.sign", "chat_ui", "wallet_a", installed.identity()));
            QVERIFY(choices.remember("wallet.sign", IntentChoices::kAnyApp, "wallet_a", installed.identity()));
            QCOMPARE(choices.unsaved(), 0);
        }
        // Saved in an earlier run: what the file holds is known from reading it.
        IntentChoices choices(path);
        QCOMPARE(choices.unsaved(), 0);
        // Settings reads it when told of a change: by then the save has run.
        int told = -1;
        choices.setOnChanged([&]() { told = choices.unsaved(); });
        {
            const Unwritable unwritable(path);
            QVERIFY(unwritable.ready);
            QVERIFY(choices.revoke("wallet.send", "chat_ui"));
            QCOMPARE(choices.unsaved(), 1);
            QCOMPARE(told, 1);
            QCOMPARE(choices.providerFor("wallet.send", "chat_ui", {"wallet_b"}, installed.identity()), QString());
            QVERIFY(choices.revokeAll());
            QCOMPARE(choices.unsaved(), 3);
        }
        QCOMPARE(IntentChoices(path).rules().size(), 3);

        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
        QCOMPARE(choices.unsaved(), 0);
        QCOMPARE(told, 0);
        QCOMPARE(IntentChoices(path).rules().size(), 1);
    }

    // A choice in the place of another, not saved: the file still has the first,
    // and that one answers after a restart.
    void anUnsavedReplacementIsCounted()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
        {
            const Unwritable unwritable(path);
            QVERIFY(unwritable.ready);
            QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
            QCOMPARE(choices.unsaved(), 1);
        }
        QCOMPARE(IntentChoices(path).providerFor("wallet.send", "chat_ui", {"wallet_a", "wallet_b"},
                                                 installed.identity()),
                 QStringLiteral("wallet_b"));
    }

    // The same provider's name, but another package under it: a restart brings
    // back a rule held to the one before, which doesn't answer for this one.
    void anUnsavedChoiceOfAnotherBuildIsCounted()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_c", installed.identity()));
        installed.who["wallet_c"] = "build:c2";
        const Unwritable unwritable(path);
        QVERIFY(unwritable.ready);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_c", installed.identity()));
        QCOMPARE(choices.unsaved(), 1);
    }

    // Counted by what a restart changes, not by how often a save failed: a new
    // choice is gone after it, a revoked one back. Not a revoke that was saved,
    // whatever fails after it, nor a choice made and taken back since, nor one
    // revoked and made again.
    void onlyWhatARestartChangesIsCounted()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
        QVERIFY(choices.remember("wallet.pay", "chat_ui", "wallet_a", installed.identity()));
        QVERIFY(choices.revoke("wallet.pay", "chat_ui"));
        {
            const Unwritable unwritable(path);
            QVERIFY(unwritable.ready);
            QVERIFY(choices.remember("wallet.sign", "chat_ui", "wallet_a", installed.identity()));
            QCOMPARE(choices.unsaved(), 1);
            QVERIFY(choices.revoke("wallet.sign", "chat_ui"));
            QCOMPARE(choices.unsaved(), 0);

            QVERIFY(choices.revoke("wallet.send", "chat_ui"));
            QCOMPARE(choices.unsaved(), 1);
            QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
            QCOMPARE(choices.unsaved(), 0);

            // Another provider in its place, and that one revoked: one choice
            // still, however often it changed.
            QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
            QVERIFY(choices.revoke("wallet.send", "chat_ui"));
            QCOMPARE(choices.unsaved(), 1);
            QVERIFY(choices.remember("wallet.sign", "chat_ui", "wallet_a", installed.identity()));
            QCOMPARE(choices.unsaved(), 2);
        }
        QCOMPARE(IntentChoices(path).rules().size(), 1);
        QCOMPARE(IntentChoices(path).rules().first().provider, QStringLiteral("wallet_a"));
    }

    // The list emptied, but not in the file: Revoke all still has something to
    // do, and once the file can be written it does it. After that it hasn't.
    void revokeAllSavesAnEmptiedList()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
        int told = 0;
        {
            const Unwritable unwritable(path);
            QVERIFY(unwritable.ready);
            QVERIFY(choices.revoke("wallet.send", "chat_ui"));
            choices.setOnChanged([&told]() { ++told; });
            QVERIFY(choices.revokeAll());
            QCOMPARE(choices.unsaved(), 1);
        }
        QVERIFY(choices.revokeAll());
        QCOMPARE(choices.unsaved(), 0);
        QCOMPARE(told, 2);
        QCOMPARE(IntentChoices(path).rules().size(), 0);
        QVERIFY(!choices.revokeAll());
        QCOMPARE(told, 2);
    }

    // Whatever took them out: an uninstall's are in the file too.
    void anUnsavedUninstallIsCounted()
    {
        Installed installed;
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        IntentChoices choices(path);
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_a", installed.identity()));
        const Unwritable unwritable(path);
        QVERIFY(unwritable.ready);
        QVERIFY(choices.forget("wallet_a"));
        QCOMPARE(choices.unsaved(), 1);
    }

    // With no file to keep them in, there is nothing to save.
    void withNoFileNothingIsUnsaved()
    {
        Installed installed;
        IntentChoices choices;
        QVERIFY(choices.remember("wallet.send", "chat_ui", "wallet_b", installed.identity()));
        QVERIFY(choices.revokeAll());
        QCOMPARE(choices.unsaved(), 0);
    }

    // A hand-edited file never yields a rule that names no provider, no
    // intent, or nobody to hold either side to: such a rule would answer for
    // nobody, for everything, or for whoever takes a name.
    void aBadRuleOnDiskIsDropped()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("intent-choices.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"rules":[
            {"intent":"wallet.send","requester":"*","provider":"","providerId":"key:bob"},
            {"intent":"","requester":"chat_ui","requesterId":"key:alice","provider":"wallet_a","providerId":"logos"},
            {"intent":"wallet.sign","requester":"","provider":"wallet_a","providerId":"logos"},
            {"intent":"wallet.sign","requester":"chat_ui","provider":"wallet_a","providerId":"logos"},
            {"intent":"wallet.sign","requester":"*","provider":"wallet_a"},
            {"intent":"wallet.sign","requester":"chat_ui","requesterId":"key:alice","provider":"wallet_a","providerId":"logos"}
        ]})");
        file.close();
        IntentChoices edited(path);
        QCOMPARE(edited.rules().size(), 1);
        QCOMPARE(edited.rules().first().intent, QStringLiteral("wallet.sign"));
        QCOMPARE(edited.rules().first().requesterId, QStringLiteral("key:alice"));
    }
};

QTEST_GUILESS_MAIN(IntentChoicesTest)
#include "intent_choices_test.moc"
