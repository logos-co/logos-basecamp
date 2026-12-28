// srcdeps: links/LinkInstallFlow.cpp links/LinkPlan.cpp links/LinkUrl.cpp
//
// "Add this repository and install these apps" from a link
// (#626), against a fake Basecamp.
//
// Mostly refusals: a link is untrusted input, so what matters is that every
// state but the person's click on a listed app stops before anything is added
// or installed, and that the click cannot be stretched to anything it didn't
// show.

#include "links/LinkInstallFlow.h"
#include "links/LinkPlan.h"
#include "links/LinkUrl.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

namespace {

const QString kRepo = QStringLiteral("https://apps.example.org/logos-repo.json");
const QString kIndex = QStringLiteral("https://apps.example.org/index.json");

QJsonObject version(const QString& name, const QString& v, const QString& type,
                    const QJsonObject& extra = {})
{
    QJsonObject manifest{{QStringLiteral("name"), name},
                         {QStringLiteral("version"), v},
                         {QStringLiteral("type"), type},
                         {QStringLiteral("display_name"), name.toUpper()}};
    for (auto it = extra.begin(); it != extra.end(); ++it) manifest.insert(it.key(), it.value());
    return QJsonObject{{QStringLiteral("manifest"), manifest}, {QStringLiteral("size"), 2048}};
}

QJsonObject package(const QString& name, const QJsonArray& versions)
{
    return QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("versions"), versions}};
}

// The fake: a repository at kRepo, what is added and installed, Basecamp's
// trust check, and a log of every change the flow asked for.
struct Fake {
    QHash<QString, QByteArray> bodies;      // url -> body; absent = unreachable
    QString unread = QStringLiteral("timeout");   // why an absent one is
    // A read held until answered by hand (pendingFetch), and the reads aborted.
    bool deferFetch = false;
    std::function<void()> pendingFetch;
    int aborts = 0;
    QVariantList repositories;
    QHash<QString, QString> installed;
    // The installed copies' icons, and the names asked for.
    QHash<QString, QString> icons;
    QStringList iconAsks;
    QStringList catalogLists;               // what Basecamp's catalog lists after adding
    bool addOk = true;
    bool enableOk = true;
    bool deferReady = false;
    std::function<void()> pendingReady;
    // Basecamp's trust check: every app unsigned unless `verdicts` says
    // otherwise ({app: summary}); held while deferJudge.
    QVariantMap verdicts;
    bool deferJudge = false;
    std::function<void()> pendingJudge;
    QVariantMap judgedPlans;                 // every plan asked about, all calls
    QList<QStringList> judgeCalls;           // the apps of each call
    QStringList planless;                    // apps the check answers no plan for
    QVariantMap approved;                    // what the last approve() carried
    // App Manager's answer: {name: outcome} ("installed" when absent);
    // `handOffError` refuses the batch; deferHandOff holds the answer.
    QHash<QString, QString> outcomes;
    QHash<QString, QString> errors;
    QString handOffError;
    bool deferHandOff = false;
    std::function<void()> pendingHandOff;

    QStringList urls;                        // the repository each call after the click named
    QStringList log;                         // "add <url>", "enable <url>", "approve a,b", "handOff a,b", "revoke", "open x"

    static QVariantMap unsignedSummary(const QString& app)
    {
        return {{QStringLiteral("byName"),
                 QVariantMap{{app, QVariantMap{{QStringLiteral("status"), QStringLiteral("unsigned")}}}}},
                {QStringLiteral("blocked"), false},
                {QStringLiteral("packages"), QVariantList{}}};
    }
    // What approving `app` would pin, as Basecamp's check answers it.
    static QVariantList planOf(const QString& app)
    {
        return {QVariantMap{{QStringLiteral("name"), app}, {QStringLiteral("repositoryUrl"), kRepo}}};
    }

    LinkInstallFlow::Host host()
    {
        LinkInstallFlow::Host h;
        h.fetch = [this](const QUrl& url, qint64 maxBytes, LinkInstallFlow::Host::FetchDone done) {
            const QString u = url.toString();
            log << QStringLiteral("fetch ") + u;
            auto answer = [this, u, maxBytes, done]() {
                if (!bodies.contains(u)) { done(false, {}, unread, {}); return; }
                const QByteArray b = bodies.value(u);
                if (b.size() > maxBytes) { done(false, {}, QStringLiteral("too_large"), {}); return; }
                done(true, b, {}, {});
            };
            if (deferFetch) pendingFetch = answer;
            else answer();
            return std::function<void()>([this] { ++aborts; pendingFetch = {}; });
        };
        h.whenReady = [this](std::function<void()> then) {
            if (deferReady) pendingReady = then; else then();
        };
        h.repositories = [this]() { return repositories; };
        h.installedVersion = [this](const QString& n) { return installed.value(n); };
        h.installedIcon = [this](const QString& n) {
            iconAsks << n;
            return icons.value(n);
        };
        h.judge = [this](const QVariantMap& plans, std::function<void(const QVariantMap&)> done) {
            judgeCalls << plans.keys();
            QVariantMap out;
            for (auto it = plans.cbegin(); it != plans.cend(); ++it) {
                judgedPlans.insert(it.key(), it.value());
                QVariantMap summary = verdicts.contains(it.key()) ? verdicts.value(it.key()).toMap()
                                                                  : unsignedSummary(it.key());
                if (!planless.contains(it.key()) && !summary.contains(QStringLiteral("plan")))
                    summary.insert(QStringLiteral("plan"), planOf(it.key()));
                out.insert(it.key(), summary);
            }
            if (deferJudge) pendingJudge = [done, out]() { done(out); };
            else done(out);
        };
        h.addRepository = [this](const QString& url, LinkInstallFlow::Host::ChangeDone done) {
            log << QStringLiteral("add ") + url;
            done(addOk, addOk ? QString() : QStringLiteral("failed"), addOk ? QString() : QStringLiteral("no route"));
        };
        h.enableRepository = [this](const QString& url, LinkInstallFlow::Host::ChangeDone done) {
            log << QStringLiteral("enable ") + url;
            urls << url;
            done(enableOk, enableOk ? QString() : QStringLiteral("failed"), {});
        };
        h.awaitCatalog = [this](const QString& url, const QStringList& names,
                                std::function<void(const QStringList&)> done) {
            urls << url;
            QStringList listed;
            for (const QString& n : names) if (catalogLists.contains(n)) listed << n;
            done(listed);
        };
        h.approve = [this](const QString& url, const QVariantMap& shownByApp) {
            urls << url;
            approved = shownByApp;
            log << QStringLiteral("approve ") + shownByApp.keys().join(QLatin1Char(','));
        };
        h.revoke = [this](const QString& url) {
            urls << url;
            log << QStringLiteral("revoke");
        };
        h.handOff = [this](const QString& url, const QStringList& names,
                           std::function<void(bool, const QString&, const QVariantList&)> done) {
            urls << url;
            log << QStringLiteral("handOff ") + names.join(QLatin1Char(','));
            if (!handOffError.isEmpty()) { done(false, handOffError, {}); return; }
            QVariantList results;
            for (const QString& n : names)
                results << QVariantMap{{QStringLiteral("name"), n},
                                       {QStringLiteral("outcome"), outcomes.value(n, QStringLiteral("installed"))},
                                       {QStringLiteral("error"), errors.value(n)}};
            if (deferHandOff) pendingHandOff = [done, results]() { done(true, {}, results); };
            else done(true, {}, results);
        };
        h.showApps = [this]() { log << QStringLiteral("showApps"); };
        h.openApp = [this](const QString& n) { log << QStringLiteral("open ") + n; };
        return h;
    }

    // Changes asked of Basecamp: anything but reads.
    QStringList changes() const
    {
        QStringList out;
        for (const QString& l : log)
            if (!l.startsWith(QStringLiteral("fetch "))) out << l;
        return out;
    }

    void serveStandardRepository()
    {
        bodies.insert(kRepo, QJsonDocument(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("example-apps")},
            {QStringLiteral("displayName"), QStringLiteral("Example Apps")},
            {QStringLiteral("description"), QStringLiteral("Apps for the tests.")},
            {QStringLiteral("homepage"), QStringLiteral("https://apps.example.org/")},
            {QStringLiteral("indexUrl"), kIndex}}).toJson());
        const QJsonArray packages{
            package(QStringLiteral("a_ui"), {version(QStringLiteral("a_ui"), QStringLiteral("1.2.0"), QStringLiteral("ui_qml")),
                                             version(QStringLiteral("a_ui"), QStringLiteral("1.10.0"), QStringLiteral("ui_qml"),
                QJsonObject{{QStringLiteral("dependencies"), QJsonArray{
                                QJsonObject{{QStringLiteral("name"), QStringLiteral("a_module")},
                                            {QStringLiteral("version"), QStringLiteral(">=1.0.0")}},
                                QStringLiteral("have_module"),
                                QStringLiteral("elsewhere_module")}},
                            {QStringLiteral("description"), QStringLiteral("The A app.")},
                            {QStringLiteral("main"), QJsonObject{{QStringLiteral("linux-amd64"), QStringLiteral("a.so")},
                                                                 {QStringLiteral("darwin-arm64"), QStringLiteral("a.dylib")}}}})}),
            package(QStringLiteral("b_ui"), {version(QStringLiteral("b_ui"), QStringLiteral("0.1.0"), QStringLiteral("ui_qml"),
                QJsonObject{{QStringLiteral("icon"), QStringLiteral("https://apps.example.org/b.png")}})}),
            package(QStringLiteral("c_ui"), {version(QStringLiteral("c_ui"), QStringLiteral("0.1.0"), QStringLiteral("ui_qml"))}),
            package(QStringLiteral("plan9_ui"), {version(QStringLiteral("plan9_ui"), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"),
                QJsonObject{{QStringLiteral("main"), QJsonObject{{QStringLiteral("plan9-mips"), QStringLiteral("x.so")}}}})}),
            package(QStringLiteral("a_module"), {version(QStringLiteral("a_module"), QStringLiteral("1.0.0"), QStringLiteral("core"),
                QJsonObject{{QStringLiteral("dependencies"), QJsonArray{QStringLiteral("deep_module")}}})}),
            package(QStringLiteral("deep_module"), {version(QStringLiteral("deep_module"), QStringLiteral("2.0.0"), QStringLiteral("core"))}),
            package(QStringLiteral("have_module"), {version(QStringLiteral("have_module"), QStringLiteral("3.0.0"), QStringLiteral("core"))}),
        };
        bodies.insert(kIndex, QJsonDocument(QJsonObject{{QStringLiteral("packages"), packages}}).toJson());
        catalogLists = {QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui")};
        installed.insert(QStringLiteral("have_module"), QStringLiteral("3.0.0"));
    }

    // A repository of these packages, and nothing else.
    void serve(const QJsonArray& packages)
    {
        bodies.insert(kRepo, QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("example-apps")},
                                                       {QStringLiteral("indexUrl"), kIndex}}).toJson());
        bodies.insert(kIndex, QJsonDocument(QJsonObject{{QStringLiteral("packages"), packages}})
                                  .toJson(QJsonDocument::Compact));
    }

    // One more app in the standard repository's index.
    void addApp(const QString& name)
    {
        QJsonObject index = QJsonDocument::fromJson(bodies.value(kIndex)).object();
        QJsonArray packages = index.value(QStringLiteral("packages")).toArray();
        packages.append(package(name, {version(name, QStringLiteral("0.1.0"), QStringLiteral("ui_qml"))}));
        index.insert(QStringLiteral("packages"), packages);
        bodies.insert(kIndex, QJsonDocument(index).toJson());
        catalogLists << name;
    }
};

QVariantMap rowOf(const LinkInstallFlow& flow, const QString& name)
{
    for (const QVariant& v : flow.state().value(QStringLiteral("apps")).toList())
        if (v.toMap().value(QStringLiteral("name")).toString() == name) return v.toMap();
    return {};
}

QString phaseOf(const LinkInstallFlow& flow)
{
    return flow.state().value(QStringLiteral("phase")).toString();
}

QVariantMap itemOf(const LinkInstallFlow& flow, const QString& name)
{
    for (const QVariant& v : flow.progress().value(QStringLiteral("items")).toList())
        if (v.toMap().value(QStringLiteral("name")).toString() == name) return v.toMap();
    return {};
}

// One of ended()'s `notInstalled`.
QVariantMap notInstalled(const QString& shownAs, const QString& reason)
{
    return {{QStringLiteral("name"), shownAs}, {QStringLiteral("reason"), reason}};
}

QVariantMap progressOf(const LinkInstallFlow& flow)
{
    return flow.progress();
}

QStringList namesOf(const QVariantList& rows)
{
    QStringList out;
    for (const QVariant& r : rows) out << r.toMap().value(QStringLiteral("name")).toString();
    return out;
}

} // namespace

class TestLinkInstallFlow : public QObject
{
    Q_OBJECT

private slots:
    void readyListsTheRepositoryApps();
    void oneAppLinkShowsOnlyThatApp();
    void namedAppsComeFirstInTheLinksOrder();
    void wholeRepositoryChecksEveryApp();
    void appStatuses();
    void iconsComeOnlyFromInstalledCopies();
    void waitsUntilBasecampIsReady();
    void unreachableThenRetry();
    void retryOnlyWhereItCanHelp_data();
    void retryOnlyWhereItCanHelp();
    void notARepositoryIsInvalid();
    void indexMustBeHttps();
    void cancelChangesNothing();
    void confirmAddsApprovesAndHandsOver();
    void confirmRefusesWhatWasNotOffered();
    void confirmRefusesMoreThanTheLimit();
    void confirmRefusedBeforeReady();
    void addFailureInstallsNothing();
    void enableFailureSaysItWasNotEnabled();
    void appMissingFromCatalogIsDropped();
    void alreadyAddedSkipsTheAdd();
    void disabledRepositoryIsTurnedOn();
    void actsOnTheRepositoryAsItWasAdded();
    void sameNameIsFlagged();
    void secondLinkWaitsWhileOneIsLoading();
    void secondLinkWaitsWhileOneIsReady();
    void sameLinkAgainChangesNothing();
    void secondLinkReplacesAProblemAndAbortsItsRead();
    void secondLinkReplacesTheResults();
    void secondLinkWaitsWhileInstalling();
    void nonHttpsRefusedAtStart();
    // v2: Basecamp's verdict, the details behind the drill, the results.
    void trustIsBasecampsOwnCheck();
    void trustIsPerAppNotPerRepository();
    void noPlanToApproveIsNotOffered();
    void aHugeRepositoryIsBounded();
    void aDenseDependencyGraphIsBounded();
    void anAppThatNeedsTooMuchIsBlocked();
    void dependenciesComeAtTheVersionAskedFor();
    void whatItReplacesIsAChange();
    void anIndexOfTooManyReleasesIsNotRead();
    void eachAppSaysWhichReleaseItBrings();
    void anIndexThatTakesTooLongIsNotRead();
    void anAppAfterTheWorkIsDoneIsNotCalledTooLarge();
    void judgedChunksAreOfferedAsTheyCome();
    void readsTheIndexTheDownloaderReads();
    void approvalEndsWithTheBatch();
    void trustBeingCheckedBlocksTheClick();
    void blockedOrUnknownTrustIsNotOffered();
    void packagesSplitIntoInstallHaveAndOutside();
    void detailsComeFromTheIndex();
    void resultsSayWhatHappenedToEachApp();
    void progressFollowsDownloadsAndWhatIsInstalled();
    void aDownloadsProgressSendsNoRows();
    void aSharedPackageCountsForTheFirstThatNeedsIt();
    void hiddenInstallsEndInANotice();
    void theNoticeKnowsWhyEachDidNotInstall();
    void anAppThatCameWithAnotherIsInstalled();
    void theNoticeSaysTheRepositoryWasEnabled();
    void cancelWhileWorkingHides();
    void openOnlyWhatIsInstalled();
    void openClosesTheDialog();
    void carriesTheInstallDialogsWarning();
    void progressCarriesBytesAndTheInstalledIcon();
    void repositoryOnlyAddsAndSaysHowManyApps();
    void applicationsFromADialogWithNothingToInstall();
    void handOffRefusedFailsEveryApp();
};

void TestLinkInstallFlow::readyListsTheRepositoryApps()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));

    const QVariantMap repo = flow.state().value(QStringLiteral("repository")).toMap();
    QCOMPARE(repo.value(QStringLiteral("displayName")).toString(), QStringLiteral("Example Apps"));
    QCOMPARE(repo.value(QStringLiteral("added")).toBool(), false);
    QCOMPARE(repo.value(QStringLiteral("host")).toString(), QStringLiteral("apps.example.org"));

    // Apps only, never a core module; the newest version by number, not order.
    QVERIFY(rowOf(flow, QStringLiteral("a_module")).isEmpty());
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("version")).toString(),
             QStringLiteral("1.10.0"));
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("checked")).toBool(), true);
    QCOMPARE(rowOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("checked")).toBool(), true);
    QCOMPARE(rowOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("checked")).toBool(), false);
    QVERIFY(fake.changes().isEmpty());
}

void TestLinkInstallFlow::oneAppLinkShowsOnlyThatApp()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("b_ui")}));
    QCOMPARE(flow.state().value(QStringLiteral("single")).toBool(), true);
    const QVariantList apps = flow.state().value(QStringLiteral("apps")).toList();
    QCOMPARE(apps.size(), 1);
    QCOMPARE(apps.first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("b_ui"));
    QCOMPARE(apps.first().toMap().value(QStringLiteral("checked")).toBool(), true);
}

void TestLinkInstallFlow::namedAppsComeFirstInTheLinksOrder()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("c_ui"), QStringLiteral("ghost_ui"), QStringLiteral("a_ui")}));
    QStringList order;
    for (const QVariant& v : flow.state().value(QStringLiteral("apps")).toList())
        order.append(v.toMap().value(QStringLiteral("name")).toString());
    QCOMPARE(order.mid(0, 3), (QStringList{QStringLiteral("c_ui"), QStringLiteral("ghost_ui"), QStringLiteral("a_ui")}));
    QVERIFY(order.contains(QStringLiteral("b_ui")));
    QCOMPARE(order.count(QStringLiteral("a_ui")), 1);
}

void TestLinkInstallFlow::wholeRepositoryChecksEveryApp()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("checked")).toBool(), true);
    QCOMPARE(rowOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("checked")).toBool(), true);
    // Never one with no build here.
    QCOMPARE(rowOf(flow, QStringLiteral("plan9_ui")).value(QStringLiteral("checked")).toBool(), false);
}

void TestLinkInstallFlow::appStatuses()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.installed.insert(QStringLiteral("a_ui"), QStringLiteral("1.0.0"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("ghost_ui"),
                               QStringLiteral("a_module"), QStringLiteral("plan9_ui")}));
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("status")).toString(), QStringLiteral("installed"));
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("checked")).toBool(), false);
    QCOMPARE(rowOf(flow, QStringLiteral("ghost_ui")).value(QStringLiteral("status")).toString(), QStringLiteral("not_found"));
    QCOMPARE(rowOf(flow, QStringLiteral("a_module")).value(QStringLiteral("status")).toString(), QStringLiteral("not_app"));
    QCOMPARE(rowOf(flow, QStringLiteral("plan9_ui")).value(QStringLiteral("status")).toString(), QStringLiteral("no_build"));
    QCOMPARE(rowOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("status")).toString(), QStringLiteral("available"));
}

// G1: an icon is decoration, and only the installed copy's. An index's icon
// (b_ui has one) is never shown, and nothing is asked for an app that isn't
// installed.
void TestLinkInstallFlow::iconsComeOnlyFromInstalledCopies()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.installed.insert(QStringLiteral("a_ui"), QStringLiteral("1.0.0"));
    fake.installed.insert(QStringLiteral("c_ui"), QStringLiteral("0.1.0"));
    fake.icons.insert(QStringLiteral("a_ui"), QStringLiteral("file:///profile/plugins/a_ui/icon.png"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("iconSource")).toString(),
             QStringLiteral("file:///profile/plugins/a_ui/icon.png"));
    // Installed with no icon: none, and the dialog draws the monogram.
    QVERIFY(rowOf(flow, QStringLiteral("c_ui")).contains(QStringLiteral("iconSource")));
    QCOMPARE(rowOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("iconSource")).toString(), QString());
    QVERIFY(!rowOf(flow, QStringLiteral("b_ui")).contains(QStringLiteral("iconSource")));
    QVERIFY(!rowOf(flow, QStringLiteral("plan9_ui")).contains(QStringLiteral("iconSource")));
    QStringList asked = fake.iconAsks;
    asked.removeDuplicates();
    asked.sort();
    QCOMPARE(asked, (QStringList{QStringLiteral("a_ui"), QStringLiteral("c_ui")}));
}

void TestLinkInstallFlow::waitsUntilBasecampIsReady()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferReady = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("loading"));
    QVERIFY(fake.log.isEmpty());   // not even read before the catalog is
    fake.pendingReady();
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
}

void TestLinkInstallFlow::unreachableThenRetry()
{
    Fake fake;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("unreachable"));
    // A code, for the dialog to say in words (G11).
    QCOMPARE(flow.state().value(QStringLiteral("reason")).toString(), QStringLiteral("timeout"));
    QVERIFY(!flow.confirm({QStringLiteral("a_ui")}));   // G2: nothing past here
    QVERIFY(fake.changes().isEmpty());

    fake.serveStandardRepository();
    flow.retry();
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
}

// A server that answered with something Basecamp won't read answers the same
// again.
void TestLinkInstallFlow::retryOnlyWhereItCanHelp_data()
{
    QTest::addColumn<bool>("canRetry");
    for (const char* reason : {"timeout", "network", "http"}) QTest::newRow(reason) << true;
    for (const char* reason : {"not_https", "redirect", "too_large"}) QTest::newRow(reason) << false;
}

void TestLinkInstallFlow::retryOnlyWhereItCanHelp()
{
    QFETCH(bool, canRetry);
    Fake fake;
    fake.unread = QString::fromLatin1(QTest::currentDataTag());
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QCOMPARE(phaseOf(flow), QStringLiteral("unreachable"));
    QCOMPARE(flow.state().value(QStringLiteral("reason")).toString(), fake.unread);
    QCOMPARE(flow.state().value(QStringLiteral("canRetry")).toBool(), canRetry);
    fake.serveStandardRepository();
    flow.retry();
    QCOMPARE(phaseOf(flow), canRetry ? QStringLiteral("ready") : QStringLiteral("unreachable"));
    // Not a retry's to say on any other screen.
    if (canRetry) QCOMPARE(flow.state().value(QStringLiteral("canRetry")).toBool(), false);
}

void TestLinkInstallFlow::notARepositoryIsInvalid()
{
    Fake fake;
    fake.bodies.insert(kRepo, QByteArrayLiteral("<html>not json</html>"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QCOMPARE(phaseOf(flow), QStringLiteral("invalid"));
    QCOMPARE(flow.state().value(QStringLiteral("reason")).toString(), QStringLiteral("not_repository"));

    // An index that isn't a package list.
    Fake fake2;
    fake2.serveStandardRepository();
    fake2.bodies.insert(kIndex, QByteArrayLiteral("{\"packages\": 3}"));
    LinkInstallFlow flow2(fake2.host());
    QVERIFY(flow2.start(kRepo, {}));
    QCOMPARE(phaseOf(flow2), QStringLiteral("invalid"));
    QCOMPARE(flow2.state().value(QStringLiteral("reason")).toString(), QStringLiteral("not_index"));
    QVERIFY(!flow2.confirm({}));
}

void TestLinkInstallFlow::indexMustBeHttps()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.bodies.insert(kRepo, QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("x")},
        {QStringLiteral("indexUrl"), QStringLiteral("http://apps.example.org/index.json")}}).toJson());
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QCOMPARE(phaseOf(flow), QStringLiteral("invalid"));
    QCOMPARE(flow.state().value(QStringLiteral("reason")).toString(), QStringLiteral("index_address"));
    for (const QString& l : fake.log) QVERIFY2(!l.contains(QStringLiteral("http://")), qPrintable(l));
}

void TestLinkInstallFlow::cancelChangesNothing()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    flow.cancel();
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
    QVERIFY(!flow.confirm({QStringLiteral("a_ui")}));
    QVERIFY(fake.changes().isEmpty());
    // And a new link can start.
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
}

void TestLinkInstallFlow::confirmAddsApprovesAndHandsOver()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QSignalSpy notices(&flow, &LinkInstallFlow::ended);
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("c_ui")}));   // the person's picks
    // Approved while the batch runs, and only that: dropped when App Manager answers.
    QCOMPARE(fake.changes(), (QStringList{QStringLiteral("add ") + kRepo,
                                          QStringLiteral("approve a_ui,c_ui"),
                                          QStringLiteral("handOff a_ui,c_ui"),
                                          QStringLiteral("revoke")}));
    // What the click approves is what the dialog showed of each: the plan
    // Basecamp's check pinned, and its verdict (G10).
    const QVariantMap shownA = fake.approved.value(QStringLiteral("a_ui")).toMap();
    QCOMPARE(shownA.value(QStringLiteral("plan")).toList(), Fake::planOf(QStringLiteral("a_ui")));
    QCOMPARE(shownA.value(QStringLiteral("trust")).toMap(), Fake::unsignedSummary(QStringLiteral("a_ui")));
    QVERIFY(!fake.approved.contains(QStringLiteral("b_ui")));   // named, but not ticked
    // The dialog stays, now with what happened.
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("added")).toBool(), true);
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
    QCOMPARE(itemOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
    QCOMPARE(notices.count(), 0);
    flow.cancel();   // Done
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
}

void TestLinkInstallFlow::confirmRefusesWhatWasNotOffered()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.installed.insert(QStringLiteral("b_ui"), QStringLiteral("0.1.0"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("ghost_ui")}));
    // Not in the repository, a core module, installed, no build: each refuses the whole click.
    for (const QString& bad : {QStringLiteral("ghost_ui"), QStringLiteral("a_module"),
                               QStringLiteral("b_ui"), QStringLiteral("plan9_ui"),
                               QStringLiteral("other_ui")}) {
        QVERIFY2(!flow.confirm({QStringLiteral("a_ui"), bad}), qPrintable(bad));
    }
    QVERIFY(fake.changes().isEmpty());
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
}

void TestLinkInstallFlow::confirmRefusesMoreThanTheLimit()
{
    Fake fake;
    fake.bodies.insert(kRepo, QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("big")},
                                                        {QStringLiteral("indexUrl"), kIndex}}).toJson());
    QJsonArray packages;
    QStringList all;
    for (int i = 0; i < LinkUrl::kMaxLinkApps + 1; ++i) {
        const QString n = QStringLiteral("app_%1").arg(i);
        all << n;
        packages.append(package(n, {version(n, QStringLiteral("1.0.0"), QStringLiteral("ui_qml"))}));
    }
    fake.bodies.insert(kIndex, QJsonDocument(QJsonObject{{QStringLiteral("packages"), packages}}).toJson());
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    // More than a batch takes: none checked to begin with.
    QCOMPARE(rowOf(flow, QStringLiteral("app_0")).value(QStringLiteral("checked")).toBool(), false);
    QVERIFY(!flow.confirm(all));
    QVERIFY(fake.changes().isEmpty());
    QVERIFY(flow.confirm(all.mid(0, LinkUrl::kMaxLinkApps)));
}

void TestLinkInstallFlow::confirmRefusedBeforeReady()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferReady = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(!flow.confirm({QStringLiteral("a_ui")}));
    QVERIFY(fake.changes().isEmpty());
}

void TestLinkInstallFlow::addFailureInstallsNothing()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.addOk = false;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QSignalSpy notices(&flow, &LinkInstallFlow::ended);
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(fake.changes(), (QStringList{QStringLiteral("add ") + kRepo}));
    // Said on the results, not in a notice: the dialog is up.
    QCOMPARE(notices.count(), 0);
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("repositoryError")).toString(), QStringLiteral("failed"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("repositoryErrorDetail")).toString(), QStringLiteral("no route"));
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
}

// It was added long ago: "the repository wasn't added" would be wrong.
void TestLinkInstallFlow::enableFailureSaysItWasNotEnabled()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.enableOk = false;
    fake.repositories = {QVariantMap{{QStringLiteral("url"), kRepo}, {QStringLiteral("enabled"), false}}};
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(fake.changes(), QStringList{QStringLiteral("enable ") + kRepo});
    QCOMPARE(progressOf(flow).value(QStringLiteral("repositoryError")).toString(), QStringLiteral("failed"));
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("reason")).toString(), QStringLiteral("not_enabled"));
}

void TestLinkInstallFlow::appMissingFromCatalogIsDropped()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.catalogLists = {QStringLiteral("a_ui")};   // Basecamp's own catalog disagrees about b_ui
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QSignalSpy notices(&flow, &LinkInstallFlow::ended);
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(fake.changes().contains(QStringLiteral("handOff a_ui")));
    QVERIFY(fake.changes().contains(QStringLiteral("approve a_ui")));   // never what Basecamp's catalog lacks
    QVERIFY(!fake.changes().contains(QStringLiteral("handOff a_ui,b_ui")));
    QCOMPARE(notices.count(), 0);
    // Never looked up elsewhere: it failed, and says why.
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("reason")).toString(), QStringLiteral("not_listed"));
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
}

void TestLinkInstallFlow::alreadyAddedSkipsTheAdd()
{
    Fake fake;
    fake.serveStandardRepository();
    // Spelled differently, the same repository (package_downloader's normalisation).
    fake.repositories = {QVariantMap{{QStringLiteral("url"), QStringLiteral("https://APPS.example.org:443/logos-repo.json")},
                                     {QStringLiteral("enabled"), true},
                                     {QStringLiteral("displayName"), QStringLiteral("Example Apps")}}};
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(flow.state().value(QStringLiteral("repository")).toMap().value(QStringLiteral("added")).toBool(), true);
    // Itself is not "another repository with the same name".
    QVERIFY(flow.state().value(QStringLiteral("repository")).toMap().value(QStringLiteral("sameNameAs")).toString().isEmpty());
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    for (const QString& l : fake.changes()) QVERIFY2(!l.startsWith(QStringLiteral("add ")), qPrintable(l));
    QCOMPARE(progressOf(flow).value(QStringLiteral("added")).toBool(), false);
    // Nothing runs on the results: another link replaces them.
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    // Nothing to add and nothing checked: nothing to do, refused.
    QVERIFY(!flow.confirm({}));
}

void TestLinkInstallFlow::disabledRepositoryIsTurnedOn()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.repositories = {QVariantMap{{QStringLiteral("url"), kRepo}, {QStringLiteral("enabled"), false}}};
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QVERIFY(fake.changes().contains(QStringLiteral("enable ") + kRepo));
}

// package_downloader keeps a repository's address as it was given, so that is
// the one its catalogue, its settings and the approval go by.
void TestLinkInstallFlow::actsOnTheRepositoryAsItWasAdded()
{
    const QString asAdded = QStringLiteral("https://Apps.example.org:443/logos-repo.json");
    Fake fake;
    fake.serveStandardRepository();
    fake.repositories = {QVariantMap{{QStringLiteral("url"), asAdded}, {QStringLiteral("enabled"), false}}};
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    // Turned on, looked for, approved, handed over and revoked.
    QCOMPARE(fake.urls, QStringList(5, asAdded));
    // What was judged is what that repository lists.
    for (const QVariant& r : fake.judgedPlans.value(QStringLiteral("a_ui")).toList())
        QCOMPARE(r.toMap().value(QStringLiteral("repositoryUrl")).toString(), asAdded);
}

void TestLinkInstallFlow::sameNameIsFlagged()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.repositories = {QVariantMap{{QStringLiteral("url"), QStringLiteral("https://other.example/logos-repo.json")},
                                     {QStringLiteral("enabled"), true},
                                     {QStringLiteral("displayName"), QStringLiteral("Example Apps")}}};
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(flow.state().value(QStringLiteral("repository")).toMap().value(QStringLiteral("sameNameAs")).toString(),
             QStringLiteral("Example Apps"));
}

namespace {
const QString kOther = QStringLiteral("https://other.example/logos-repo.json");

QString urlOf(const LinkInstallFlow& flow)
{
    return flow.state().value(QStringLiteral("repository")).toMap().value(QStringLiteral("url")).toString();
}
} // namespace

// Still reading the repository: the dialog is up and will ask, so a second
// link never repoints it (G10). It says another link came; nothing of the
// second is read.
void TestLinkInstallFlow::secondLinkWaitsWhileOneIsLoading()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.bodies.insert(kOther, fake.bodies.value(kRepo));
    fake.deferReady = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("loading"));
    QVERIFY(flow.start(kOther, {QStringLiteral("b_ui")}));   // answered in the dialog
    QCOMPARE(urlOf(flow), kRepo);
    QCOMPARE(flow.state().value(QStringLiteral("anotherLink")).toBool(), true);
    fake.pendingReady();
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QCOMPARE(urlOf(flow), kRepo);
    QVERIFY(!fake.log.contains(QStringLiteral("fetch ") + kOther));
    QVERIFY(fake.changes().isEmpty());
}

// The confirm screen: the button the person is about to press stays theirs
// (Basecamp never repoints a dialog under the cursor).
void TestLinkInstallFlow::secondLinkWaitsWhileOneIsReady()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.bodies.insert(kOther, fake.bodies.value(kRepo));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    const QVariantList apps = flow.state().value(QStringLiteral("apps")).toList();
    QVERIFY(flow.start(kOther, {QStringLiteral("b_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QCOMPARE(urlOf(flow), kRepo);
    QCOMPARE(flow.state().value(QStringLiteral("apps")).toList(), apps);
    QCOMPARE(flow.state().value(QStringLiteral("anotherLink")).toBool(), true);
    QVERIFY(!fake.log.contains(QStringLiteral("fetch ") + kOther));
    // The click is still for what it shows.
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(fake.changes().first(), QStringLiteral("add ") + kRepo);
}

// The same link again (a double click in the browser): nothing to say.
void TestLinkInstallFlow::sameLinkAgainChangesNothing()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QSignalSpy changed(&flow, &LinkInstallFlow::stateChanged);
    QVERIFY(flow.start(QStringLiteral("https://APPS.example.org:443/logos-repo.json"), {QStringLiteral("a_ui")}));
    QCOMPARE(changed.count(), 0);
    QCOMPARE(flow.state().value(QStringLiteral("anotherLink")).toBool(), false);
}

// A problem screen has nothing to answer: a second link replaces it, and a
// read still under way for the first is aborted (G12).
void TestLinkInstallFlow::secondLinkReplacesAProblemAndAbortsItsRead()
{
    Fake fake;
    fake.bodies.insert(kOther, QByteArrayLiteral("<html>not json</html>"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kOther, {}));
    QCOMPARE(phaseOf(flow), QStringLiteral("invalid"));
    fake.serveStandardRepository();
    fake.deferFetch = true;
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(urlOf(flow), kRepo);
    QCOMPARE(fake.aborts, 0);
    flow.cancel();   // the read of kRepo is under way
    QCOMPARE(fake.aborts, 1);
    QVERIFY(!fake.pendingFetch);
}

// The results screen: nothing runs any more, so it counts as nothing
// started and the second link replaces it.
void TestLinkInstallFlow::secondLinkReplacesTheResults()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.bodies.insert(kOther, fake.bodies.value(kRepo));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    const QStringList before = fake.changes();
    QVERIFY(flow.start(kOther, {QStringLiteral("b_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QCOMPARE(urlOf(flow), kOther);
    QCOMPARE(fake.changes(), before);
}

// An add or install running: never swapped (G2). The open dialog says why
// the new link didn't open; nothing is asked for it.
void TestLinkInstallFlow::secondLinkWaitsWhileInstalling()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.bodies.insert(kOther, fake.bodies.value(kRepo));
    fake.deferHandOff = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("working"));
    const QStringList before = fake.changes();
    QVERIFY(flow.start(kOther, {QStringLiteral("b_ui")}));   // answered in the dialog
    QCOMPARE(phaseOf(flow), QStringLiteral("working"));
    QCOMPARE(urlOf(flow), kRepo);
    QCOMPARE(flow.state().value(QStringLiteral("anotherLink")).toBool(), true);
    QVERIFY(!fake.log.contains(QStringLiteral("fetch ") + kOther));
    QCOMPARE(fake.changes(), before);
    // The results still say it; a link after them replaces them.
    fake.pendingHandOff();
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(flow.state().value(QStringLiteral("anotherLink")).toBool(), true);
    QVERIFY(flow.start(kOther, {QStringLiteral("b_ui")}));
    QCOMPARE(urlOf(flow), kOther);
    QCOMPARE(flow.state().value(QStringLiteral("anotherLink")).toBool(), false);
}

void TestLinkInstallFlow::nonHttpsRefusedAtStart()
{
    Fake fake;
    LinkInstallFlow flow(fake.host());
    QSignalSpy refusals(&flow, &LinkInstallFlow::refused);
    QVERIFY(!flow.start(QStringLiteral("http://apps.example.org/logos-repo.json"), {}));
    QCOMPARE(refusals.count(), 1);
    QCOMPARE(refusals.first().at(0).toString(), QStringLiteral("address"));
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
    QVERIFY(fake.log.isEmpty());
}


// ── v2 ──────────────────────────────────────────────────────────────────────

namespace {

QVariantMap summaryWith(const QString& app, const QVariantMap& verdict, bool blocked = false,
                        const QVariantList& packages = {})
{
    return {{QStringLiteral("byName"), QVariantMap{{app, verdict}}},
            {QStringLiteral("blocked"), blocked},
            {QStringLiteral("packages"), packages}};
}

QVariantMap verdict(const QString& status, const QString& publisher = {})
{
    QVariantMap v{{QStringLiteral("status"), status}};
    if (!publisher.isEmpty()) v.insert(QStringLiteral("publisher"), publisher);
    return v;
}

} // namespace

void TestLinkInstallFlow::trustIsBasecampsOwnCheck()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.verdicts.insert(QStringLiteral("a_ui"), summaryWith(QStringLiteral("a_ui"),
                                                             verdict(QStringLiteral("untrusted"), QStringLiteral("Acme"))));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    // Each app installable here is judged as it would be installed: what it
    // downloads from this repository, in the order it would install, itself
    // last; never what is installed already or what this repository doesn't
    // have.
    QVERIFY(fake.judgedPlans.contains(QStringLiteral("a_ui")));
    QVERIFY(fake.judgedPlans.contains(QStringLiteral("b_ui")));
    QVERIFY(!fake.judgedPlans.contains(QStringLiteral("plan9_ui")));
    const QVariantList plan = fake.judgedPlans.value(QStringLiteral("a_ui")).toList();
    QCOMPARE(namesOf(plan), (QStringList{QStringLiteral("deep_module"), QStringLiteral("a_module"), QStringLiteral("a_ui")}));
    const QVariantMap itself = plan.last().toMap();
    QCOMPARE(itself.value(QStringLiteral("version")).toString(), QStringLiteral("1.10.0"));
    QCOMPARE(itself.value(QStringLiteral("repositoryUrl")).toString(), kRepo);
    QCOMPARE(itself.value(QStringLiteral("versions")).toList().size(), 2);
    // The verdict on the row is Basecamp's, not the index's say.
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("trust")).toMap()
                 .value(QStringLiteral("status")).toString(), QStringLiteral("untrusted"));
    QCOMPARE(flow.state().value(QStringLiteral("judging")).toBool(), false);
}

// The repository-level verdict is the dialog's to work out from what is
// ticked (thread on #676: unticked apps don't speak for the click). The flow
// gives each app its own verdict and no repository-wide one.
void TestLinkInstallFlow::trustIsPerAppNotPerRepository()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.verdicts.insert(QStringLiteral("c_ui"), summaryWith(QStringLiteral("c_ui"),
                                                             verdict(QStringLiteral("trusted"), QStringLiteral("Logos"))));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QVERIFY(!flow.state().value(QStringLiteral("repository")).toMap().contains(QStringLiteral("trust")));
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("trust")).toMap()
                 .value(QStringLiteral("status")).toString(), QStringLiteral("unsigned"));
    QCOMPARE(rowOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("trust")).toMap()
                 .value(QStringLiteral("status")).toString(), QStringLiteral("trusted"));
    QVERIFY(!rowOf(flow, QStringLiteral("a_ui")).contains(QStringLiteral("ownTrust")));
}

// What a click approves is pinned by Basecamp's check; an app it answered no
// plan for can't be approved, so it isn't offered (G2, G10).
void TestLinkInstallFlow::noPlanToApproveIsNotOffered()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.planless = {QStringLiteral("b_ui")};
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QCOMPARE(rowOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("status")).toString(), QStringLiteral("blocked"));
    QVERIFY(!flow.confirm({QStringLiteral("b_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
}

// A repository may list thousands of apps: the dialog lists what the link
// named and then at most kMaxListedApps in all, says how many it left out,
// and Basecamp judges them kJudgeChunk at a time, ticked ones first (G12).
void TestLinkInstallFlow::aHugeRepositoryIsBounded()
{
    Fake fake;
    fake.bodies.insert(kRepo, QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("huge")},
                                                        {QStringLiteral("indexUrl"), kIndex}}).toJson());
    const int count = 3000;
    QJsonArray packages;
    for (int i = 0; i < count; ++i) {
        const QString n = QStringLiteral("app_%1").arg(i, 4, 10, QLatin1Char('0'));
        packages.append(package(n, {version(n, QStringLiteral("1.0.0"), QStringLiteral("ui_qml"))}));
    }
    fake.bodies.insert(kIndex, QJsonDocument(QJsonObject{{QStringLiteral("packages"), packages}}).toJson());
    fake.deferJudge = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("app_2999"), QStringLiteral("app_1500")}));
    const QVariantList apps = flow.state().value(QStringLiteral("apps")).toList();
    QCOMPARE(apps.size(), LinkInstallFlow::kMaxListedApps);
    QCOMPARE(namesOf(apps).mid(0, 2), (QStringList{QStringLiteral("app_2999"), QStringLiteral("app_1500")}));
    const QVariantMap repo = flow.state().value(QStringLiteral("repository")).toMap();
    QCOMPARE(repo.value(QStringLiteral("appCount")).toInt(), count);
    QCOMPARE(repo.value(QStringLiteral("unlisted")).toInt(), count - LinkInstallFlow::kMaxListedApps);
    // One chunk at a time, the ticked (named) ones in the first.
    QCOMPARE(fake.judgeCalls.size(), 1);
    QCOMPARE(fake.judgeCalls.first().size(), LinkInstallFlow::kJudgeChunk);
    QVERIFY(fake.judgeCalls.first().contains(QStringLiteral("app_2999")));
    QVERIFY(fake.judgeCalls.first().contains(QStringLiteral("app_1500")));
    int calls = 1;
    while (fake.pendingJudge) {
        const auto next = std::exchange(fake.pendingJudge, {});
        next();
        if (fake.pendingJudge) ++calls;
    }
    QCOMPARE(calls, LinkInstallFlow::kMaxListedApps / LinkInstallFlow::kJudgeChunk);
    QCOMPARE(fake.judgedPlans.size(), LinkInstallFlow::kMaxListedApps);
    QCOMPARE(flow.state().value(QStringLiteral("judging")).toBool(), false);
}

// Reading a link's index is all a page needs to have Basecamp do this work,
// on the GUI thread: every one of 800 apps needing the 799 others is refused,
// not walked.
void TestLinkInstallFlow::aDenseDependencyGraphIsBounded()
{
    const int count = 800;
    const auto nameOf = [](int i) { return QStringLiteral("app_%1").arg(i, 3, 10, QLatin1Char('0')); };
    QJsonArray packages;
    for (int i = 0; i < count; ++i) {
        QJsonArray needs;
        for (int j = 0; j < count; ++j)
            if (j != i) needs.append(nameOf(j));
        packages.append(package(nameOf(i), {version(nameOf(i), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"),
                                                    QJsonObject{{QStringLiteral("dependencies"), needs}})}));
    }
    Fake fake;
    fake.serve(packages);
    QVERIFY(fake.bodies.value(kIndex).size() < LinkInstallFlow::kMaxIndexBytes);   // it is read at all
    LinkInstallFlow flow(fake.host());
    QElapsedTimer clock;
    clock.start();
    QVERIFY(flow.start(kRepo, {}));
    const qint64 took = clock.elapsed();
    qInfo() << "read, planned and listed in" << took << "ms";
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    for (const QVariant& r : flow.state().value(QStringLiteral("apps")).toList()) {
        QCOMPARE(r.toMap().value(QStringLiteral("status")).toString(), QStringLiteral("blocked"));
        QCOMPARE(r.toMap().value(QStringLiteral("problem")).toString(), QStringLiteral("too_large"));
        QVERIFY(r.toMap().value(QStringLiteral("packages")).toList().isEmpty());
    }
    QVERIFY(fake.judgeCalls.isEmpty());
    QVERIFY2(took < 5000, qPrintable(QString::number(took)));
}

// Too large to plan: shown, with why, and never offered.
void TestLinkInstallFlow::anAppThatNeedsTooMuchIsBlocked()
{
    // Each module needs the next: 400 packages, one dependency each.
    QJsonArray packages;
    const auto module = [](int i) { return QStringLiteral("m_%1").arg(i); };
    packages.append(package(QStringLiteral("deep_ui"), {version(QStringLiteral("deep_ui"), QStringLiteral("1.0.0"),
        QStringLiteral("ui_qml"), QJsonObject{{QStringLiteral("dependencies"), QJsonArray{module(0)}}})}));
    packages.append(package(QStringLiteral("fine_ui"), {version(QStringLiteral("fine_ui"), QStringLiteral("1.0.0"),
        QStringLiteral("ui_qml"))}));
    for (int i = 0; i < 400; ++i)
        packages.append(package(module(i), {version(module(i), QStringLiteral("1.0.0"), QStringLiteral("core"),
            QJsonObject{{QStringLiteral("dependencies"), QJsonArray{module(i + 1)}}})}));
    Fake fake;
    fake.serve(packages);
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("deep_ui"), QStringLiteral("fine_ui")}));
    const QVariantMap deep = rowOf(flow, QStringLiteral("deep_ui"));
    QCOMPARE(deep.value(QStringLiteral("status")).toString(), QStringLiteral("blocked"));
    QCOMPARE(deep.value(QStringLiteral("problem")).toString(), QStringLiteral("too_large"));
    QCOMPARE(deep.value(QStringLiteral("checked")).toBool(), false);
    QCOMPARE(rowOf(flow, QStringLiteral("fine_ui")).value(QStringLiteral("status")).toString(),
             QStringLiteral("available"));
    QVERIFY(!flow.confirm({QStringLiteral("deep_ui")}));
    QVERIFY(fake.changes().isEmpty());
}

// The version a manifest asks for is the one shown and judged, as Basecamp
// would resolve it, not simply the newest.
void TestLinkInstallFlow::dependenciesComeAtTheVersionAskedFor()
{
    const auto core = [](const QString& v) {
        return version(QStringLiteral("lib_module"), v, QStringLiteral("core"));
    };
    Fake fake;
    fake.serve({package(QStringLiteral("x_ui"), {version(QStringLiteral("x_ui"), QStringLiteral("1.0.0"),
                    QStringLiteral("ui_qml"), QJsonObject{{QStringLiteral("dependencies"), QJsonArray{
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("lib_module")},
                                    {QStringLiteral("version"), QStringLiteral("~1.2.0")}}}}})}),
                package(QStringLiteral("lib_module"), {core(QStringLiteral("2.0.0")), core(QStringLiteral("1.2.4")),
                                                       core(QStringLiteral("1.2.5-rc.1")), core(QStringLiteral("1.2.0"))})});
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("x_ui")}));
    const QVariantList brings = rowOf(flow, QStringLiteral("x_ui")).value(QStringLiteral("packages")).toList();
    QCOMPARE(brings.size(), 1);
    QCOMPARE(brings.first().toMap().value(QStringLiteral("version")).toString(), QStringLiteral("1.2.4"));
    const QVariantList judged = fake.judgedPlans.value(QStringLiteral("x_ui")).toList();
    QCOMPARE(namesOf(judged), (QStringList{QStringLiteral("lib_module"), QStringLiteral("x_ui")}));
    QCOMPARE(judged.first().toMap().value(QStringLiteral("version")).toString(), QStringLiteral("1.2.4"));
}

// While some apps are still being judged, those judged already can be
// clicked; a pending one can't.
void TestLinkInstallFlow::judgedChunksAreOfferedAsTheyCome()
{
    Fake fake;
    fake.bodies.insert(kRepo, QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("big")},
                                                        {QStringLiteral("indexUrl"), kIndex}}).toJson());
    QJsonArray packages;
    for (int i = 0; i < LinkInstallFlow::kJudgeChunk + 2; ++i) {
        const QString n = QStringLiteral("app_%1").arg(i, 2, 10, QLatin1Char('0'));
        packages.append(package(n, {version(n, QStringLiteral("1.0.0"), QStringLiteral("ui_qml"))}));
    }
    fake.bodies.insert(kIndex, QJsonDocument(QJsonObject{{QStringLiteral("packages"), packages}}).toJson());
    fake.deferJudge = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    const auto first = std::exchange(fake.pendingJudge, {});
    first();
    QCOMPARE(flow.state().value(QStringLiteral("judging")).toBool(), true);
    const QString last = QStringLiteral("app_%1").arg(LinkInstallFlow::kJudgeChunk + 1, 2, 10, QLatin1Char('0'));
    QCOMPARE(rowOf(flow, last).value(QStringLiteral("trust")).toMap().value(QStringLiteral("pending")).toBool(), true);
    QVERIFY(!flow.confirm({QStringLiteral("app_00"), last}));
    QVERIFY(fake.changes().isEmpty());
    fake.pendingJudge();
    QCOMPARE(flow.state().value(QStringLiteral("judging")).toBool(), false);
    QVERIFY(flow.confirm({QStringLiteral("app_00"), last}));
}

// The index the downloader reads: an https entry of indexUrls wins over
// indexUrl, as package_downloader picks it. A repository merging other
// catalogues (includesUrl) can't be installed from a link yet.
void TestLinkInstallFlow::readsTheIndexTheDownloaderReads()
{
    Fake fake;
    fake.serveStandardRepository();
    const QString mirror = QStringLiteral("https://mirror.example.org/index.json");
    fake.bodies.insert(mirror, fake.bodies.value(kIndex));
    fake.bodies.insert(kRepo, QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("example-apps")},
        {QStringLiteral("indexUrl"), kIndex},
        {QStringLiteral("indexUrls"), QJsonArray{QStringLiteral("logos://zQm-not-https"), mirror}}}).toJson());
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QVERIFY(fake.log.contains(QStringLiteral("fetch ") + mirror));
    QVERIFY(!fake.log.contains(QStringLiteral("fetch ") + kIndex));

    Fake merged;
    merged.serveStandardRepository();
    merged.bodies.insert(kRepo, QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("example-apps")},
        {QStringLiteral("indexUrl"), kIndex},
        {QStringLiteral("includesUrl"), QStringLiteral("https://apps.example.org/includes.json")}}).toJson());
    LinkInstallFlow flow2(merged.host());
    QVERIFY(flow2.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow2), QStringLiteral("invalid"));
    QCOMPARE(flow2.state().value(QStringLiteral("reason")).toString(), QStringLiteral("includes"));
    QVERIFY(!merged.log.contains(QStringLiteral("fetch ") + kIndex));
    QVERIFY(!flow2.confirm({QStringLiteral("a_ui")}));

    Fake none;
    none.serveStandardRepository();
    none.bodies.insert(kRepo, QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("x")}}).toJson());
    LinkInstallFlow flow3(none.host());
    QVERIFY(flow3.start(kRepo, {}));
    QCOMPARE(flow3.state().value(QStringLiteral("reason")).toString(), QStringLiteral("index_missing"));
}

// Refused or failed hand-off: the approval goes too, so nothing it covered can
// skip the install dialog later.
void TestLinkInstallFlow::approvalEndsWithTheBatch()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferHandOff = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(fake.changes().last(), QStringLiteral("handOff a_ui"));   // held while it runs
    fake.pendingHandOff();
    QCOMPARE(fake.changes().last(), QStringLiteral("revoke"));

    Fake refused;
    refused.serveStandardRepository();
    refused.handOffError = QStringLiteral("bad_request");
    LinkInstallFlow flow2(refused.host());
    QVERIFY(flow2.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow2.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(refused.changes().last(), QStringLiteral("revoke"));
}

void TestLinkInstallFlow::trustBeingCheckedBlocksTheClick()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferJudge = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QCOMPARE(flow.state().value(QStringLiteral("judging")).toBool(), true);
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("trust")).toMap()
                 .value(QStringLiteral("pending")).toBool(), true);
    // G2: not judged yet is not installable yet.
    QVERIFY(!flow.confirm({QStringLiteral("a_ui")}));
    QVERIFY(fake.changes().isEmpty());
    fake.pendingJudge();
    QCOMPARE(flow.state().value(QStringLiteral("judging")).toBool(), false);
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
}

void TestLinkInstallFlow::blockedOrUnknownTrustIsNotOffered()
{
    Fake fake;
    fake.serveStandardRepository();
    // Damaged, couldn't be checked, or something it brings blocks it.
    fake.verdicts.insert(QStringLiteral("a_ui"), summaryWith(QStringLiteral("a_ui"), verdict(QStringLiteral("invalid")), true));
    fake.verdicts.insert(QStringLiteral("b_ui"), summaryWith(QStringLiteral("b_ui"), verdict(QStringLiteral("unknown"))));
    fake.verdicts.insert(QStringLiteral("c_ui"), summaryWith(QStringLiteral("c_ui"), verdict(QStringLiteral("unsigned")), false,
        {QVariantMap{{QStringLiteral("name"), QStringLiteral("evil_module")}, {QStringLiteral("status"), QStringLiteral("invalid")}}}));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui")}));
    for (const QString& n : {QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui")}) {
        QCOMPARE(rowOf(flow, n).value(QStringLiteral("status")).toString(), QStringLiteral("blocked"));
        QCOMPARE(rowOf(flow, n).value(QStringLiteral("checked")).toBool(), false);
        QVERIFY2(!flow.confirm({n}), qPrintable(n));
    }
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("blockedBy")).toString(), QStringLiteral("a_ui"));
    QCOMPARE(rowOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("blockedBy")).toString(), QStringLiteral("evil_module"));
    QVERIFY(fake.changes().isEmpty());
}

void TestLinkInstallFlow::packagesSplitIntoInstallHaveAndOutside()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QHash<QString, QVariantMap> byName;
    for (const QVariant& v : rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("packages")).toList())
        byName.insert(v.toMap().value(QStringLiteral("name")).toString(), v.toMap());
    QCOMPARE(byName.value(QStringLiteral("a_module")).value(QStringLiteral("state")).toString(), QStringLiteral("install"));
    QCOMPARE(byName.value(QStringLiteral("deep_module")).value(QStringLiteral("state")).toString(), QStringLiteral("install"));
    QCOMPARE(byName.value(QStringLiteral("have_module")).value(QStringLiteral("state")).toString(), QStringLiteral("have"));
    QCOMPARE(byName.value(QStringLiteral("have_module")).value(QStringLiteral("version")).toString(), QStringLiteral("3.0.0"));
    QCOMPARE(byName.value(QStringLiteral("elsewhere_module")).value(QStringLiteral("state")).toString(), QStringLiteral("outside"));
    QCOMPARE(byName.size(), 4);
    // What the click downloads: the app and the two it brings from here.
    QCOMPARE(rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("downloadSize")).toLongLong(), 3 * 2048);
}

void TestLinkInstallFlow::detailsComeFromTheIndex()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    const QVariantMap a = rowOf(flow, QStringLiteral("a_ui"));
    QCOMPARE(a.value(QStringLiteral("description")).toString(), QStringLiteral("The A app."));
    QCOMPARE(a.value(QStringLiteral("platforms")).toStringList(),
             (QStringList{QStringLiteral("darwin-arm64"), QStringLiteral("linux-amd64")}));
    // No native part: it runs anywhere Basecamp does.
    QCOMPARE(rowOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("platforms")).toStringList(), QStringList{});
    const QVariantMap repo = flow.state().value(QStringLiteral("repository")).toMap();
    QCOMPARE(repo.value(QStringLiteral("description")).toString(), QStringLiteral("Apps for the tests."));
    QCOMPARE(repo.value(QStringLiteral("homepage")).toString(), QStringLiteral("https://apps.example.org/"));
    QCOMPARE(repo.value(QStringLiteral("appCount")).toInt(), 4);

    // A homepage that isn't https is not shown.
    Fake fake2;
    fake2.serveStandardRepository();
    fake2.bodies.insert(kRepo, QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("x")}, {QStringLiteral("homepage"), QStringLiteral("javascript:alert(1)")},
        {QStringLiteral("indexUrl"), kIndex}}).toJson());
    LinkInstallFlow flow2(fake2.host());
    QVERIFY(flow2.start(kRepo, {}));
    QVERIFY(flow2.state().value(QStringLiteral("repository")).toMap().value(QStringLiteral("homepage")).toString().isEmpty());
}

void TestLinkInstallFlow::resultsSayWhatHappenedToEachApp()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.catalogLists << QStringLiteral("a_ui");
    fake.outcomes.insert(QStringLiteral("b_ui"), QStringLiteral("failed"));
    fake.errors.insert(QStringLiteral("b_ui"), QStringLiteral("b_ui v0.1.0 is not signed as you approved it, so nothing was installed."));
    fake.outcomes.insert(QStringLiteral("c_ui"), QStringLiteral("cancelled"));
    fake.addApp(QStringLiteral("d_ui"));   // listed, not named by the link, left unticked
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui"),
                               QStringLiteral("ghost_ui"), QStringLiteral("plan9_ui")}));
    QCOMPARE(rowOf(flow, QStringLiteral("d_ui")).value(QStringLiteral("status")).toString(), QStringLiteral("available"));
    QCOMPARE(rowOf(flow, QStringLiteral("d_ui")).value(QStringLiteral("checked")).toBool(), false);
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
    const QVariantMap b = itemOf(flow, QStringLiteral("b_ui"));
    QCOMPARE(b.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
    QVERIFY(b.value(QStringLiteral("error")).toString().contains(QStringLiteral("not signed as you approved")));
    QCOMPARE(itemOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("skipped"));
    QCOMPARE(itemOf(flow, QStringLiteral("c_ui")).value(QStringLiteral("reason")).toString(), QStringLiteral("cancelled"));
    // What the link named and the dialog couldn't install is skipped, with why.
    QCOMPARE(itemOf(flow, QStringLiteral("ghost_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("skipped"));
    QCOMPARE(itemOf(flow, QStringLiteral("ghost_ui")).value(QStringLiteral("reason")).toString(), QStringLiteral("not_found"));
    QCOMPARE(itemOf(flow, QStringLiteral("plan9_ui")).value(QStringLiteral("reason")).toString(), QStringLiteral("no_build"));
    // A row the link didn't name and nobody ticked isn't a result.
    QVERIFY(itemOf(flow, QStringLiteral("d_ui")).isEmpty());
    QCOMPARE(progressOf(flow).value(QStringLiteral("items")).toList().size(), 5);
}

void TestLinkInstallFlow::progressFollowsDownloadsAndWhatIsInstalled()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferHandOff = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("working"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("step")).toString(), QStringLiteral("installing"));
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("waiting"));
    // A package a_ui brings starts downloading: a_ui is on its way.
    flow.packageProgress(QStringLiteral("a_module"), 1024, 2048);
    QVariantMap a = itemOf(flow, QStringLiteral("a_ui"));
    QCOMPARE(a.value(QStringLiteral("state")).toString(), QStringLiteral("installing"));
    QVERIFY(a.value(QStringLiteral("fraction")).toDouble() > 0.0);
    QVERIFY(a.value(QStringLiteral("fraction")).toDouble() < 0.9);
    // A package nobody here brings changes nothing.
    flow.packageProgress(QStringLiteral("unrelated"), 1, 2);
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("waiting"));
    // Installed on disk, by package_manager's list: it says so before the batch ends.
    fake.installed.insert(QStringLiteral("a_ui"), QStringLiteral("1.10.0"));
    flow.installedChanged();
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
    // b_ui's turn: one that started and isn't on disk when the next starts has ended without installing.
    flow.packageProgress(QStringLiteral("b_ui"), 10, 100);
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installing"));
    fake.pendingHandOff();
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
}

// Every chunk of a download reports here: the dialog's lists (each app with
// each package it brings) aren't sent again for it.
void TestLinkInstallFlow::aDownloadsProgressSendsNoRows()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferHandOff = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QSignalSpy rows(&flow, &LinkInstallFlow::stateChanged);
    for (int i = 1; i <= 100; ++i) flow.packageProgress(QStringLiteral("a_ui"), i, 100);
    QCOMPARE(rows.count(), 0);
    QVERIFY(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("fraction")).toDouble() > 0.8);
}

// An installed copy no app of the link can use: what would come in its place
// is said, and judged with the rest. "Already have" would be a guess, and the
// install would stop at the install dialog with no word why.
void TestLinkInstallFlow::whatItReplacesIsAChange()
{
    const auto needs = [](const QString& range) {
        return QJsonObject{{QStringLiteral("dependencies"),
                            QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("lib_module")},
                                                   {QStringLiteral("version"), range}}}}};
    };
    const auto lib = [](const QString& v) { return version(QStringLiteral("lib_module"), v, QStringLiteral("core")); };
    Fake fake;
    fake.serve({package(QStringLiteral("up_ui"), {version(QStringLiteral("up_ui"), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"), needs(QStringLiteral("^2.0.0")))}),
                package(QStringLiteral("down_ui"), {version(QStringLiteral("down_ui"), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"), needs(QStringLiteral("~1.0.0")))}),
                package(QStringLiteral("fine_ui"), {version(QStringLiteral("fine_ui"), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"), needs(QStringLiteral("^1.0.0")))}),
                package(QStringLiteral("lib_module"), {lib(QStringLiteral("1.0.3")), lib(QStringLiteral("1.4.0")), lib(QStringLiteral("2.1.0"))})});
    fake.installed.insert(QStringLiteral("lib_module"), QStringLiteral("1.2.0"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    const auto lib_ = [&flow](const QString& app) {
        return rowOf(flow, app).value(QStringLiteral("packages")).toList().first().toMap();
    };
    QCOMPARE(lib_(QStringLiteral("up_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("change"));
    QCOMPARE(lib_(QStringLiteral("up_ui")).value(QStringLiteral("action")).toString(), QStringLiteral("upgrade"));
    QCOMPARE(lib_(QStringLiteral("up_ui")).value(QStringLiteral("from")).toString(), QStringLiteral("1.2.0"));
    QCOMPARE(lib_(QStringLiteral("up_ui")).value(QStringLiteral("version")).toString(), QStringLiteral("2.1.0"));
    QCOMPARE(rowOf(flow, QStringLiteral("up_ui")).value(QStringLiteral("downloadSize")).toInt(), 2 * 2048);
    QCOMPARE(namesOf(fake.judgedPlans.value(QStringLiteral("up_ui")).toList()),
             (QStringList{QStringLiteral("lib_module"), QStringLiteral("up_ui")}));
    QCOMPARE(lib_(QStringLiteral("down_ui")).value(QStringLiteral("action")).toString(), QStringLiteral("downgrade"));
    QCOMPARE(lib_(QStringLiteral("down_ui")).value(QStringLiteral("version")).toString(), QStringLiteral("1.0.3"));
    QCOMPARE(lib_(QStringLiteral("fine_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("have"));
    QVERIFY(!lib_(QStringLiteral("fine_ui")).contains(QStringLiteral("action")));
}

void TestLinkInstallFlow::anIndexOfTooManyReleasesIsNotRead()
{
    QJsonArray releases;
    for (int i = 0; i <= linkplan::kMaxReleases; ++i)
        releases.append(QJsonObject{{QStringLiteral("manifest"), QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0.%1").arg(i)}}}});
    Fake fake;
    fake.serve({package(QStringLiteral("a_ui"), releases)});
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QCOMPARE(phaseOf(flow), QStringLiteral("unreachable"));
    QCOMPARE(flow.state().value(QStringLiteral("reason")).toString(), QStringLiteral("too_large"));
}

// Two apps need two releases of lib_module: each says its own, and which
// build it is, so the dialog can list both.
void TestLinkInstallFlow::eachAppSaysWhichReleaseItBrings()
{
    const auto lib = [](const QString& v) {
        QJsonObject release = version(QStringLiteral("lib_module"), v, QStringLiteral("core"));
        release.insert(QStringLiteral("rootHash"), QStringLiteral("hash-of-") + v);
        return release;
    };
    const auto app = [](const QString& name, const QString& range) {
        QJsonObject release = version(name, QStringLiteral("1.0.0"), QStringLiteral("ui_qml"),
            QJsonObject{{QStringLiteral("dependencies"),
                         QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("lib_module")},
                                                {QStringLiteral("version"), range}}}}});
        release.insert(QStringLiteral("rootHash"), QStringLiteral("hash-of-") + name);
        return package(name, {release});
    };
    Fake fake;
    fake.serve({app(QStringLiteral("a_ui"), QStringLiteral("<2.0.0")), app(QStringLiteral("b_ui"), QStringLiteral(">=2.0.0")),
                package(QStringLiteral("lib_module"), {lib(QStringLiteral("2.0.0")), lib(QStringLiteral("1.4.0"))})});
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    for (const auto& [name, v] : {std::pair{"a_ui", "1.4.0"}, std::pair{"b_ui", "2.0.0"}}) {
        const QVariantMap row = rowOf(flow, QLatin1String(name));
        QCOMPARE(row.value(QStringLiteral("rootHash")).toString(), QStringLiteral("hash-of-") + QLatin1String(name));
        const QVariantList packages = row.value(QStringLiteral("packages")).toList();
        QCOMPARE(packages.size(), 1);
        QCOMPARE(packages.first().toMap().value(QStringLiteral("version")).toString(), QLatin1String(v));
        QCOMPARE(packages.first().toMap().value(QStringLiteral("rootHash")).toString(),
                 QStringLiteral("hash-of-") + QLatin1String(v));
    }
}

// Reading the versions is all the work one link may ask for: which release is
// the newest isn't known, so no app is shown at one.
void TestLinkInstallFlow::anIndexThatTakesTooLongIsNotRead()
{
    QJsonArray releases;
    for (int i = 0; i <= linkplan::kMaxWork / linkplan::kReadWork; ++i)
        releases.append(version(QStringLiteral("a_ui"), QStringLiteral("1.0.%1-rc.1").arg(i), QStringLiteral("ui_qml")));
    QVERIFY(releases.size() < linkplan::kMaxReleases);
    Fake fake;
    fake.serve({package(QStringLiteral("a_ui"), releases)});
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("unreachable"));
    QCOMPARE(flow.state().value(QStringLiteral("reason")).toString(), QStringLiteral("too_large"));
    QCOMPARE(flow.state().value(QStringLiteral("canRetry")).toBool(), false);
}

// One app takes all the work a link may ask for: the next isn't planned
// either, and that isn't said to be its own doing.
void TestLinkInstallFlow::anAppAfterTheWorkIsDoneIsNotCalledTooLarge()
{
    QJsonArray packages, needs, releases;
    const auto module = [](int m) { return QStringLiteral("m_%1").arg(m); };
    for (int m = 0; m < linkplan::kMaxDependencies; ++m) {
        needs.append(QJsonObject{{QStringLiteral("name"), module(m)},
                                 {QStringLiteral("version"), QStringLiteral("<1||").repeated(29) + QStringLiteral("<1.0.%1").arg(m)}});
        QJsonArray all;
        for (int v = 0; v < 20; ++v)
            all.append(version(module(m), QStringLiteral("1.%1.0").arg(v), QStringLiteral("core")));
        packages.append(package(module(m), all));
    }
    packages.append(package(QStringLiteral("a_ui"), {version(QStringLiteral("a_ui"), QStringLiteral("1.0.0"),
        QStringLiteral("ui_qml"), QJsonObject{{QStringLiteral("dependencies"), needs}})}));
    packages.append(package(QStringLiteral("b_ui"), {version(QStringLiteral("b_ui"), QStringLiteral("1.0.0"),
        QStringLiteral("ui_qml"))}));
    Fake fake;
    fake.serve(packages);
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    for (const char* app : {"a_ui", "b_ui"}) {
        const QVariantMap row = rowOf(flow, QLatin1String(app));
        QCOMPARE(row.value(QStringLiteral("status")).toString(), QStringLiteral("blocked"));
        QCOMPARE(row.value(QStringLiteral("problem")).toString(), QStringLiteral("too_much"));
    }
}

// Two apps need lib_module, and they install in the order they were sent: it
// comes with the first, not the last.
void TestLinkInstallFlow::aSharedPackageCountsForTheFirstThatNeedsIt()
{
    const QJsonObject needsLib{{QStringLiteral("dependencies"), QJsonArray{QStringLiteral("lib_module")}}};
    Fake fake;
    fake.serve({package(QStringLiteral("a_ui"), {version(QStringLiteral("a_ui"), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"), needsLib)}),
                package(QStringLiteral("b_ui"), {version(QStringLiteral("b_ui"), QStringLiteral("1.0.0"), QStringLiteral("ui_qml"), needsLib)}),
                package(QStringLiteral("lib_module"), {version(QStringLiteral("lib_module"), QStringLiteral("1.0.0"), QStringLiteral("core"))})});
    fake.catalogLists = QStringList{QStringLiteral("a_ui"), QStringLiteral("b_ui")};
    fake.deferHandOff = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    flow.packageProgress(QStringLiteral("lib_module"), 10, 100);
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installing"));
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("waiting"));
}

void TestLinkInstallFlow::hiddenInstallsEndInANotice()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferHandOff = true;
    fake.outcomes.insert(QStringLiteral("b_ui"), QStringLiteral("failed"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    flow.hide();   // only while working
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QSignalSpy notices(&flow, &LinkInstallFlow::ended);
    QSignalSpy refusals(&flow, &LinkInstallFlow::refused);
    flow.hide();
    QCOMPARE(progressOf(flow).value(QStringLiteral("hidden")).toBool(), true);
    QVERIFY(fake.changes().contains(QStringLiteral("showApps")));
    // Still carrying it out, with no dialog to say so in: another link
    // waits, and the refusal is for a notice.
    QVERIFY(!flow.start(kRepo, {QStringLiteral("c_ui")}));
    QCOMPARE(refusals.count(), 1);
    QCOMPARE(refusals.first().at(0).toString(), QStringLiteral("busy"));
    fake.pendingHandOff();
    // Data for the toast, which has the words (G11).
    QCOMPARE(notices.count(), 1);
    QVariantMap outcome = notices.first().at(0).toMap();
    QCOMPARE(outcome.value(QStringLiteral("ok")).toBool(), false);   // not everything installed
    QCOMPARE(outcome.value(QStringLiteral("chosen")).toInt(), 2);
    QCOMPARE(outcome.value(QStringLiteral("installed")).toInt(), 1);
    QCOMPARE(outcome.value(QStringLiteral("notInstalled")).toList(),
             QVariantList{notInstalled(QStringLiteral("B_UI"), QStringLiteral("error"))});
    QCOMPARE(outcome.value(QStringLiteral("repository")).toString(), QStringLiteral("Example Apps"));
    QCOMPARE(outcome.value(QStringLiteral("only")).toString(), QString());
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));

    // One app that didn't install is named.
    QVERIFY(flow.start(kRepo, {QStringLiteral("b_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("b_ui")}));
    flow.hide();
    fake.pendingHandOff();
    QCOMPARE(notices.count(), 2);
    outcome = notices.last().at(0).toMap();
    QCOMPARE(outcome.value(QStringLiteral("chosen")).toInt(), 1);
    QCOMPARE(outcome.value(QStringLiteral("only")).toString(), QStringLiteral("B_UI"));
    QCOMPARE(outcome.value(QStringLiteral("ok")).toBool(), false);
}

// Each with why: one the repository never listed didn't get to Applications,
// so the notice can't send anyone there for the reason.
void TestLinkInstallFlow::theNoticeKnowsWhyEachDidNotInstall()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.catalogLists.removeAll(QStringLiteral("c_ui"));
    fake.deferHandOff = true;
    fake.outcomes.insert(QStringLiteral("a_ui"), QStringLiteral("not_listed"));
    fake.outcomes.insert(QStringLiteral("b_ui"), QStringLiteral("failed"));
    LinkInstallFlow flow(fake.host());
    const QStringList all{QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui")};
    QVERIFY(flow.start(kRepo, all));
    QVERIFY(flow.confirm(all));
    QSignalSpy notices(&flow, &LinkInstallFlow::ended);
    flow.hide();
    fake.pendingHandOff();
    QCOMPARE(notices.count(), 1);
    QCOMPARE(notices.first().at(0).toMap().value(QStringLiteral("notInstalled")).toList(),
             (QVariantList{notInstalled(QStringLiteral("A_UI"), QStringLiteral("not_listed")),
                           notInstalled(QStringLiteral("B_UI"), QStringLiteral("error")),
                           notInstalled(QStringLiteral("C_UI"), QStringLiteral("not_listed"))}));
}

// a_ui needs b_ui, and the link names both: b_ui came with a_ui, so App
// Manager has nothing left to do for it. It was asked for, and it is there.
void TestLinkInstallFlow::anAppThatCameWithAnotherIsInstalled()
{
    for (const bool hidden : {false, true}) {
        Fake fake;
        fake.serveStandardRepository();
        fake.deferHandOff = true;
        fake.outcomes.insert(QStringLiteral("b_ui"), QStringLiteral("installed_already"));
        LinkInstallFlow flow(fake.host());
        QSignalSpy notices(&flow, &LinkInstallFlow::ended);
        QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
        QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
        if (hidden) flow.hide();
        fake.installed.insert(QStringLiteral("b_ui"), QStringLiteral("0.0.9"));
        fake.icons.insert(QStringLiteral("b_ui"), QStringLiteral("file:///b.png"));
        if (!hidden) {
            // Seen on disk while a_ui still installs: there, and at which release.
            flow.installedChanged();
            QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
            QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("version")).toString(), QStringLiteral("0.0.9"));
        }
        fake.pendingHandOff();
        if (hidden) {
            QCOMPARE(notices.count(), 1);
            const QVariantMap outcome = notices.first().at(0).toMap();
            QCOMPARE(outcome.value(QStringLiteral("ok")).toBool(), true);
            QCOMPARE(outcome.value(QStringLiteral("chosen")).toInt(), 2);
            QCOMPARE(outcome.value(QStringLiteral("installed")).toInt(), 2);
            continue;
        }
        const QVariantMap b = itemOf(flow, QStringLiteral("b_ui"));
        QCOMPARE(b.value(QStringLiteral("state")).toString(), QStringLiteral("installed"));
        QCOMPARE(b.value(QStringLiteral("reason")).toString(), QString());
        QCOMPARE(b.value(QStringLiteral("fraction")).toDouble(), 1.0);
        QCOMPARE(b.value(QStringLiteral("iconSource")).toString(), QStringLiteral("file:///b.png"));
        // The release that is there, not the one the dialog offered.
        QCOMPARE(b.value(QStringLiteral("version")).toString(), QStringLiteral("0.0.9"));
        QVERIFY(flow.openApp(QStringLiteral("b_ui")));
    }
}

// Added long ago and disabled: the notice mustn't say it was added.
void TestLinkInstallFlow::theNoticeSaysTheRepositoryWasEnabled()
{
    for (const bool added : {false, true}) {
        Fake fake;
        fake.serveStandardRepository();
        fake.deferHandOff = true;
        if (added)
            fake.repositories = {QVariantMap{{QStringLiteral("url"), kRepo}, {QStringLiteral("enabled"), false}}};
        LinkInstallFlow flow(fake.host());
        QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
        QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
        QSignalSpy notices(&flow, &LinkInstallFlow::ended);
        flow.hide();
        fake.pendingHandOff();
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.first().at(0).toMap().value(QStringLiteral("enabled")).toBool(), added);
    }
}

void TestLinkInstallFlow::cancelWhileWorkingHides()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferHandOff = true;
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    flow.cancel();   // Escape: the click was given, nothing to take back
    QCOMPARE(phaseOf(flow), QStringLiteral("working"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("hidden")).toBool(), true);
    fake.pendingHandOff();
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
}

void TestLinkInstallFlow::openOnlyWhatIsInstalled()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.installed.insert(QStringLiteral("c_ui"), QStringLiteral("0.1.0"));
    fake.outcomes.insert(QStringLiteral("b_ui"), QStringLiteral("failed"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui"), QStringLiteral("c_ui")}));
    // Before the click: only what is installed already.
    QVERIFY(!flow.openApp(QStringLiteral("a_ui")));
    QVERIFY(!flow.openApp(QStringLiteral("evil_ui")));
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(!flow.openApp(QStringLiteral("b_ui")));
    QVERIFY(!flow.openApp(QStringLiteral("evil_ui")));
    QVERIFY(flow.openApp(QStringLiteral("a_ui")));
    QCOMPARE(fake.changes().filter(QStringLiteral("open ")), QStringList{QStringLiteral("open a_ui")});
}

// Open on the results, or on a link whose apps are all installed, opens the
// app and closes the dialog: the app is what the person asked to see. While
// others still install, the dialog hides and they go on.
void TestLinkInstallFlow::openClosesTheDialog()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QSignalSpy notices(&flow, &LinkInstallFlow::ended);

    // The results.
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QVERIFY(flow.openApp(QStringLiteral("a_ui")));
    QCOMPARE(fake.changes().last(), QStringLiteral("open a_ui"));
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));

    // Everything the link names is installed already.
    fake.installed.insert(QStringLiteral("c_ui"), QStringLiteral("0.1.0"));
    QVERIFY(flow.start(kRepo, {QStringLiteral("c_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("ready"));
    QVERIFY(flow.openApp(QStringLiteral("c_ui")));
    QCOMPARE(fake.changes().last(), QStringLiteral("open c_ui"));
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));

    // One installed while another still installs: the dialog hides, the
    // installs go on, and Applications isn't pushed over the app.
    fake.installed.remove(QStringLiteral("c_ui"));
    fake.deferHandOff = true;
    QVERIFY(flow.start(kRepo, {QStringLiteral("b_ui"), QStringLiteral("c_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("b_ui"), QStringLiteral("c_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("working"));
    fake.installed.insert(QStringLiteral("b_ui"), QStringLiteral("0.1.0"));
    flow.installedChanged();
    QVERIFY(flow.openApp(QStringLiteral("b_ui")));
    QCOMPARE(fake.changes().last(), QStringLiteral("open b_ui"));
    QCOMPARE(phaseOf(flow), QStringLiteral("working"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("hidden")).toBool(), true);
    fake.pendingHandOff();
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
    QCOMPARE(notices.count(), 1);
}

// What the install dialog warns about an app, the link dialog can say in the
// same words: the trust check's summary rides on the row, and each package
// the app brings carries its own verdict.
void TestLinkInstallFlow::carriesTheInstallDialogsWarning()
{
    Fake fake;
    fake.serveStandardRepository();
    const QVariantMap publisher{{QStringLiteral("did"), QStringLiteral("did:key:acme")},
                                {QStringLiteral("name"), QStringLiteral("Acme")},
                                {QStringLiteral("packages"), QStringList{QStringLiteral("a_ui")}}};
    QVariantMap summary = summaryWith(QStringLiteral("a_ui"), verdict(QStringLiteral("untrusted"), QStringLiteral("Acme")),
                                      false, {QVariantMap{{QStringLiteral("name"), QStringLiteral("a_ui")},
                                                          {QStringLiteral("status"), QStringLiteral("untrusted")}}});
    QVariantMap byName = summary.value(QStringLiteral("byName")).toMap();
    byName.insert(QStringLiteral("a_module"), verdict(QStringLiteral("unsigned")));
    summary.insert(QStringLiteral("byName"), byName);
    summary.insert(QStringLiteral("needsPrompt"), true);
    summary.insert(QStringLiteral("publishers"), QVariantList{publisher});
    // Offered to trust in the install dialog; never from a link.
    summary.insert(QStringLiteral("canTrust"), true);
    fake.verdicts.insert(QStringLiteral("a_ui"), summary);
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui")}));

    const QVariantMap notice = rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("notice")).toMap();
    QCOMPARE(notice.value(QStringLiteral("needsPrompt")).toBool(), true);
    QCOMPARE(notice.value(QStringLiteral("blocked")).toBool(), false);
    QCOMPARE(notice.value(QStringLiteral("publishers")).toList().size(), 1);
    QCOMPARE(notice.value(QStringLiteral("packages")).toList().size(), 1);
    QVERIFY(!notice.contains(QStringLiteral("canTrust")));
    QVERIFY(!notice.contains(QStringLiteral("trust")));

    for (const QVariant& p : rowOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("packages")).toList()) {
        const QVariantMap pkg = p.toMap();
        if (pkg.value(QStringLiteral("name")).toString() == QLatin1String("a_module"))
            QCOMPARE(pkg.value(QStringLiteral("trust")).toMap().value(QStringLiteral("status")).toString(),
                     QStringLiteral("unsigned"));
        else
            QVERIFY(!pkg.contains(QStringLiteral("trust")));   // nothing judged it
    }
}

// The progress pill counts an app's bytes, its own and those of what it
// brings; an installed app shows its installed copy's icon, never one the
// repository names (G1).
void TestLinkInstallFlow::progressCarriesBytesAndTheInstalledIcon()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.deferHandOff = true;
    fake.icons.insert(QStringLiteral("b_ui"), QStringLiteral("file:///installed/b.png"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    flow.packageProgress(QStringLiteral("a_ui"), 100, 400);
    flow.packageProgress(QStringLiteral("a_module"), 50, 100);
    flow.packageProgress(QStringLiteral("stranger"), 999, 999);   // nobody's: ignored
    const QVariantMap a = itemOf(flow, QStringLiteral("a_ui"));
    QCOMPARE(a.value(QStringLiteral("state")).toString(), QStringLiteral("installing"));
    QCOMPARE(a.value(QStringLiteral("received")).toLongLong(), 150);
    QCOMPARE(a.value(QStringLiteral("total")).toLongLong(), 500);
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("state")).toString(), QStringLiteral("waiting"));

    fake.installed.insert(QStringLiteral("b_ui"), QStringLiteral("0.1.0"));
    flow.installedChanged();
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("iconSource")).toString(),
             QStringLiteral("file:///installed/b.png"));
    fake.pendingHandOff();
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("iconSource")).toString(), QString());
    QCOMPARE(itemOf(flow, QStringLiteral("b_ui")).value(QStringLiteral("iconSource")).toString(),
             QStringLiteral("file:///installed/b.png"));
    // Basecamp reads the installed app after the install ended: its icon
    // comes to the results then.
    fake.icons.insert(QStringLiteral("a_ui"), QStringLiteral("file:///installed/a.png"));
    flow.installedChanged();
    QCOMPARE(itemOf(flow, QStringLiteral("a_ui")).value(QStringLiteral("iconSource")).toString(),
             QStringLiteral("file:///installed/a.png"));
}

void TestLinkInstallFlow::repositoryOnlyAddsAndSaysHowManyApps()
{
    Fake fake;
    fake.serveStandardRepository();
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {}));
    QVERIFY(flow.confirm({}));
    QCOMPARE(fake.changes(), (QStringList{QStringLiteral("add ") + kRepo}));
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    QCOMPARE(progressOf(flow).value(QStringLiteral("repositoryOnly")).toBool(), true);
    QCOMPARE(progressOf(flow).value(QStringLiteral("items")).toList().size(), 0);
    flow.showApplications();
    QCOMPARE(fake.changes().last(), QStringLiteral("showApps"));
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
}

void TestLinkInstallFlow::applicationsFromADialogWithNothingToInstall()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.installed.insert(QStringLiteral("b_ui"), QStringLiteral("0.1.0"));
    fake.installed.insert(QStringLiteral("c_ui"), QStringLiteral("0.1.0"));
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("b_ui"), QStringLiteral("c_ui")}));
    flow.showApplications();
    QCOMPARE(fake.changes(), QStringList{QStringLiteral("showApps")});
    QCOMPARE(phaseOf(flow), QStringLiteral("idle"));
}

void TestLinkInstallFlow::handOffRefusedFailsEveryApp()
{
    Fake fake;
    fake.serveStandardRepository();
    fake.handOffError = QStringLiteral("failed");
    LinkInstallFlow flow(fake.host());
    QVERIFY(flow.start(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(flow.confirm({QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QCOMPARE(phaseOf(flow), QStringLiteral("results"));
    for (const QString& n : {QStringLiteral("a_ui"), QStringLiteral("b_ui")}) {
        QCOMPARE(itemOf(flow, n).value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
        QCOMPARE(itemOf(flow, n).value(QStringLiteral("reason")).toString(), QStringLiteral("handoff"));
    }
}

QTEST_GUILESS_MAIN(TestLinkInstallFlow)
#include "link_install_flow_test.moc"
