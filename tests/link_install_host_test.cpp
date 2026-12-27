// srcdeps: links/LinkInstallHost.cpp links/LinkInstallFlow.cpp links/LinkPlan.cpp links/LinkFetch.cpp links/LinkUrl.cpp
//
// LinkInstallFlow's Host in the app (#626): the waits between a link
// dialog's click and App Manager's answer, with Basecamp's calls faked. A
// repository change ends on its own answer or its deadline, once; the catalog
// is polled until it lists the apps; the batch goes to App Manager as
// Basecamp's apps.install_batch.

#include "ModuleCallFailure.h"
#include "links/LinkInstallHost.h"

#include <QSet>
#include <QTest>

namespace {

const QString kRepo = QStringLiteral("https://apps.example.org/logos-repo.json");

struct Calls {
    QStringList asked;                       // "add <url>", "enable <url>", "refresh", "approve <url> a,b", "revoke <url>"
    QSet<QString> listed;                    // what catalogLists says yes to
    QString intent;
    QVariantMap params;
    std::function<void(const QVariantMap&)> answer;
    bool requestUnset = false;

    LinkInstallHost::Needs needs()
    {
        LinkInstallHost::Needs n;
        n.fetch = [](const QUrl&, qint64, LinkFetch::Done) { return LinkFetch::Abort([] {}); };
        n.addRepository = [this](const QString& url) { asked << QStringLiteral("add ") + url; };
        n.enableRepository = [this](const QString& url) { asked << QStringLiteral("enable ") + url; };
        n.catalogLists = [this](const QString&, const QString& name) { return listed.contains(name); };
        n.refreshCatalogs = [this]() { asked << QStringLiteral("refresh"); };
        n.approve = [this](const QString& url, const QVariantMap& shown) {
            asked << QStringLiteral("approve %1 %2").arg(url, shown.keys().join(QLatin1Char(',')));
        };
        n.revoke = [this](const QString& url) { asked << QStringLiteral("revoke ") + url; };
        if (!requestUnset)
            n.request = [this](const QString& i, const QVariantMap& p, std::function<void(const QVariantMap&)> done) {
                intent = i;
                params = p;
                answer = std::move(done);
            };
        return n;
    }
};

LinkInstallHost::Timing quick()
{
    LinkInstallHost::Timing t;
    t.repositoryChangeMs = 200;
    t.catalogPollMs = 10;
    t.catalogRefreshAt = 3;
    t.catalogPolls = 8;
    return t;
}

struct Answer {
    int count = 0;
    bool ok = false;
    QString reason, detail;
    LinkInstallFlow::Host::ChangeDone done()
    {
        return [this](bool o, const QString& r, const QString& d) {
            ++count;
            ok = o;
            reason = r;
            detail = d;
        };
    }
};

} // namespace

class TestLinkInstallHost : public QObject
{
    Q_OBJECT
private slots:
    void addEndsOnItsOwnAnswer();
    void addFailureCarriesTheModulesWords();
    void addEndsAtItsDeadlineOnce();
    void theDeadlineOutlastsTheModulesOwn();
    void turningOnWaitsForSetEnabled();
    void catalogIsPolledUntilItListsTheApps();
    void catalogAnswersWithWhatItHasAtTheDeadline();
    void handOffIsBasecampsBatchRequest();
    void handOffRefusedAnswersAtOnce();
    void handOffWithoutIntentsModule();
    void approveAndRevokePassThrough();
};

void TestLinkInstallHost::addEndsOnItsOwnAnswer()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    Answer a;
    host.host().addRepository(kRepo, a.done());
    QCOMPARE(calls.asked, QStringList{QStringLiteral("add ") + kRepo});
    // Another operation, or another repository, isn't its answer.
    host.repositoryOperationCompleted(QStringLiteral("remove"), kRepo, true, {});
    host.repositoryOperationCompleted(QStringLiteral("add"), QStringLiteral("https://other.example.org/r.json"), true, {});
    QCOMPARE(a.count, 0);
    // Its own, as the module spells the URL.
    host.repositoryOperationCompleted(QStringLiteral("add"), QStringLiteral("https://APPS.example.org:443/logos-repo.json"),
                                      true, {});
    QCOMPARE(a.count, 1);
    QVERIFY(a.ok);
    QCOMPARE(a.reason, QString());
    // The deadline later answers nothing more.
    QTest::qWait(300);
    QCOMPARE(a.count, 1);
}

void TestLinkInstallHost::addFailureCarriesTheModulesWords()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    Answer a;
    host.host().addRepository(kRepo, a.done());
    host.repositoryOperationCompleted(QStringLiteral("add"), kRepo, false, QStringLiteral("no route to host"));
    QCOMPARE(a.count, 1);
    QVERIFY(!a.ok);
    QCOMPARE(a.reason, QStringLiteral("failed"));
    QCOMPARE(a.detail, QStringLiteral("no route to host"));
}

void TestLinkInstallHost::addEndsAtItsDeadlineOnce()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    Answer a;
    host.host().addRepository(kRepo, a.done());
    QTRY_COMPARE_WITH_TIMEOUT(a.count, 1, 2000);
    QVERIFY(!a.ok);
    QCOMPARE(a.reason, QStringLiteral("timeout"));
    // A late answer from the module is not a second one.
    host.repositoryOperationCompleted(QStringLiteral("add"), kRepo, true, {});
    QCOMPARE(a.count, 1);
}

// PackageCoordinator gives the module kRepositoryChangeMs and then answers
// itself. Giving up before that says a repository couldn't be added which
// Settings then shows as added.
void TestLinkInstallHost::theDeadlineOutlastsTheModulesOwn()
{
    QVERIFY(LinkInstallHost::Timing{}.repositoryChangeMs > kRepositoryChangeMs);
}

void TestLinkInstallHost::turningOnWaitsForSetEnabled()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    Answer a;
    host.host().enableRepository(kRepo, a.done());
    QCOMPARE(calls.asked, QStringList{QStringLiteral("enable ") + kRepo});
    host.repositoryOperationCompleted(QStringLiteral("add"), kRepo, true, {});
    QCOMPARE(a.count, 0);
    host.repositoryOperationCompleted(QStringLiteral("setEnabled"), kRepo, true, {});
    QCOMPARE(a.count, 1);
    QVERIFY(a.ok);
}

void TestLinkInstallHost::catalogIsPolledUntilItListsTheApps()
{
    Calls calls;
    LinkInstallHost::Timing timing = quick();
    timing.catalogPolls = 1000000;   // no deadline here, however slow the machine
    LinkInstallHost host(calls.needs(), timing);
    QStringList listed;
    bool answered = false;
    host.host().awaitCatalog(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")},
                             [&](const QStringList& l) { listed = l; answered = true; });
    QTRY_COMPARE(calls.asked.count(QStringLiteral("refresh")), 1);
    QVERIFY(!answered);
    calls.listed = {QStringLiteral("a_ui"), QStringLiteral("b_ui")};
    QTRY_VERIFY(answered);
    QCOMPARE(listed, (QStringList{QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QCOMPARE(calls.asked.count(QStringLiteral("refresh")), 1);   // asked once, not every poll
}

void TestLinkInstallHost::catalogAnswersWithWhatItHasAtTheDeadline()
{
    Calls calls;
    calls.listed = {QStringLiteral("a_ui")};
    LinkInstallHost host(calls.needs(), quick());
    QStringList listed;
    int answers = 0;
    host.host().awaitCatalog(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")},
                             [&](const QStringList& l) { listed = l; ++answers; });
    QTRY_COMPARE_WITH_TIMEOUT(answers, 1, 2000);
    QCOMPARE(listed, QStringList{QStringLiteral("a_ui")});
    QTest::qWait(50);
    QCOMPARE(answers, 1);   // the poll stopped
}

void TestLinkInstallHost::handOffIsBasecampsBatchRequest()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    bool ok = false;
    QString error = QStringLiteral("unset");
    QVariantList results;
    int answers = 0;
    host.host().handOff(kRepo, {QStringLiteral("a_ui"), QStringLiteral("b_ui")},
                        [&](bool o, const QString& e, const QVariantList& r) { ok = o; error = e; results = r; ++answers; });
    QCOMPARE(calls.intent, QStringLiteral("apps.install_batch"));
    QCOMPARE(calls.params.value(QStringLiteral("repositoryUrl")).toString(), kRepo);
    // A list, which the payload rules take; no `name`: that is apps.install's.
    QCOMPARE(calls.params.value(QStringLiteral("names")).typeId(), QMetaType::QVariantList);
    QCOMPARE(calls.params.value(QStringLiteral("names")).toStringList(),
             (QStringList{QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
    QVERIFY(!calls.params.contains(QStringLiteral("name")));
    QCOMPARE(answers, 0);   // App Manager answers when the batch is over
    const QVariantList sent{QVariantMap{{QStringLiteral("name"), QStringLiteral("a_ui")},
                                        {QStringLiteral("outcome"), QStringLiteral("installed")}}};
    calls.answer({{QStringLiteral("ok"), true}, {QStringLiteral("data"), QVariantMap{{QStringLiteral("results"), sent}}}});
    QCOMPARE(answers, 1);
    QVERIFY(ok);
    QCOMPARE(error, QString());
    QCOMPARE(results, sent);
}

void TestLinkInstallHost::handOffRefusedAnswersAtOnce()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    bool ok = true;
    QString error;
    QVariantList results{1};
    host.host().handOff(kRepo, {QStringLiteral("a_ui")},
                        [&](bool o, const QString& e, const QVariantList& r) { ok = o; error = e; results = r; });
    calls.answer({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("bad_request")}});
    QVERIFY(!ok);
    QCOMPARE(error, QStringLiteral("bad_request"));
    QVERIFY(results.isEmpty());
}

void TestLinkInstallHost::handOffWithoutIntentsModule()
{
    Calls calls;
    calls.requestUnset = true;
    LinkInstallHost host(calls.needs(), quick());
    bool ok = true;
    QString error;
    host.host().handOff(kRepo, {QStringLiteral("a_ui")},
                        [&](bool o, const QString& e, const QVariantList&) { ok = o; error = e; });
    QVERIFY(!ok);
    QCOMPARE(error, QStringLiteral("unavailable"));
}

void TestLinkInstallHost::approveAndRevokePassThrough()
{
    Calls calls;
    LinkInstallHost host(calls.needs(), quick());
    const LinkInstallFlow::Host h = host.host();
    h.approve(kRepo, {{QStringLiteral("a_ui"), QVariantMap{}}, {QStringLiteral("b_ui"), QVariantMap{}}});
    h.revoke(kRepo);
    QCOMPARE(calls.asked, (QStringList{QStringLiteral("approve %1 a_ui,b_ui").arg(kRepo), QStringLiteral("revoke ") + kRepo}));
}

QTEST_GUILESS_MAIN(TestLinkInstallHost)
#include "link_install_host_test.moc"
