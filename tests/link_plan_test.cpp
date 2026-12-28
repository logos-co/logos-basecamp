// srcdeps: links/LinkPlan.cpp links/LinkUrl.cpp
//
// What an app brings from one repository (#626): the one resolver behind a
// link's install, for the dialog and for the gate after it. The releases it
// picks are the ones package_downloader would, and an index can't make it
// work without end.

#include "links/LinkPlan.h"

#include <QElapsedTimer>
#include <QTest>

using linkplan::Plan;
using linkplan::Planner;
using State = linkplan::Row::State;

namespace {

const QString kRepo = QStringLiteral("https://apps.example.org/logos-repo.json");

QVariantMap needs(const QString& name, const QString& range = {}, const QVariantMap& more = {})
{
    QVariantMap m{{QStringLiteral("name"), name}};
    if (!range.isEmpty()) m.insert(QStringLiteral("version"), range);
    for (auto it = more.cbegin(); it != more.cend(); ++it) m.insert(it.key(), it.value());
    return m;
}

// One of a repository's packages, a release at a time.
struct Repository {
    QHash<QString, QVariantList> releases;
    QHash<QString, linkplan::Copy> installed;
    QHash<QString, int> asked;   // how often each package's releases were read

    Repository& add(const QString& name, const QString& version, const QVariantList& dependencies = {},
                    const QVariantMap& entry = {}, const QVariantMap& manifest = {})
    {
        QVariantMap m{{QStringLiteral("name"), name}, {QStringLiteral("version"), version},
                      {QStringLiteral("dependencies"), dependencies}};
        for (auto it = manifest.cbegin(); it != manifest.cend(); ++it) m.insert(it.key(), it.value());
        QVariantMap e{{QStringLiteral("manifest"), m},
                      {QStringLiteral("rootHash"), name + QLatin1Char('@') + version},
                      {QStringLiteral("size"), 100}};
        for (auto it = entry.cbegin(); it != entry.cend(); ++it) e.insert(it.key(), it.value());
        releases[name] << e;
        return *this;
    }
    Planner planner()
    {
        return Planner(kRepo,
                       [this](const QString& n) { ++asked[n]; return releases.value(n); },
                       [this](const QString& n) { return installed.value(n); });
    }
    Plan plan(const QString& app) { return planner().plan(app); }
};

// "name version" of each row in `state`, in the plan's order.
QStringList rowsIn(const Plan& plan, State state)
{
    QStringList out;
    for (const linkplan::Row& r : plan.rows)
        if (r.state == state) out << (r.version.isEmpty() ? r.name : r.name + QLatin1Char(' ') + r.version);
    return out;
}

} // namespace

class TestLinkPlan : public QObject
{
    Q_OBJECT
private slots:
    void theHighestReleaseIsTheBest();
    void aReleaseThatIsNotThePackagesDoesNotCount();
    void aDependencyComesInItsRange();
    void pinsAreKept();
    void anotherRepositorysIsOutside();
    void oneReleaseSuitsEverythingThatNeedsIt();
    void nothingThatSuitsIsOutside();
    void whatIsInstalledStaysWhenItSuits();
    void whatIsInstalledAndDoesNotSuitIsAChange();
    void theAppItselfOnDiskIsAChange();
    void optionalPackagesAreNamedNotTaken();
    void neededPackagesInstallFirst();
    void aCircleEnds();
    void theSameInputsGiveTheSamePlan();
    void whatCannotBeReadIsNotPlanned_data();
    void whatCannotBeReadIsNotPlanned();
    void anAppNotListedIsNotPlanned();
    void tooManyDependenciesOfOne();
    void tooManyPackagesInOne();
    void eachPackageIsReadOnce();
    void aVersionOfAnyLengthIsNotRead();
    void aRangeCostsWhatItHolds();
    void sortingCostsWhatItReads();
    void theWorkIsBounded_data();
    void theWorkIsBounded();
    void aLargeRepositoryIsPlanned();
};

void TestLinkPlan::theHighestReleaseIsTheBest()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.2.0"))
        .add(QStringLiteral("a_ui"), QStringLiteral("1.10.0-rc.2"))
        .add(QStringLiteral("a_ui"), QStringLiteral("1.10.0-rc.11"))
        .add(QStringLiteral("a_ui"), QStringLiteral("not a version"));
    // Pre-releases rank as SemVer ranks them: below their release, above the
    // one before it, and by number.
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Install), QStringList{QStringLiteral("a_ui 1.10.0-rc.11")});
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.10.0"));
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Install), QStringList{QStringLiteral("a_ui 1.10.0")});
    // Published twice: the later one.
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.10.0"), {},
          {{QStringLiteral("rootHash"), QStringLiteral("later")}, {QStringLiteral("releasedAt"), QStringLiteral("2026-12-02")}});
    QCOMPARE(r.plan(QStringLiteral("a_ui")).rows.first().rootHash, QStringLiteral("later"));
}

void TestLinkPlan::aReleaseThatIsNotThePackagesDoesNotCount()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"))
        .add(QStringLiteral("a_ui"), QStringLiteral("2.0.0"), {}, {}, {{QStringLiteral("name"), QStringLiteral("b_ui")}})
        .add(QStringLiteral("a_ui"), QStringLiteral("3.0.0"), {}, {{QStringLiteral("sourceAvailable"), false}});
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Install), QStringList{QStringLiteral("a_ui 1.0.0")});
}

void TestLinkPlan::aDependencyComesInItsRange()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("~1.2.0")),
                                                            QStringLiteral("plain")})
        .add(QStringLiteral("lib"), QStringLiteral("2.0.0"))
        .add(QStringLiteral("lib"), QStringLiteral("1.2.0"))
        .add(QStringLiteral("lib"), QStringLiteral("1.2.4"))
        .add(QStringLiteral("lib"), QStringLiteral("1.2.5-rc.1"))   // a range takes no pre-release it doesn't name
        .add(QStringLiteral("plain"), QStringLiteral("0.1.0"))
        .add(QStringLiteral("plain"), QStringLiteral("0.2.0"));
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Install),
             (QStringList{QStringLiteral("a_ui 1.0.0"), QStringLiteral("lib 1.2.4"), QStringLiteral("plain 0.2.0")}));
}

void TestLinkPlan::pinsAreKept()
{
    const QString key = QStringLiteral("did:jwk:abc");
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"),
          {needs(QStringLiteral("signed"), {}, {{QStringLiteral("signer"), key}}),
           needs(QStringLiteral("exact"), {}, {{QStringLiteral("rootHash"), QStringLiteral("exact@1.0.0")}})})
        .add(QStringLiteral("signed"), QStringLiteral("2.0.0"))   // unsigned: not the one asked for
        .add(QStringLiteral("signed"), QStringLiteral("1.0.0"), {},
             {{QStringLiteral("signature"), QVariantMap{{QStringLiteral("did"), key}}}})
        .add(QStringLiteral("exact"), QStringLiteral("1.0.0"))
        .add(QStringLiteral("exact"), QStringLiteral("1.1.0"));
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Install),
             (QStringList{QStringLiteral("a_ui 1.0.0"), QStringLiteral("signed 1.0.0"), QStringLiteral("exact 1.0.0")}));
}

void TestLinkPlan::anotherRepositorysIsOutside()
{
    const auto from = [](const QString& url) {
        return QVariantList{needs(QStringLiteral("lib"), {}, {{QStringLiteral("repositoryUrl"), url}})};
    };
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), from(QStringLiteral("https://other.example.org/r.json")))
        .add(QStringLiteral("b_ui"), QStringLiteral("1.0.0"), from(kRepo))
        .add(QStringLiteral("lib"), QStringLiteral("1.0.0"));
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Outside), QStringList{QStringLiteral("lib")});
    QCOMPARE(rowsIn(r.plan(QStringLiteral("b_ui")), State::Outside), QStringList{});
}

// The app takes the newest lib; the module it also brings needs an older one.
void TestLinkPlan::oneReleaseSuitsEverythingThatNeedsIt()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("^1.0.0")),
                                                            QStringLiteral("mod")})
        .add(QStringLiteral("mod"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("<1.5.0"))})
        .add(QStringLiteral("lib"), QStringLiteral("1.6.0"))
        .add(QStringLiteral("lib"), QStringLiteral("1.4.0"))
        .add(QStringLiteral("lib"), QStringLiteral("0.9.0"));
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(rowsIn(plan, State::Install),
             (QStringList{QStringLiteral("a_ui 1.0.0"), QStringLiteral("lib 1.4.0"), QStringLiteral("mod 1.0.0")}));
    QVERIFY(rowsIn(plan, State::Outside).isEmpty());
}

void TestLinkPlan::nothingThatSuitsIsOutside()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("^3.0.0")),
                                                            QStringLiteral("elsewhere")})
        .add(QStringLiteral("lib"), QStringLiteral("2.0.0"));
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(rowsIn(plan, State::Outside), (QStringList{QStringLiteral("lib"), QStringLiteral("elsewhere")}));
    QCOMPARE(plan.order, QStringList{QStringLiteral("a_ui")});
}

void TestLinkPlan::whatIsInstalledStaysWhenItSuits()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("^1.0.0"))})
        .add(QStringLiteral("lib"), QStringLiteral("1.9.0"), {QStringLiteral("deep")})
        .add(QStringLiteral("deep"), QStringLiteral("1.0.0"));
    r.installed.insert(QStringLiteral("lib"), {QStringLiteral("1.2.0"), QStringLiteral("h")});
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(rowsIn(plan, State::Have), QStringList{QStringLiteral("lib 1.2.0")});
    // What an installed copy needs came with it.
    QCOMPARE(rowsIn(plan, State::Install), QStringList{QStringLiteral("a_ui 1.0.0")});
}

void TestLinkPlan::whatIsInstalledAndDoesNotSuitIsAChange()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("^2.0.0"))})
        .add(QStringLiteral("lib"), QStringLiteral("2.1.0"));
    r.installed.insert(QStringLiteral("lib"), {QStringLiteral("1.2.0"), QStringLiteral("h")});
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(rowsIn(plan, State::Change), QStringList{QStringLiteral("lib 2.1.0")});
    QCOMPARE(plan.row(QStringLiteral("lib"))->from, QStringLiteral("1.2.0"));
    QCOMPARE(plan.order, (QStringList{QStringLiteral("lib"), QStringLiteral("a_ui")}));
}

// Installed since, by whatever else: installing the app replaces that copy,
// also at the release it has.
void TestLinkPlan::theAppItselfOnDiskIsAChange()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"));
    QCOMPARE(r.plan(QStringLiteral("a_ui")).rows.first().state, State::Install);
    r.installed.insert(QStringLiteral("a_ui"), {QStringLiteral("1.1.0"), QStringLiteral("h")});
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(rowsIn(plan, State::Change), QStringList{QStringLiteral("a_ui 1.0.0")});
    QCOMPARE(plan.rows.first().from, QStringLiteral("1.1.0"));
    QVERIFY(plan.rows.first().older);
    QCOMPARE(plan.order, QStringList{QStringLiteral("a_ui")});
    r.installed.insert(QStringLiteral("a_ui"), {QStringLiteral("1.0.0"), QStringLiteral("a_ui@1.0.0")});
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Change), QStringList{QStringLiteral("a_ui 1.0.0")});
}

void TestLinkPlan::optionalPackagesAreNamedNotTaken()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {}, {},
          {{QStringLiteral("optional_dependencies"),
            QVariantList{needs(QStringLiteral("extra"), QStringLiteral("^1.0.0")), QStringLiteral("more")}}})
        .add(QStringLiteral("extra"), QStringLiteral("1.0.0"));
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(plan.optional, (QStringList{QStringLiteral("extra"), QStringLiteral("more")}));
    QCOMPARE(plan.rows.size(), 1);
}

void TestLinkPlan::neededPackagesInstallFirst()
{
    // A diamond whose shorter side comes first.
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {QStringLiteral("base"), QStringLiteral("left"), QStringLiteral("right")})
        .add(QStringLiteral("left"), QStringLiteral("1.0.0"), {QStringLiteral("base")})
        .add(QStringLiteral("right"), QStringLiteral("1.0.0"), {QStringLiteral("left"), QStringLiteral("base")})
        .add(QStringLiteral("base"), QStringLiteral("1.0.0"));
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(plan.order, (QStringList{QStringLiteral("base"), QStringLiteral("left"), QStringLiteral("right"),
                                      QStringLiteral("a_ui")}));
    const QVariantList resolved = plan.resolved(kRepo);
    QCOMPARE(resolved.size(), 4);
    QCOMPARE(resolved.first().toMap(), (QVariantMap{{QStringLiteral("name"), QStringLiteral("base")},
                                                    {QStringLiteral("version"), QStringLiteral("1.0.0")},
                                                    {QStringLiteral("rootHash"), QStringLiteral("base@1.0.0")},
                                                    {QStringLiteral("repositoryUrl"), kRepo}}));
}

void TestLinkPlan::aCircleEnds()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {QStringLiteral("x")})
        .add(QStringLiteral("x"), QStringLiteral("1.0.0"), {QStringLiteral("y")})
        .add(QStringLiteral("y"), QStringLiteral("1.0.0"), {QStringLiteral("x"), QStringLiteral("a_ui")});
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(plan.problem, QString());
    QCOMPARE(plan.rows.size(), 3);
    QCOMPARE(plan.order.size(), 3);
    QCOMPARE(plan.order.last(), QStringLiteral("a_ui"));
}

// The dialog plans over the index, the gate over Basecamp's catalogue of it:
// the same releases, in whatever order they are listed, give the same plan.
void TestLinkPlan::theSameInputsGiveTheSamePlan()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral(">=1.0.0"))})
        .add(QStringLiteral("a_ui"), QStringLiteral("1.1.0"), {needs(QStringLiteral("lib"), QStringLiteral(">=1.0.0"))})
        .add(QStringLiteral("lib"), QStringLiteral("1.0.0"), {QStringLiteral("deep")})
        .add(QStringLiteral("lib"), QStringLiteral("1.3.0"), {QStringLiteral("deep")})
        .add(QStringLiteral("deep"), QStringLiteral("0.1.0"))
        .add(QStringLiteral("deep"), QStringLiteral("0.2.0-beta"));
    Repository other = r;
    for (QVariantList& releases : other.releases) std::reverse(releases.begin(), releases.end());
    QCOMPARE(r.plan(QStringLiteral("a_ui")).resolved(kRepo), other.plan(QStringLiteral("a_ui")).resolved(kRepo));
}

void TestLinkPlan::whatCannotBeReadIsNotPlanned_data()
{
    QTest::addColumn<QVariant>("dependency");
    QTest::newRow("a number") << QVariant(7);
    QTest::newRow("no name") << QVariant(QVariantMap{{QStringLiteral("version"), QStringLiteral("^1.0.0")}});
    QTest::newRow("no package's name") << QVariant(QStringLiteral("../lib"));
    QTest::newRow("a signer that is no key") << QVariant(needs(QStringLiteral("lib"), {}, {{QStringLiteral("signer"), QString()}}));
    QTest::newRow("a range without end") << QVariant(needs(QStringLiteral("lib"), QString(100000, QLatin1Char('1'))));
}

// Left out, a dependency nobody could read would be a plan that looks whole.
void TestLinkPlan::whatCannotBeReadIsNotPlanned()
{
    QFETCH(QVariant, dependency);
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {QStringLiteral("mod")})
        .add(QStringLiteral("mod"), QStringLiteral("1.0.0"), {dependency})
        .add(QStringLiteral("lib"), QStringLiteral("1.0.0"));
    const Plan plan = r.plan(QStringLiteral("a_ui"));
    QCOMPARE(plan.problem, QStringLiteral("unreadable"));
    QVERIFY(plan.rows.isEmpty());
    QVERIFY(plan.order.isEmpty());
}

void TestLinkPlan::anAppNotListedIsNotPlanned()
{
    Repository r;
    QCOMPARE(r.plan(QStringLiteral("a_ui")).problem, QStringLiteral("not_listed"));
    QVERIFY(r.planner().best(QStringLiteral("a_ui")).isEmpty());
}

void TestLinkPlan::tooManyDependenciesOfOne()
{
    for (const int count : {linkplan::kMaxDependencies, linkplan::kMaxDependencies + 1}) {
        Repository r;
        QVariantList all;
        for (int i = 0; i < count; ++i) {
            const QString n = QStringLiteral("m_%1").arg(i);
            r.add(n, QStringLiteral("1.0.0"));
            all << n;
        }
        r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), all);
        QCOMPARE(r.plan(QStringLiteral("a_ui")).problem,
                 count > linkplan::kMaxDependencies ? QStringLiteral("too_large") : QString());
    }
}

void TestLinkPlan::tooManyPackagesInOne()
{
    // A chain, one dependency each: the app and `count` modules.
    for (const int count : {linkplan::kMaxPackages - 1, linkplan::kMaxPackages}) {
        Repository r;
        r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {QStringLiteral("m_0")});
        for (int i = 0; i < count; ++i)
            r.add(QStringLiteral("m_%1").arg(i), QStringLiteral("1.0.0"),
                  i + 1 < count ? QVariantList{QStringLiteral("m_%1").arg(i + 1)} : QVariantList{});
        const Plan plan = r.plan(QStringLiteral("a_ui"));
        QCOMPARE(plan.problem, count >= linkplan::kMaxPackages ? QStringLiteral("too_large") : QString());
        QCOMPARE(plan.rows.size(), count >= linkplan::kMaxPackages ? 0 : linkplan::kMaxPackages);
    }
}

void TestLinkPlan::eachPackageIsReadOnce()
{
    Repository r;
    r.add(QStringLiteral("lib"), QStringLiteral("1.0.0"));
    for (int i = 0; i < 20; ++i)
        r.add(QStringLiteral("app_%1").arg(i), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), QStringLiteral("^1.0.0"))});
    Planner planner = r.planner();
    for (int i = 0; i < 20; ++i) QCOMPARE(planner.plan(QStringLiteral("app_%1").arg(i)).rows.size(), 2);
    QCOMPARE(r.asked.value(QStringLiteral("lib")), 1);
}

// Versions are read with a regular expression, whose depth grows with the
// text: a megabyte of one would end Basecamp, not just take long.
void TestLinkPlan::aVersionOfAnyLengthIsNotRead()
{
    Repository r;
    r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0-") + QString(1 << 20, QLatin1Char('a')))
        .add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"))
        .add(QStringLiteral("a_ui"), QStringLiteral("0.9.0"));
    QCOMPARE(rowsIn(r.plan(QStringLiteral("a_ui")), State::Install), QStringList{QStringLiteral("a_ui 1.0.0")});
}

// Reading a version is a regular expression's work, and a range is as many of
// them as it lists: 128 characters hold 43.
void TestLinkPlan::aRangeCostsWhatItHolds()
{
    const auto workFor = [](const QString& range) {
        Repository r;
        r.add(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), {needs(QStringLiteral("lib"), range)})
            .add(QStringLiteral("lib"), QStringLiteral("1.0.0"));
        Planner planner = r.planner();
        planner.plan(QStringLiteral("a_ui"));
        return planner.work();
    };
    const int one = workFor(QStringLiteral("1"));
    QVERIFY(one >= 2 * linkplan::kReadWork);   // the release's version, and the range's
    const QString alternatives = QStringLiteral("1||").repeated(42) + QLatin1Char('1');
    QVERIFY(alternatives.size() <= linkplan::kMaxVersionChars);
    QCOMPARE(workFor(alternatives) - one, 42 * linkplan::kReadWork);
    QCOMPARE(workFor(QStringLiteral(" 1  1\t1 || 1 ")) - one, 3 * linkplan::kReadWork);
    // Nothing to read: no range, and the versions are plain numbers.
    QVERIFY(workFor({}) < linkplan::kReadWork);
}

// Sorting a package's releases reads each version too, unless it is plain
// numbers.
void TestLinkPlan::sortingCostsWhatItReads()
{
    const auto workFor = [](const QString& suffix, int count) {
        Repository r;
        for (int i = 0; i < count; ++i) r.add(QStringLiteral("a_ui"), QStringLiteral("1.%1.0").arg(i) + suffix);
        Planner planner = r.planner();
        planner.best(QStringLiteral("a_ui"));
        return planner.work();
    };
    QCOMPARE(workFor(QStringLiteral("-rc.1"), 40) - workFor({}, 40), 40 * linkplan::kReadWork);
    // As many as an index may list: read when they are plain numbers.
    QVERIFY(workFor({}, linkplan::kMaxReleases) < linkplan::kMaxWork / 10);
}

void TestLinkPlan::theWorkIsBounded_data()
{
    // One app (or more) within every other bound: `modules` packages of
    // `releases` releases, each needed by a range of its own.
    QTest::addColumn<int>("apps");
    QTest::addColumn<int>("releases");
    QTest::addColumn<QString>("suffix");
    QTest::addColumn<QString>("range");
    QTest::newRow("many ranges") << 60 << 100 << QString() << QStringLiteral("<1.1.%1");
    QTest::newRow("long ranges, alternatives") << 1 << 150 << QString()
                                               << QStringLiteral("<1||").repeated(29) + QStringLiteral("<1.0.%1");
    QTest::newRow("long ranges, together") << 1 << 150 << QString()
                                           << QStringLiteral("<2 ").repeated(39) + QStringLiteral("<1.0.%1");
    QTest::newRow("pre-releases to sort") << 1 << 150 << QStringLiteral("-rc.1") << QStringLiteral("<1.0.%1");
}

// Within every other bound, and still a lot of work: one Planner stops, and
// says so; it doesn't stall Basecamp.
void TestLinkPlan::theWorkIsBounded()
{
    QFETCH(int, apps);
    QFETCH(int, releases);
    QFETCH(QString, suffix);
    QFETCH(QString, range);
    Repository r;
    const int modules = linkplan::kMaxDependencies;
    for (int m = 0; m < modules; ++m)
        for (int v = 0; v < releases; ++v)
            r.add(QStringLiteral("m_%1").arg(m), QStringLiteral("1.%1.0").arg(v) + suffix);
    for (int a = 0; a < apps; ++a) {
        QVariantList all;
        for (int m = 0; m < modules; ++m) all << needs(QStringLiteral("m_%1").arg(m), range.arg(a * modules + m));
        r.add(QStringLiteral("app_%1").arg(a), QStringLiteral("1.0.0"), all);
    }
    r.add(QStringLiteral("small_ui"), QStringLiteral("1.0.0"));
    Planner planner = r.planner();
    QElapsedTimer clock;
    clock.start();
    QStringList problems;
    for (int a = 0; a < apps; ++a) problems << planner.plan(QStringLiteral("app_%1").arg(a)).problem;
    const int work = planner.work();
    // Once it is all done, nothing more is, and an app that needs nothing is
    // not said to need too much.
    problems << planner.plan(QStringLiteral("small_ui")).problem;
    qInfo() << work << "of" << linkplan::kMaxWork << "in" << clock.elapsed() << "ms";
    QVERIFY(planner.spent());
    QCOMPARE(problems.last(), QStringLiteral("too_much"));
    QVERIFY(!problems.contains(QStringLiteral("too_large")));
    QCOMPARE(planner.work(), work);
    QVERIFY(planner.best(QStringLiteral("small_ui")).isEmpty());
}

// More than any repository today, and planned: 200 packages of 40
// releases, a tenth of them pre-releases, and 50 apps that need ten each.
void TestLinkPlan::aLargeRepositoryIsPlanned()
{
    Repository r;
    for (int m = 0; m < 200; ++m)
        for (int v = 0; v < 40; ++v)
            r.add(QStringLiteral("m_%1").arg(m),
                  QStringLiteral("1.%1.0").arg(v) + (v % 10 == 9 ? QStringLiteral("-rc.1") : QString()));
    for (int a = 0; a < 50; ++a) {
        QVariantList all;
        for (int n = 0; n < 10; ++n)
            all << needs(QStringLiteral("m_%1").arg((a * 7 + n) % 200), QStringLiteral(">=1.%1.0").arg(n));
        r.add(QStringLiteral("app_%1").arg(a), QStringLiteral("1.0.0"), all);
    }
    Planner planner = r.planner();
    for (int m = 0; m < 200; ++m) planner.best(QStringLiteral("m_%1").arg(m));
    for (int a = 0; a < 50; ++a) QCOMPARE(planner.plan(QStringLiteral("app_%1").arg(a)).rows.size(), 11);
    QVERIFY(!planner.spent());
}

QTEST_GUILESS_MAIN(TestLinkPlan)
#include "link_plan_test.moc"
