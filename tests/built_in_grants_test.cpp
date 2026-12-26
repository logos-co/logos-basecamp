// srcdeps: lcn/BuiltInGrants.cpp
//
// After an update of Basecamp an app keeps what it may ask of the built-ins, and nothing more (BuiltInGrants.h): what the
// person revoked stays revoked, whatever happened between two starts.

#include "lcn/BuiltInGrants.h"

#include <QCoreApplication>
#include <QTest>

using namespace logos::lcn;
using logos::builtin::InstanceNames;
using What = GrantNews::What;

namespace {

constexpr std::uint8_t kOld = 1, kNew = 2;

ContractRoot root(std::uint8_t of)
{
    ContractRoot r{};
    r.fill(of);
    return r;
}

AppGrant grant(const char* id, const char* provider, bool active = true, std::uint8_t contract = kNew, const char* target = "chat")
{
    return {id, target, active, {{root(contract), provider}}};
}

// `shell` after two updates: p1, p2 and now p3.
BuiltInKind shell(std::uint8_t contract = kNew)
{
    return {"shell", root(contract), "p3", {{"shell", {"p1"}}, {"shell_g2", {"p2"}}}};
}

QString shown(const std::vector<GrantStep>& steps)
{
    QStringList out;
    for (const GrantStep& s : steps) {
        QStringList one{QString::fromStdString(s.target)};
        if (s.issue) one << QStringLiteral("issue");
        for (const auto& id : s.revoke) one << QStringLiteral("-") + QString::fromStdString(id);
        if (s.news) one << (s.news->what == What::Gone ? QStringLiteral("gone") : QStringLiteral("again"));
        out << one.join(QLatin1Char(' '));
    }
    return out.join(QStringLiteral("; "));
}

// A session: what the Runtime lists, and what the authority holds. What the step does to it is done, and logged.
struct Session {
    std::vector<SettleRow> rows;
    std::vector<AppGrant> grants;
    InstanceNames names;
    QStringList did;
    QString refused;
    int asked = 0;
    bool grantsUnread = false;

    std::vector<GrantNews> settle(std::uint8_t contract = kNew)
    {
        SettleOps ops;
        ops.rows = [this](QString*) { ++asked; return std::optional(rows); };
        ops.grants = [this](QString* err) -> std::optional<std::vector<AppGrant>> {
            if (!grantsUnread) return grants;
            *err = QStringLiteral("no answer");
            return std::nullopt;
        };
        ops.issue = [this, contract](const std::string& kind, const std::string& target, QString* err) {
            if (!act(QStringLiteral("issue ") + QString::fromStdString(kind + " to " + target), err)) return false;
            for (const SettleRow& r : rows)
                if (r.instance == names.present(kind))
                    grants.push_back({"new" + std::to_string(grants.size()), target, true, {{root(contract), r.provider}}});
            return true;
        };
        ops.revoke = [this](const std::string& id, QString* err) {
            if (!act(QStringLiteral("revoke ") + QString::fromStdString(id), err)) return false;
            for (AppGrant& g : grants) if (g.id == id) g.active = false;
            return true;
        };
        ops.retire = [this](const SettleRow& row, QString* err) {
            const std::string name = row.instance;
            if (!act(QStringLiteral("retire ") + QString::fromStdString(name), err)) return false;
            std::erase_if(rows, [&](const SettleRow& r) { return r.instance == name; });
            return true;
        };
        return settleBuiltIns(names, {{"shell", root(contract)}, {"intents", root(contract)}}, ops);
    }

private:
    bool act(const QString& what, QString* err)
    {
        if (!refused.isEmpty() && what.startsWith(refused)) {
            *err = QStringLiteral("refused");
            return false;
        }
        did << what;
        return true;
    }
};

// `known`: the launcher has kept the former instance's provider record.
Session renewed(bool known = true)
{
    Session s;
    s.rows = {{"shell", "basecamp_shell", "p1"}, {"shell_g2", "basecamp_shell", "p2"}, {"local_store", "local_store", "p5"},
              {"local_store_g2", "local_store", "p6"}, {"mine", "local_store", "p7"}, {"chat", "chat_backend", "p8"}};
    InstanceNames::Former former{"shell", {}};
    if (known) former.providers = {{root(kNew), "p1"}};
    s.names = InstanceNames({{"shell", "shell_g2", {former}}, {"local_store", "local_store_g2", {{"local_store", {}}}},
                             {"intents", "intents", {}}});
    s.grants = {grant("a", "p1")};
    return s;
}

}  // namespace

class BuiltInGrantsTest : public QObject {
    Q_OBJECT

private slots:
    void theNewestInstanceThatHadAGrantDecides_data()
    {
        QTest::addColumn<QList<int>>("held");   // for p1, p2, p3: 0 none, 1 active, 2 revoked
        QTest::addColumn<QString>("steps");
        QTest::newRow("no app gets what it did not have") << QList<int>{0, 0, 0} << "";
        QTest::newRow("an update") << QList<int>{0, 1, 0} << "chat issue -g2";
        QTest::newRow("one that an earlier step left") << QList<int>{1, 1, 0} << "chat issue -g1 -g2";
        QTest::newRow("a missed update") << QList<int>{1, 0, 0} << "chat issue -g1 again";
        QTest::newRow("revoked by the person") << QList<int>{0, 2, 0} << "";
        QTest::newRow("revoked, and an earlier one was left") << QList<int>{1, 2, 0} << "chat -g1";
        QTest::newRow("done") << QList<int>{2, 2, 1} << "";
        QTest::newRow("ended before the revocation") << QList<int>{2, 1, 1} << "chat -g2";
        QTest::newRow("then revoked by the person") << QList<int>{1, 1, 2} << "chat -g1 -g2";
    }
    void theNewestInstanceThatHadAGrantDecides()
    {
        QFETCH(QList<int>, held);
        std::vector<AppGrant> grants;
        for (int i = 0; i < 3; ++i) {
            const std::string n = std::to_string(i + 1);
            if (held[i] != 0) grants.push_back(grant(("g" + n).c_str(), ("p" + n).c_str(), held[i] == 1));
        }
        QTEST(shown(planGrants(grants, {shell()}, {"chat"})), "steps");
        QCOMPARE(shown(planGrants(grants, {shell()}, {"another"})), QString());
    }

    // An app was made for a contract that this package does not have.
    void aContractThatIsGone()
    {
        const std::vector<AppGrant> old = {grant("g1", "p1", true, kOld), grant("g2", "p2", true, kOld)};
        QCOMPARE(shown(planGrants(old, {shell()}, {"chat"})), QStringLiteral("chat -g1 gone"));
        QCOMPARE(shown(planGrants({old[1]}, {shell()}, {"chat"})), QStringLiteral("chat gone"));
        // A later package has it again.
        QCOMPARE(shown(planGrants({old[0]}, {shell(kOld)}, {"chat"})), QStringLiteral("chat issue -g1 again"));
        // The person said no meanwhile.
        QCOMPARE(shown(planGrants({grant("g1", "p1", false, kOld)}, {shell(kOld)}, {"chat"})), QString());
        // The app was updated, and has a grant to the present one.
        QCOMPARE(shown(planGrants({old[1], grant("g3", "p3")}, {shell()}, {"chat"})), QStringLiteral("chat -g2"));
        // The package's files could not be read: nothing is gone.
        BuiltInKind unread = shell();
        unread.contract.reset();
        QCOMPARE(shown(planGrants(old, {unread}, {"chat"})), QString());
    }

    void whatIsNotBasecampsStays()
    {
        AppGrant wider = grant("g1", "p1");
        wider.providers.push_back({root(kNew), "p9"});
        QCOMPARE(shown(planGrants({wider, grant("g2", "p9")}, {shell()}, {"chat"})), QString());
        BuiltInKind starting = shell();
        starting.present.clear();
        QCOMPARE(shown(planGrants({grant("g2", "p2")}, {starting}, {"chat"})), QString());
    }

    void theGrantsOfTheAuthority()
    {
        const QString node = QStringLiteral("node"), cli = QStringLiteral("lcn_call");
        const auto address = [](const QString& key, const QString& id, const QString& at) {
            return QVariantMap{{key, id}, {QStringLiteral("runtime_instance_id"), at}};
        };
        const auto scope = [&](const QString& at) {
            return QVariantMap{{QStringLiteral("kind"), QStringLiteral("provider-access")},
                               {QStringLiteral("contract"), QVariantMap{{QStringLiteral("schema_root"), QString(64, QLatin1Char('2')).replace(0, 2, QStringLiteral("0a"))}}},
                               {QStringLiteral("providers"), QVariantList{address(QStringLiteral("provider"), QStringLiteral("p1"), at)}}};
        };
        QVariantMap discover = scope(node);
        discover.remove(QStringLiteral("providers"));
        QVariantMap g{{QStringLiteral("grant_id"), QStringLiteral("g1")},
                      {QStringLiteral("status"), QStringLiteral("active")},
                      {QStringLiteral("issuer"), QVariantMap{{QStringLiteral("kind"), QStringLiteral("module")},
                                                             {QStringLiteral("module"), address(QStringLiteral("module_instance_id"), cli, node)}}},
                      {QStringLiteral("target"), address(QStringLiteral("module_instance_id"), QStringLiteral("chat"), node)},
                      {QStringLiteral("scopes"), QVariantList{discover, scope(node)}}};
        const auto read = appGrantOf(g, cli, node);
        QVERIFY(read);
        QCOMPARE(read->id, std::string("g1"));
        QCOMPARE(read->target, std::string("chat"));
        QVERIFY(read->active);
        QCOMPARE(read->providers.size(), std::size_t(1));
        QCOMPARE(read->providers[0].id, std::string("p1"));
        QCOMPARE(int(read->providers[0].contract[0]), 0x0a);
        QCOMPARE(int(read->providers[0].contract[31]), 0x22);

        const auto without = [&](const QString& key, const QVariant& value) {
            QVariantMap other = g;
            other.insert(key, value);
            return !appGrantOf(other, cli, node);
        };
        QVERIFY(!appGrantOf(g, QStringLiteral("logosctl"), node));
        QVERIFY(!appGrantOf(g, cli, QStringLiteral("another node")));
        QVERIFY(without(QStringLiteral("issuer"), QVariantMap{{QStringLiteral("kind"), QStringLiteral("protected-policy")}}));
        QVERIFY(without(QStringLiteral("expires_at"), 1));
        QVERIFY(without(QStringLiteral("scopes"), QVariantList{discover}));
        QVERIFY(without(QStringLiteral("scopes"), QVariantList{scope(QStringLiteral("another node"))}));
    }

    void aStartAfterAnUpdate()
    {
        Session s = renewed();
        QVERIFY(s.settle().empty());
        QCOMPARE(s.did, QStringList({"issue shell to chat", "revoke a", "retire shell", "retire local_store"}));
        // The next start has nothing left to do. `mine` is a person's own instance of a built-in's module.
        s.did.clear();
        QVERIFY(s.settle().empty());
        QCOMPARE(s.did, QStringList());
        QCOMPARE(s.rows.size(), std::size_t(4));
        // The person revokes the new one: it stays so.
        s.grants.back().active = false;
        QVERIFY(s.settle().empty());
        QCOMPARE(s.did, QStringList());
    }

    void aStepThatFailsIsLeftToTheNextStart()
    {
        for (const char* refused : {"issue", "revoke"}) {
            Session s = renewed();
            s.refused = QString::fromLatin1(refused);
            (void)s.settle();
            QVERIFY(!s.did.contains(QStringLiteral("retire shell")));
            QVERIFY(s.did.contains(QStringLiteral("retire local_store")));
            s.refused.clear();
            s.did.clear();
            (void)s.settle();
            QCOMPARE(s.did.last(), QStringLiteral("retire shell"));
            QCOMPARE(std::count_if(s.grants.begin(), s.grants.end(), [](const AppGrant& g) { return g.active; }), 1);
        }
        Session unread = renewed();
        unread.grantsUnread = true;
        (void)unread.settle();
        QCOMPARE(unread.did, QStringList({"retire local_store"}));
    }

    // The provider record of a former instance goes with it, and the next update needs it.
    void aFormerInstanceStaysUntilItsRecordIsKept()
    {
        Session s = renewed(false);
        (void)s.settle();
        QCOMPARE(s.did, QStringList({"issue shell to chat", "revoke a", "retire local_store"}));
    }

    void nothingWasRenewed()
    {
        Session s;
        s.names = InstanceNames({{"shell", "shell", {}}});
        QVERIFY(s.settle().empty());
        QCOMPARE(s.asked, 0);
    }
};

QTEST_GUILESS_MAIN(BuiltInGrantsTest)
#include "built_in_grants_test.moc"
