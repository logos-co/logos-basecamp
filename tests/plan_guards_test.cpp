// What stops a confirmation going ahead on what it wasn't planned over: a
// read of the installed packages that failed (FreshReads), a plan approved
// for later whose packages or their dependents changed since (PlanBasis),
// and which app is on screen (isFrontmost). From basecamp#578's review.

#include "utils/FreshReads.h"
#include "utils/Frontmost.h"
#include "utils/PlanBasis.h"

#include <QTest>

using namespace logos;

class TestPlanGuards : public QObject {
    Q_OBJECT

private slots:
    // A read that failed is no answer: what waited for it plans nothing. It
    // used to go on with what was known before.
    void aFailedReadIsNoAnswer()
    {
        FreshReads reads;
        QList<bool> answers;
        int generation = 0;
        reads.afterNext([&] { generation = reads.begin(); return true; },
                        [&](bool read) { answers << read; });
        QVERIFY(answers.isEmpty());
        reads.done(generation, false);
        QCOMPARE(answers, QList<bool>{false});
    }

    void noReadThatCanStartIsNoAnswer()
    {
        FreshReads reads;
        QList<bool> answers;
        reads.afterNext([] { return false; }, [&](bool read) { answers << read; });
        QCOMPARE(answers, QList<bool>{false});
    }

    // Only a read started after the request answers it; a newer one wins.
    void onlyANewerReadAnswers()
    {
        FreshReads reads;
        const int before = reads.begin();
        QList<bool> answers;
        int mine = 0;
        reads.afterNext([&] { mine = reads.begin(); return true; },
                        [&](bool read) { answers << read; });
        reads.done(before, true);
        QVERIFY(answers.isEmpty());
        const int newer = reads.begin();
        reads.done(mine, true);
        QVERIFY(answers.isEmpty());
        reads.done(newer, true);
        QCOMPARE(answers, QList<bool>{true});
    }

    void aPlanGoesAheadOnlyOverWhatItWasPlannedOn()
    {
        planbasis::Basis basis;
        basis.releases = {{"app", ""}, {"lib", "1.0\x01h1"}};
        basis.dependents = {{"lib", {"other_app"}}};
        QHash<QString, QString> releases = basis.releases;
        QHash<QString, QStringList> dependents{{"lib", {"other_app"}}};
        const auto release = [&](const QString& n) { return releases.value(n); };
        const auto dependentsOf = [&](const QString& n) { return dependents.value(n); };
        QCOMPARE(planbasis::changed(basis, release, dependentsOf), QString());

        releases["app"] = "0.9\x01h0";
        QCOMPARE(planbasis::changed(basis, release, dependentsOf), QStringLiteral("app"));
        releases["app"] = "";

        // Something installed since that depends on what the plan replaces.
        dependents["lib"] << "new_app";
        QCOMPARE(planbasis::changed(basis, release, dependentsOf), QStringLiteral("lib"));
        // One gone is no news to the person.
        dependents["lib"] = {};
        QCOMPARE(planbasis::changed(basis, release, dependentsOf), QString());
    }

    // Two apps queued behind an install both need `lib`, not installed yet.
    // The first brings it at the release and signer the second's plan
    // brings, which leaves that plan as approved. It used to be asked about
    // again.
    void aPackageBroughtAsPlannedLeavesThePlanAsApproved()
    {
        planbasis::Basis basis;
        basis.releases = {{"app", ""}, {"lib", ""}, {"old", "1.0\x01h1"}, {"app_backend", "1.0\x01hb"},
                          {"plain", ""}};
        const QVariantList plan{
            QVariantMap{{"name", "app"}, {"version", "1.0"}, {"rootHash", "ha"}, {"signer", "did:a"}},
            QVariantMap{{"name", "lib"}, {"version", "1.0"}, {"rootHash", "hl"}, {"signer", "did:a"}},
            QVariantMap{{"name", "old"}, {"version", "2.0"}, {"rootHash", "h2"}, {"signer", "did:a"}},
            QVariantMap{{"name", "plain"}, {"version", "1.0"}, {"rootHash", "hp"}, {"sha256", "f00d"}},
        };
        basis.planned = planbasis::plannedOf("app", plan);
        // Neither the package asked for nor an unsigned one.
        QCOMPARE(basis.planned, (QHash<QString, QString>{{"lib", "1.0\x01hl\x01" "did:a"},
                                                         {"old", "2.0\x01h2\x01" "did:a"}}));
        basis.dependents = {{"old", {"other_app"}}};
        QHash<QString, QString> releases = basis.releases;
        QHash<QString, QString> signers;
        QHash<QString, QStringList> dependents{{"old", {"other_app"}}};
        const auto release = [&](const QString& n) { return releases.value(n); };
        const auto dependentsOf = [&](const QString& n) { return dependents.value(n); };
        const auto signedRelease = [&](const QString& n) {
            return releases.value(n).isEmpty() || signers.value(n).isEmpty()
                ? QString() : releases.value(n) + "\x01" + signers.value(n);
        };
        const auto changed = [&] { return planbasis::changed(basis, release, dependentsOf, signedRelease); };

        releases["lib"] = "1.0\x01hl";
        signers["lib"] = "did:a";
        QCOMPARE(changed(), QString());
        // Another signer, another build or another version is not what was approved.
        signers["lib"] = "did:b";
        QCOMPARE(changed(), QStringLiteral("lib"));
        signers["lib"] = "";
        QCOMPARE(changed(), QStringLiteral("lib"));
        signers["lib"] = "did:a";
        releases["lib"] = "1.0\x01hx";
        QCOMPARE(changed(), QStringLiteral("lib"));
        releases["lib"] = "1.1\x01hl";
        QCOMPARE(changed(), QStringLiteral("lib"));
        releases["lib"] = "1.0\x01hl";
        // Without a reader of what is on disk, nothing counts as planned.
        QCOMPARE(planbasis::changed(basis, release, dependentsOf), QStringLiteral("lib"));

        // What it replaces, brought as it brings it: it replaces nothing
        // there now, so what runs on it since is no news.
        dependents["old"] << "new_app";
        QCOMPARE(changed(), QStringLiteral("old"));
        releases["old"] = "2.0\x01h2";
        signers["old"] = "did:a";
        QCOMPARE(changed(), QString());
        // Removed since, it is not as planned.
        releases["old"] = "";
        QCOMPARE(changed(), QStringLiteral("old"));
        releases["old"] = "2.0\x01h2";

        // The package asked for, on disk at the release it brings, is still
        // asked about again: an upgrade closes what runs on it anyway.
        releases["app"] = "1.0\x01ha";
        signers["app"] = "did:a";
        QCOMPARE(changed(), QStringLiteral("app"));
        releases["app"] = "";

        // Unsigned, on disk at the release it brings: asked again.
        releases["plain"] = "1.0\x01hp";
        QCOMPARE(changed(), QStringLiteral("plain"));
        releases["plain"] = "";

        // Installed when it was approved, with no row of its own, and removed since.
        releases["app_backend"] = "";
        QCOMPARE(changed(), QStringLiteral("app_backend"));
    }

    // A section app is on screen when its section is, whatever workspace app
    // was shown last. It used to need to be that app too, so App Manager's
    // section never counted as App Manager being on screen.
    void aSectionAppIsFrontmostWhenItsSectionIs()
    {
        const int workspace = 0, apps = 1;
        QVERIFY(isFrontmost("app_manager_ui", apps, apps, workspace, "wallet_ui"));
        QVERIFY(isFrontmost("app_manager_ui", apps, apps, workspace, ""));
        QVERIFY(!isFrontmost("app_manager_ui", apps, workspace, workspace, "app_manager_ui"));
        QVERIFY(isFrontmost("wallet_ui", -1, workspace, workspace, "wallet_ui"));
        QVERIFY(!isFrontmost("wallet_ui", -1, apps, workspace, "wallet_ui"));
        QVERIFY(!isFrontmost("wallet_ui", -1, workspace, workspace, "chat_ui"));
        QVERIFY(!isFrontmost("", -1, workspace, workspace, ""));
    }
};

QTEST_GUILESS_MAIN(TestPlanGuards)
#include "plan_guards_test.moc"
