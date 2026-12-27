// srcdeps: links/LinkApprovals.cpp
//
// What a link dialog's click approves (#626): the install dialog is skipped
// only for exactly what that dialog showed, and the approval lives only while
// its batch does. Every way the planned install can differ from what was
// shown must send it to the install dialog.

#include "links/LinkApprovals.h"

#include <QTest>

#include <algorithm>

namespace {

const QString kRepo = QStringLiteral("https://apps.example.org/logos-repo.json");
const QString kKey = QStringLiteral("did:jwk:publisher-a");

QVariantMap row(const QString& name, const QString& version, const QString& hash,
                const QVariantMap& extra = {})
{
    QVariantMap r{{QStringLiteral("name"), name},
                  {QStringLiteral("version"), version},
                  {QStringLiteral("rootHash"), hash},
                  {QStringLiteral("repositoryUrl"), kRepo}};
    for (auto it = extra.cbegin(); it != extra.cend(); ++it) r.insert(it.key(), it.value());
    return r;
}

// The app, signed by a publisher not trusted yet, and its module, unsigned.
QVariantList plan()
{
    return {row(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), QStringLiteral("h1"),
                {{QStringLiteral("signer"), kKey}}),
            row(QStringLiteral("a_module"), QStringLiteral("2.0.0"), QStringLiteral("h2"),
                {{QStringLiteral("sha256"), QStringLiteral("d2")}})};
}

QVariantMap trust()
{
    return {{QStringLiteral("needsPrompt"), true},
            {QStringLiteral("blocked"), false},
            {QStringLiteral("packages"), QVariantList{
                 QVariantMap{{QStringLiteral("name"), QStringLiteral("a_ui")},
                             {QStringLiteral("version"), QStringLiteral("1.0.0")},
                             {QStringLiteral("status"), QStringLiteral("untrusted")},
                             {QStringLiteral("did"), kKey}},
                 QVariantMap{{QStringLiteral("name"), QStringLiteral("a_module")},
                             {QStringLiteral("version"), QStringLiteral("2.0.0")},
                             {QStringLiteral("status"), QStringLiteral("unsigned")}}}},
            {QStringLiteral("publishers"), QVariantList{QVariantMap{{QStringLiteral("did"), kKey}}}}};
}

LinkApprovals::Shown shown()
{
    return {{QStringLiteral("plan"), plan()}, {QStringLiteral("trust"), trust()}};
}

QVariantList changes(const QString& moduleAction = QStringLiteral("install"))
{
    return {QVariantMap{{QStringLiteral("name"), QStringLiteral("a_ui")}, {QStringLiteral("action"), QStringLiteral("install")}},
            QVariantMap{{QStringLiteral("name"), QStringLiteral("a_module")}, {QStringLiteral("action"), moduleAction}},
            QVariantMap{{QStringLiteral("name"), QStringLiteral("have_module")}, {QStringLiteral("action"), QStringLiteral("installed")}}};
}

QVariantMap approval(const QVariantList& rows = plan())
{
    return {{QStringLiteral("plan"), rows}};
}

QVariantList withRow(int i, const QString& key, const QVariant& value)
{
    QVariantList rows = plan();
    QVariantMap r = rows.at(i).toMap();
    if (value.isValid()) r.insert(key, value);
    else r.remove(key);
    rows[i] = r;
    return rows;
}

} // namespace

class TestLinkApprovals : public QObject
{
    Q_OBJECT
private slots:
    void sameAsShownSkipsTheDialog();
    void rowOrderDoesNotMatter();
    void nothingShownAsksAgain();
    void blockedOrOutsideAsksAgain();
    void changingWhatIsInstalledAsksAgain_data();
    void changingWhatIsInstalledAsksAgain();
    void anotherReleaseAsksAgain_data();
    void anotherReleaseAsksAgain();
    void anotherSetOfPackagesAsksAgain();
    void aWarningNotShownAsksAgain();

    void anApprovalHoldsOncePerApp();
    void anApprovalIsForItsRepositoryOnly();
    void revokeEndsTheApproval();
    void aNewApprovalReplacesTheOld();
    void anApprovalEndsAtTheBackstop();
};

void TestLinkApprovals::sameAsShownSkipsTheDialog()
{
    QCOMPARE(LinkApprovals::differs(shown(), changes(), trust(), approval()), QString());
}

void TestLinkApprovals::rowOrderDoesNotMatter()
{
    QVariantList reversed = plan();
    std::reverse(reversed.begin(), reversed.end());
    QCOMPARE(LinkApprovals::differs(shown(), changes(), trust(), approval(reversed)), QString());
}

void TestLinkApprovals::nothingShownAsksAgain()
{
    QCOMPARE(LinkApprovals::differs({}, changes(), trust(), approval()), QStringLiteral("not_shown"));
    LinkApprovals::Shown noTrust = shown();
    noTrust.remove(QStringLiteral("trust"));
    QCOMPARE(LinkApprovals::differs(noTrust, changes(), trust(), approval()), QStringLiteral("not_shown"));
}

void TestLinkApprovals::blockedOrOutsideAsksAgain()
{
    QVariantMap blocked = trust();
    blocked.insert(QStringLiteral("blocked"), true);
    QCOMPARE(LinkApprovals::differs(shown(), changes(), blocked, approval()), QStringLiteral("blocked"));
    QVariantMap outside = trust();
    outside.insert(QStringLiteral("outsideDependencies"), QVariantList{QStringLiteral("elsewhere_module")});
    QCOMPARE(LinkApprovals::differs(shown(), changes(), outside, approval()), QStringLiteral("outside"));
}

void TestLinkApprovals::changingWhatIsInstalledAsksAgain_data()
{
    QTest::addColumn<QString>("action");
    // App Manager installs dependencies at their newest release: one the
    // dialog listed as installed can be upgraded, replaced or re-fetched.
    QTest::newRow("upgrade") << QStringLiteral("upgrade");
    QTest::newRow("downgrade") << QStringLiteral("downgrade");
    QTest::newRow("reinstall") << QStringLiteral("reinstall");
    QTest::newRow("unresolved") << QStringLiteral("error");
    QTest::newRow("unknown word") << QStringLiteral("replace");
}

void TestLinkApprovals::changingWhatIsInstalledAsksAgain()
{
    QFETCH(QString, action);
    QCOMPARE(LinkApprovals::differs(shown(), changes(action), trust(), approval()), QStringLiteral("action"));
}

void TestLinkApprovals::anotherReleaseAsksAgain_data()
{
    QTest::addColumn<QVariantList>("rows");
    QTest::newRow("another version") << withRow(0, QStringLiteral("version"), QStringLiteral("1.1.0"));
    QTest::newRow("another root hash") << withRow(0, QStringLiteral("rootHash"), QStringLiteral("h9"));
    // An honest repository with both indexUrl and indexUrls, or one whose
    // includes merge another catalogue under its URL.
    QTest::newRow("another repository") << withRow(1, QStringLiteral("repositoryUrl"),
                                                   QStringLiteral("https://other.example.org/logos-repo.json"));
    QTest::newRow("another signer") << withRow(0, QStringLiteral("signer"), QStringLiteral("did:jwk:publisher-b"));
    QTest::newRow("signed shown, unsigned now") << withRow(0, QStringLiteral("signer"), QVariant());
    QTest::newRow("another digest") << withRow(1, QStringLiteral("sha256"), QStringLiteral("d9"));
    QTest::newRow("an optional package") << withRow(1, QStringLiteral("optional"), true);
}

void TestLinkApprovals::anotherReleaseAsksAgain()
{
    QFETCH(QVariantList, rows);
    QCOMPARE(LinkApprovals::differs(shown(), changes(), trust(), approval(rows)), QStringLiteral("plan"));
}

void TestLinkApprovals::anotherSetOfPackagesAsksAgain()
{
    QVariantList more = plan();
    more << row(QStringLiteral("deep_module"), QStringLiteral("1.0.0"), QStringLiteral("h3"));
    QCOMPARE(LinkApprovals::differs(shown(), changes(), trust(), approval(more)), QStringLiteral("plan"));
    QVariantList fewer = plan();
    fewer.removeLast();
    QCOMPARE(LinkApprovals::differs(shown(), changes(), trust(), approval(fewer)), QStringLiteral("plan"));
    QCOMPARE(LinkApprovals::differs(shown(), changes(), trust(), approval({})), QStringLiteral("plan"));
}

void TestLinkApprovals::aWarningNotShownAsksAgain()
{
    // The dialog showed everything trusted; the publisher was dropped since.
    LinkApprovals::Shown quiet = shown();
    quiet.insert(QStringLiteral("trust"), QVariantMap{{QStringLiteral("needsPrompt"), false},
                                                      {QStringLiteral("packages"), QVariantList{}},
                                                      {QStringLiteral("publishers"), QVariantList{}}});
    QCOMPARE(LinkApprovals::differs(quiet, changes(), trust(), approval()), QStringLiteral("trust"));

    // A publisher that now uses a trusted publisher's name.
    QVariantMap impersonating = trust();
    impersonating.insert(QStringLiteral("publishers"),
                         QVariantList{QVariantMap{{QStringLiteral("did"), kKey},
                                                  {QStringLiteral("impersonates"), QStringLiteral("Logos")}}});
    QCOMPARE(LinkApprovals::differs(shown(), changes(), impersonating, approval()), QStringLiteral("trust"));

    // Same package, another reason it isn't trusted.
    QVariantMap other = trust();
    QVariantList packages = other.value(QStringLiteral("packages")).toList();
    QVariantMap first = packages.first().toMap();
    first.insert(QStringLiteral("status"), QStringLiteral("unknown"));
    packages[0] = first;
    other.insert(QStringLiteral("packages"), packages);
    QCOMPARE(LinkApprovals::differs(shown(), changes(), other, approval()), QStringLiteral("trust"));
}

void TestLinkApprovals::anApprovalHoldsOncePerApp()
{
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}, {QStringLiteral("b_ui"), shown()}}, 0);
    QVERIFY(approvals.holds(QStringLiteral("a_ui"), kRepo, 1));
    QCOMPARE(approvals.take(QStringLiteral("a_ui"), kRepo, 1), shown());
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), kRepo, 2));
    QVERIFY(approvals.take(QStringLiteral("a_ui"), kRepo, 2).isEmpty());
    QVERIFY(approvals.holds(QStringLiteral("b_ui"), kRepo, 2));
    QVERIFY(!approvals.holds(QStringLiteral("c_ui"), kRepo, 2));
}

void TestLinkApprovals::anApprovalIsForItsRepositoryOnly()
{
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}}, 0);
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), QStringLiteral("https://other.example.org/logos-repo.json"), 1));
    QVERIFY(!approvals.holds(QString(), kRepo, 1));
}

void TestLinkApprovals::revokeEndsTheApproval()
{
    // App Manager answered the batch (or the hand-off failed): an app it
    // didn't get to, clicked in Applications later, asks as always.
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}}, 0);
    approvals.revoke(kRepo);
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), kRepo, 1));
    QVERIFY(approvals.take(QStringLiteral("a_ui"), kRepo, 1).isEmpty());
}

void TestLinkApprovals::aNewApprovalReplacesTheOld()
{
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}}, 0);
    approvals.approve(kRepo, {{QStringLiteral("b_ui"), shown()}}, 1);
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), kRepo, 2));
    QVERIFY(approvals.holds(QStringLiteral("b_ui"), kRepo, 2));
}

void TestLinkApprovals::anApprovalEndsAtTheBackstop()
{
    // A long batch keeps it (no ten-minute cut partway); an answer that
    // never comes doesn't keep it for ever.
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}, {QStringLiteral("b_ui"), shown()}}, 0);
    QVERIFY(approvals.holds(QStringLiteral("a_ui"), kRepo, 30 * 60 * 1000));
    QVERIFY(approvals.holds(QStringLiteral("b_ui"), kRepo, LinkApprovals::kMaxHoldMs));
    QVERIFY(!approvals.holds(QStringLiteral("b_ui"), kRepo, LinkApprovals::kMaxHoldMs + 1));
}

QTEST_GUILESS_MAIN(TestLinkApprovals)
#include "link_approvals_test.moc"
