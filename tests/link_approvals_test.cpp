// srcdeps: links/LinkApprovals.cpp links/LinkPlan.cpp links/LinkUrl.cpp
//
// What a link dialog's click approves (#626): the install dialog is skipped
// only when what would install now is within what that dialog showed, and the
// approval lives only while its batch does. Every way the install can differ
// from what was shown must send it to the install dialog.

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

using State = linkplan::Row::State;

linkplan::Row brings(const QString& name, State state)
{
    linkplan::Row r;
    r.name = name;
    r.state = state;
    return r;
}

// The install planned now: the app, its module, and one installed already.
linkplan::Plan planned(State module = State::Install)
{
    linkplan::Plan p;
    p.rows = {brings(QStringLiteral("a_ui"), State::Install), brings(QStringLiteral("a_module"), module),
              brings(QStringLiteral("have_module"), State::Have)};
    return p;
}

LinkApprovals::Now now(const QVariantList& approved = plan(), const QVariantMap& judged = trust())
{
    return {planned(), judged, approved};
}

linkplan::Copy nothingInstalled(const QString&) { return {}; }

QString notCovered(const LinkApprovals::Now& n, const LinkApprovals::Shown& s = shown())
{
    return LinkApprovals::notCovered(s, n, nothingInstalled);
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
    void asShownIsCovered();
    void rowOrderDoesNotMatter();
    void nothingShownAsks();
    void blockedAsks();
    void whatTheRepositoryLacksAsks();
    void replacingWhatIsInstalledAsks();
    void theAppItselfOnDiskAsks_data();
    void theAppItselfOnDiskAsks();
    void whatCannotBePlannedAsks();
    void anotherReleaseAsks_data();
    void anotherReleaseAsks();
    void aPackageNotShownAsks();
    void theAppItselfMustBeInIt();
    void aShownPackageNowOnDiskIsCovered();
    void aShownPackageThatIsNotComingAsks_data();
    void aShownPackageThatIsNotComingAsks();
    void aWarningNotShownAsks();
    void aWarningGoneIsCovered();
    void picksInApplicationsAsk();

    void holdsOncePerApp();
    void isForItsRepositoryOnly();
    void revokeEndsIt();
    void aNewOneReplacesTheOld();
    void whatWasTakenStandsWhileItsClickDoes();
    void endsAtTheBackstop();
};

void TestLinkApprovals::asShownIsCovered()
{
    QCOMPARE(notCovered(now()), QString());
}

void TestLinkApprovals::rowOrderDoesNotMatter()
{
    QVariantList reversed = plan();
    std::reverse(reversed.begin(), reversed.end());
    QCOMPARE(notCovered(now(reversed)), QString());
}

void TestLinkApprovals::nothingShownAsks()
{
    QCOMPARE(notCovered(now(), {}), QStringLiteral("not_shown"));
    LinkApprovals::Shown noTrust = shown();
    noTrust.remove(QStringLiteral("trust"));
    QCOMPARE(notCovered(now(), noTrust), QStringLiteral("not_shown"));
}

void TestLinkApprovals::blockedAsks()
{
    QVariantMap blocked = trust();
    blocked.insert(QStringLiteral("blocked"), true);
    QCOMPARE(notCovered(now(plan(), blocked)), QStringLiteral("blocked"));
}

void TestLinkApprovals::whatTheRepositoryLacksAsks()
{
    LinkApprovals::Now n = now();
    n.plan = planned(State::Outside);
    QCOMPARE(notCovered(n), QStringLiteral("outside"));
}

// An upgrade or a downgrade of something installed stops what runs on it: the
// install dialog says so.
void TestLinkApprovals::replacingWhatIsInstalledAsks()
{
    LinkApprovals::Now n = now();
    n.plan = planned(State::Change);
    QCOMPARE(notCovered(n), QStringLiteral("change"));
}

void TestLinkApprovals::theAppItselfOnDiskAsks_data()
{
    QTest::addColumn<QString>("version");
    QTest::addColumn<QString>("rootHash");
    QTest::newRow("an older one") << QStringLiteral("0.9.0") << QStringLiteral("h0");
    QTest::newRow("a newer one") << QStringLiteral("1.1.0") << QStringLiteral("h9");
    QTest::newRow("the same") << QStringLiteral("1.0.0") << QStringLiteral("h1");
    QTest::newRow("another build of it") << QStringLiteral("1.0.0") << QStringLiteral("h9");
}

// It wasn't installed when the dialog offered it, and something else brought
// it since: installing it would replace that copy, which no dialog showed.
void TestLinkApprovals::theAppItselfOnDiskAsks()
{
    QFETCH(QString, version);
    QFETCH(QString, rootHash);
    linkplan::Copy onDisk;
    const auto installed = [&onDisk](const QString& name) {
        return name == QStringLiteral("a_ui") ? onDisk : linkplan::Copy{};
    };
    const QVariantMap manifest{{QStringLiteral("name"), QStringLiteral("a_ui")},
                               {QStringLiteral("version"), QStringLiteral("1.0.0")},
                               {QStringLiteral("dependencies"), QVariantList{QStringLiteral("a_module")}}};
    const QVariantMap module{{QStringLiteral("name"), QStringLiteral("a_module")},
                             {QStringLiteral("version"), QStringLiteral("2.0.0")}};
    const auto releases = [&](const QString& name) {
        const bool app = name == QStringLiteral("a_ui");
        return QVariantList{QVariantMap{{QStringLiteral("manifest"), app ? manifest : module},
                                        {QStringLiteral("rootHash"), app ? QStringLiteral("h1") : QStringLiteral("h2")}}};
    };
    const auto why = [&] {
        LinkApprovals::Now n = now();
        n.plan = linkplan::Planner(kRepo, releases, installed).plan(QStringLiteral("a_ui"));
        return LinkApprovals::notCovered(shown(), n, installed);
    };
    QCOMPARE(why(), QString());
    onDisk = {version, rootHash};
    QCOMPARE(why(), QStringLiteral("change"));
}

void TestLinkApprovals::whatCannotBePlannedAsks()
{
    LinkApprovals::Now n = now();
    n.plan = {};
    QCOMPARE(notCovered(n), QStringLiteral("unplanned"));
    n.plan = planned();
    n.plan.problem = QStringLiteral("too_large");
    QCOMPARE(notCovered(n), QStringLiteral("unplanned"));
}

void TestLinkApprovals::anotherReleaseAsks_data()
{
    QTest::addColumn<QVariantList>("rows");
    QTest::newRow("another version") << withRow(0, QStringLiteral("version"), QStringLiteral("1.1.0"));
    QTest::newRow("another root hash") << withRow(0, QStringLiteral("rootHash"), QStringLiteral("h9"));
    QTest::newRow("another repository") << withRow(1, QStringLiteral("repositoryUrl"),
                                                   QStringLiteral("https://other.example.org/logos-repo.json"));
    QTest::newRow("another signer") << withRow(0, QStringLiteral("signer"), QStringLiteral("did:jwk:publisher-b"));
    QTest::newRow("signed shown, unsigned now") << withRow(0, QStringLiteral("signer"), QVariant());
    QTest::newRow("another digest") << withRow(1, QStringLiteral("sha256"), QStringLiteral("d9"));
    QTest::newRow("an optional package") << withRow(1, QStringLiteral("optional"), true);
}

void TestLinkApprovals::anotherReleaseAsks()
{
    QFETCH(QVariantList, rows);
    QCOMPARE(notCovered(now(rows)), QStringLiteral("plan"));
}

void TestLinkApprovals::aPackageNotShownAsks()
{
    QVariantList more = plan();
    more << row(QStringLiteral("deep_module"), QStringLiteral("1.0.0"), QStringLiteral("h3"));
    QCOMPARE(notCovered(now(more)), QStringLiteral("plan"));
    // Twice the same is not what was shown either.
    QVariantList twice = plan();
    twice << twice.last();
    QCOMPARE(notCovered(now(twice)), QStringLiteral("plan"));
}

void TestLinkApprovals::theAppItselfMustBeInIt()
{
    QCOMPARE(notCovered(now({})), QStringLiteral("plan"));
    QCOMPARE(notCovered(now({plan().last()})), QStringLiteral("plan"));
}

// Two apps of one batch need a_module. The first brought it: for the second,
// what installs is what was shown without it.
void TestLinkApprovals::aShownPackageNowOnDiskIsCovered()
{
    QVariantMap left = trust();
    left.insert(QStringLiteral("packages"), QVariantList{left.value(QStringLiteral("packages")).toList().first()});
    LinkApprovals::Now n = now({plan().first()}, left);
    n.plan = planned(State::Have);
    const auto installed = [](const QString& name) {
        return name == QStringLiteral("a_module")
                   ? linkplan::Copy{QStringLiteral("2.0.0"), QStringLiteral("h2")} : linkplan::Copy{};
    };
    QCOMPARE(LinkApprovals::notCovered(shown(), n, installed), QString());
}

void TestLinkApprovals::aShownPackageThatIsNotComingAsks_data()
{
    QTest::addColumn<QString>("version");
    QTest::addColumn<QString>("rootHash");
    QTest::newRow("not on disk") << QString() << QString();
    QTest::newRow("on disk at another version") << QStringLiteral("2.0.1") << QStringLiteral("h7");
    QTest::newRow("on disk as another build") << QStringLiteral("2.0.0") << QStringLiteral("h7");
    QTest::newRow("on disk, the build unknown") << QStringLiteral("2.0.0") << QString();
}

void TestLinkApprovals::aShownPackageThatIsNotComingAsks()
{
    QFETCH(QString, version);
    QFETCH(QString, rootHash);
    const auto installed = [&](const QString& name) {
        return name == QStringLiteral("a_module") ? linkplan::Copy{version, rootHash} : linkplan::Copy{};
    };
    QCOMPARE(LinkApprovals::notCovered(shown(), now({plan().first()}), installed), QStringLiteral("plan"));
}

void TestLinkApprovals::aWarningNotShownAsks()
{
    // The dialog showed everything trusted; the publisher was dropped since.
    LinkApprovals::Shown quiet = shown();
    quiet.insert(QStringLiteral("trust"), QVariantMap{{QStringLiteral("needsPrompt"), false},
                                                      {QStringLiteral("packages"), QVariantList{}},
                                                      {QStringLiteral("publishers"), QVariantList{}}});
    QCOMPARE(notCovered(now(), quiet), QStringLiteral("trust"));

    // A publisher that now uses a trusted publisher's name.
    QVariantMap impersonating = trust();
    impersonating.insert(QStringLiteral("publishers"),
                         QVariantList{QVariantMap{{QStringLiteral("did"), kKey},
                                                  {QStringLiteral("impersonates"), QStringLiteral("Logos")}}});
    QCOMPARE(notCovered(now(plan(), impersonating)), QStringLiteral("trust"));

    // Same package, another reason it isn't trusted.
    QVariantMap other = trust();
    QVariantList packages = other.value(QStringLiteral("packages")).toList();
    QVariantMap first = packages.first().toMap();
    first.insert(QStringLiteral("status"), QStringLiteral("unknown"));
    packages[0] = first;
    other.insert(QStringLiteral("packages"), packages);
    QCOMPARE(notCovered(now(plan(), other)), QStringLiteral("trust"));
}

// The person approved it as untrusted; that its publisher is trusted now
// takes nothing back.
void TestLinkApprovals::aWarningGoneIsCovered()
{
    const QVariantMap quiet{{QStringLiteral("needsPrompt"), false},
                            {QStringLiteral("blocked"), false},
                            {QStringLiteral("packages"), QVariantList{}},
                            {QStringLiteral("publishers"), QVariantList{}}};
    QCOMPARE(notCovered(now(plan(), quiet)), QString());
}

// App Manager sends what its details page holds for the app: a version picked
// there, an optional package ticked. Neither was in the link's dialog.
void TestLinkApprovals::picksInApplicationsAsk()
{
    linkplan::Plan plan = planned();
    plan.rows[0].version = QStringLiteral("1.0.0");
    plan.rows[1].version = QStringLiteral("2.0.0");
    const auto asks = [&plan](const QVariantMap& params, const QString& version = QStringLiteral("1.0.0")) {
        return LinkApprovals::asksForMore(plan, logos::installChoicesFrom(params, QStringLiteral("a_ui"), version));
    };
    const auto versions = [](const QString& name, const QString& version) {
        return QVariantMap{{QStringLiteral("versions"), QVariantMap{{name, version}}}};
    };
    const auto optional = [](bool taken) {
        return QVariantMap{{QStringLiteral("optional"), QVariantMap{{QStringLiteral("extra"), taken}}}};
    };
    QVERIFY(!asks({}));
    QVERIFY(asks({}, QStringLiteral("0.9.0")));
    QVERIFY(!asks(versions(QStringLiteral("a_module"), QStringLiteral("2.0.0"))));
    QVERIFY(asks(versions(QStringLiteral("a_module"), QStringLiteral("1.9.0"))));
    QVERIFY(asks(versions(QStringLiteral("extra"), QStringLiteral("1.0.0"))));
    QVERIFY(!asks(optional(false)));
    QVERIFY(asks(optional(true)));
}

void TestLinkApprovals::holdsOncePerApp()
{
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}, {QStringLiteral("b_ui"), shown()}}, 0);
    QVERIFY(approvals.holds(QStringLiteral("a_ui"), kRepo, 1));
    QCOMPARE(approvals.take(QStringLiteral("a_ui"), kRepo, 1).shown, shown());
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), kRepo, 2));
    QVERIFY(approvals.take(QStringLiteral("a_ui"), kRepo, 2).shown.isEmpty());
    QVERIFY(approvals.holds(QStringLiteral("b_ui"), kRepo, 2));
    QVERIFY(!approvals.holds(QStringLiteral("c_ui"), kRepo, 2));
}

void TestLinkApprovals::isForItsRepositoryOnly()
{
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}}, 0);
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), QStringLiteral("https://other.example.org/logos-repo.json"), 1));
    QVERIFY(!approvals.holds(QString(), kRepo, 1));
}

void TestLinkApprovals::revokeEndsIt()
{
    // App Manager answered the batch (or the hand-off failed): an app it
    // didn't get to, clicked in Applications later, asks as always.
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}}, 0);
    approvals.revoke(kRepo);
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), kRepo, 1));
    QVERIFY(approvals.take(QStringLiteral("a_ui"), kRepo, 1).shown.isEmpty());
}

void TestLinkApprovals::aNewOneReplacesTheOld()
{
    LinkApprovals approvals;
    approvals.approve(kRepo, {{QStringLiteral("a_ui"), shown()}}, 0);
    approvals.approve(kRepo, {{QStringLiteral("b_ui"), shown()}}, 1);
    QVERIFY(!approvals.holds(QStringLiteral("a_ui"), kRepo, 2));
    QVERIFY(approvals.holds(QStringLiteral("b_ui"), kRepo, 2));
}

// Taken, and then checked for up to half a minute: what was taken is good only
// while the click it came from still approves.
void TestLinkApprovals::whatWasTakenStandsWhileItsClickDoes()
{
    LinkApprovals approvals;
    const QVariantMap both{{QStringLiteral("a_ui"), shown()}, {QStringLiteral("b_ui"), shown()}};
    approvals.approve(kRepo, both, 0);
    const LinkApprovals::Taken first = approvals.take(QStringLiteral("a_ui"), kRepo, 1);
    QVERIFY(approvals.stands(kRepo, first.click, 2));
    // The others of its batch being taken changes nothing.
    QCOMPARE(approvals.take(QStringLiteral("b_ui"), kRepo, 2).click, first.click);
    QVERIFY(approvals.stands(kRepo, first.click, 3));
    QVERIFY(!approvals.stands(QStringLiteral("https://other.example.org/logos-repo.json"), first.click, 3));
    QVERIFY(!approvals.stands(kRepo, first.click, LinkApprovals::kMaxHoldMs + 1));

    // App Manager answered the batch: the dialog has said how it ended.
    approvals.revoke(kRepo);
    QVERIFY(!approvals.stands(kRepo, first.click, 4));
    // Another click for the same repository isn't the one it was taken from.
    approvals.approve(kRepo, both, 5);
    QVERIFY(!approvals.stands(kRepo, first.click, 6));
    QVERIFY(approvals.stands(kRepo, approvals.take(QStringLiteral("a_ui"), kRepo, 6).click, 7));
    // Nothing taken, nothing stands.
    QVERIFY(!approvals.stands(kRepo, LinkApprovals::Taken{}.click, 7));
}

void TestLinkApprovals::endsAtTheBackstop()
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
