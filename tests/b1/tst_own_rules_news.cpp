// The person's own access rules in the shell (app/lcn/OwnRulesNews.h): which start they hold back and in which words, and
// what the window is told and when. The rules' facts are written here as the launcher writes them.

#undef NDEBUG
#include "ShellRuntimeAdapter.h"
#include "lcn/OwnRulesNews.h"

#include <logos/sdk/cbor.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>

#include <cassert>
#include <iostream>
#include <utility>

using logos::lcn::ownRulesNews;
using logos::lcn::ownRulesNow;
using logos::ownrules::State;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

namespace {

void put(const QString& file, const std::vector<std::uint8_t>& bytes) {
    assert(QDir().mkpath(QFileInfo(file).path()));
    QFile f(file);
    assert(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    assert(f.write(reinterpret_cast<const char*>(bytes.data()), qsizetype(bytes.size())) == qsizetype(bytes.size()));
    f.close();
    assert(f.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
}

struct Session {
    QTemporaryDir tmp;
    const QString dir = tmp.path() + QStringLiteral("/s"), pm = tmp.path() + QStringLiteral("/pm");
    Session() {
        assert(QDir().mkpath(dir));
        assert(QFile::setPermissions(dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        put(dir + QStringLiteral("/") + QLatin1String(logos::ownrules::kMark), {1});
    }
    void facts(const State& s) const { put(dir + QStringLiteral("/") + QLatin1String(logos::ownrules::kState), encodeState(s)); }
    // One app, installed now, with the contract `chat` whose root is 0808…
    void install(const char* package, const char* module) const {
        const auto field = [](const char* name, Value v) { return Entry{Value::text(name), std::move(v)}; };
        const auto primary = field("primary_contract", Value::map({field("schema_root", Value::bytes(std::vector<std::uint8_t>(32u, 8u)))}));
        const std::string rid(32u, '1');
        const auto record = encode(Value::map({
            field("artifacts", Value::array({})),
            field("identity", Value::map({field("package", Value::text(package)), field("version", Value::text("1.0.0"))})),
            field("modules", Value::array({Value::map({field("module", Value::text(module)), primary})})),
        }));
        const QString at = pm + QStringLiteral("/install/r/") + QString::fromStdString(rid) + QStringLiteral("/m/");
        put(at + QStringLiteral("record.1"), encode(Value::map({field("format", Value::uint(1u)), field("generation", Value::uint(1u)),
                                                                field("record", Value::bytes(record))})));
        put(at + QStringLiteral("manifest.cbor"), {1});
        put(pm + QStringLiteral("/install/index"),
            encode(Value::map({field("format", Value::uint(1u)),
                               field("records", Value::array({Value::map({field("generation", Value::uint(1u)), field("package", Value::text(package)),
                                                                          field("rid", Value::text(rid)), field("version", Value::text("1.0.0"))})})),
                               field("sequence", Value::uint(1u))})));
    }
    // The list has an earlier version of the app, with a contract of this name.
    void listed(const char* package, const char* contract) const {
        put(dir + QStringLiteral("/") + QLatin1String(logos::ownrules::kKnownApps),
            logos::ownrules::encodeApps({{package, "0.9.0", "", false, {contract}, {{contract, std::string(64u, '7')}}}}));
    }
    std::shared_ptr<logos::ownrules::KnownApps> apps(std::uint64_t since = 1) const { return logos::lcn::knownAppsOf(dir, pm, since); }
};

const logos::builtin::InstanceNames kNames({{"intents", "intents_g2", {}}, {"shell", "shell", {}}});

void whichStartIsHeldBack() {
    Session s;
    State rules;
    rules.at = "today";
    rules.denied = {{"chat", {std::string(64u, '7')}}};
    s.facts(rules);
    s.install("logos-chat-ui", "chat");
    const auto guard = logos::lcn::guardOf(s.apps(), kNames);

    const auto held = guard(QStringLiteral("chat-1"), QStringLiteral("chat"), QStringLiteral("logos-chat-ui"), QStringLiteral("1.0.0"));
    assert(held && held->app == QLatin1String("logos-chat-ui"));
    assert(held->ofTheOpened() == QLatin1String("One of your rules is for this app. Restart Basecamp to open it."));
    assert(held->byName() == QLatin1String("One of your rules is for logos-chat-ui. Restart Basecamp to open it."));
    // Where no start makes the rules anew, the words promise nothing of a restart alone.
    rules.follow = false;
    s.facts(rules);
    assert(logos::lcn::guardOf(s.apps(), kNames)(QStringLiteral("chat-1"), QStringLiteral("chat"), {}, {})->byName() ==
           QLatin1String("One of your rules is for another version of logos-chat-ui. To open this version, take the rule out with logosctl, or give "
                         "it again for this version (logs/launcher.log says how), and restart Basecamp."));
    rules.follow = true;
    s.facts(rules);
    // Another name for the contract: the window has the rule, the former name and the present ones, all as they are.
    State former = rules;
    former.rules["talk"] = "policy add-rule --kind=deny --subject-module=100%1 --contract=talk";
    former.denied = {{"talk", {std::string(64u, '7')}}};
    s.facts(former);
    s.listed("logos-chat-ui", "talk");
    const auto renamed = logos::lcn::guardOf(s.apps(), kNames)(QStringLiteral("chat-1"), QStringLiteral("chat"), {}, {});
    assert(renamed && renamed->ofTheOpened() ==
           QLatin1String("One of your rules is for a contract that this app had in another version. This version has none of that name, and Basecamp "
                         "cannot tell whether it is one of the others now. So it does not open. Change the rule or take it out, and restart Basecamp."
                         "\nThe rule is for the contract: talk\nThis version has: chat"
                         "\nThe rule: policy add-rule --kind=deny --subject-module=100%1 --contract=talk"
                         "\nSuch a rule is for the contract or module that it names, and no rule is for all that an app provides. "
                         "After a new version, look at what the app has."));
    // The same for a module, with the line that holds for all that the app does.
    former.denied.clear();
    former.modules = {{"talk", "", "", "policy add-rule --kind=deny --subject-module=talk --contract=100%1"}};
    s.facts(former);
    const auto module = logos::lcn::guardOf(s.apps(), kNames)(QStringLiteral("chat-1"), QStringLiteral("chat"), {}, {});
    assert(module && module->byName() ==
           QLatin1String("One of your rules is for a module that logos-chat-ui had in another version. This version has none of that name, and Basecamp "
                         "cannot tell whether it is one of the others now. So it does not open. Change the rule or take it out, and restart Basecamp."
                         "\nThe rule is for the module: talk\nThis version has: chat"
                         "\nThe rule: policy add-rule --kind=deny --subject-module=talk --contract=100%1"
                         "\nThis one says the same of every module of the app, whatever it is called, and of a package of that name from another publisher too: policy add-rule --kind=deny --subject-package=logos-chat-ui --contract=100%1"));
    s.facts(rules);
    // The Runtime's list of modules has no package.
    assert(guard(QStringLiteral("chat-1"), QStringLiteral("chat"), {}, {}));
    assert(!guard(QStringLiteral("mail-1"), QStringLiteral("mail"), {}, {}));
    // An app that calls its module as a part of Basecamp is called does not stop that part, by its former or present name.
    assert(!guard(QStringLiteral("intents_g2"), QStringLiteral("chat"), {}, {}));
    assert(!guard(QStringLiteral("intents"), QStringLiteral("chat"), {}, {}));

    // The shell's own starts are answered with it, and nothing is asked of logosd.
    logos::shell::ShellRuntimeAdapter adapter({}, s.dir.toStdString() + "/none.sock", "external");
    adapter.setStartGuard(guard);
    int answers = 0;
    QString words;
    const auto answer = [&](bool ok, const QString& why) {
        assert(!ok);
        ++answers;
        words = why;
    };
    adapter.startModuleAsync(QStringLiteral("chat"), answer);
    assert(answers == 1 && words == held->byName());
    adapter.recoverModuleAsync(QStringLiteral("chat"), answer);
    assert(answers == 2 && words == held->byName());
    assert(adapter.heldBack(QStringLiteral("chat")) && !adapter.heldBack(QStringLiteral("mail")));

    // Without the launcher's facts nobody can say, and what came in this run waits.
    Session none;
    none.install("logos-chat-ui", "chat");
    const auto unsure = logos::lcn::guardOf(none.apps(), kNames)(QStringLiteral("chat-1"), QStringLiteral("chat"), {}, {});
    assert(unsure && unsure->byName() == QLatin1String("Basecamp cannot see whether one of your rules is for logos-chat-ui. Restart Basecamp to open it."));

    // Nor where what is installed cannot be read, and then the module's name has to do. No part of Basecamp waits for that.
    put(none.pm + QStringLiteral("/install/index"), {1});
    const auto blind = logos::lcn::guardOf(none.apps(), kNames);
    assert(blind(QStringLiteral("mail-1"), QStringLiteral("mail"), {}, {})->byName() ==
           QLatin1String("Basecamp cannot see whether one of your rules is for mail. Restart Basecamp to open it."));
    assert(!blind(QStringLiteral("intents_g2"), QStringLiteral("intents_module"), {}, {}));
    put(s.pm + QStringLiteral("/install/index"), {1});
    const auto unlisted = logos::lcn::guardOf(s.apps(), kNames)(QStringLiteral("chat-1"), QStringLiteral("chat"), {}, {});
    assert(unlisted && unlisted->ofTheOpened() == QLatin1String("One of your rules is for this app, but Basecamp cannot read which version of it is "
                                                                "installed. Try again, or restart Basecamp."));
}

void whyAnAppIsNotSetUp() {
    Session s;
    State rules;
    rules.at = "today";
    rules.controlled = {{"chat", true}, {"notes", false}};
    s.facts(rules);
    const auto apps = s.apps();
    const QString reason = QStringLiteral("policy.rules[4] names %1 already");   // with logosd's own words, whatever they are
    const auto said = [&reason](const auto& from, const char* module) { return logos::lcn::whyNotSetUp(*from, QString::fromLatin1(module), reason); };
    assert(said(apps, "chat") ==
           QStringLiteral("one of your own rules lets something start, stop or watch the app that had this name. Restart Basecamp, then install it "
                          "again. logosd says: ") + reason);
    // A line that the launcher cannot read any more: every start sets what it gave last, so a restart alone does not help.
    assert(said(apps, "notes") ==
           QStringLiteral("one of your own rules lets something start, stop or watch the app that had this name, and Basecamp cannot read that rule "
                          "any more. Put # before its line in own-changes, restart Basecamp, then install it again. logosd says: ") + reason);
    assert(said(apps, "mail") == reason);
    Session none;
    assert(said(none.apps(), "chat") == reason);
}

void whatTheWindowIsToldAndWhen() {
    Session s;
    QSettings told(s.tmp.path() + QStringLiteral("/own-rules.ini"), QSettings::IniFormat);
    State facts;
    facts.at = "one";
    s.facts(facts);
    assert(ownRulesNow(*s.apps(), s.dir).isEmpty() && ownRulesNews(*s.apps(), s.dir, told).isEmpty());

    // At the first start where it is so, and not at the next one.
    facts.at = "two";
    facts.lasting.apps["logos-chat-ui"] = {.stay = 2, .oneVersion = 1};
    facts.taken = 1;
    s.facts(facts);
    QVariantMap news = ownRulesNews(*s.apps(), s.dir, told);
    assert(news.value(QStringLiteral("apps")).toList().size() == 1 && news.value(QStringLiteral("taken")).toInt() == 1);
    assert(news.value(QStringLiteral("folder")).toString() == QDir::toNativeSeparators(s.dir));
    const QVariantMap app = news.value(QStringLiteral("apps")).toList().at(0).toMap();
    assert(app.value(QStringLiteral("app")) == QLatin1String("logos-chat-ui") && app.value(QStringLiteral("stay")).toInt() == 2 &&
           app.value(QStringLiteral("oneVersion")).toInt() == 1 && app.value(QStringLiteral("wait")).toInt() == 0);
    assert(ownRulesNews(*s.apps(), s.dir, told).isEmpty());   // the shell alone started again
    facts.at = "three";
    facts.taken = 0;
    s.facts(facts);
    assert(ownRulesNews(*s.apps(), s.dir, told).isEmpty());
    // The page has it all the time, without what happened at one start.
    const QVariantMap now = ownRulesNow(*s.apps(), s.dir);
    assert(now.value(QStringLiteral("apps")).toList().size() == 1 && !now.contains(QStringLiteral("taken")));

    // What look() found is on the page, and the notice has what came since. An app chooses its name.
    const QVariantMap more = ownRulesNow(*s.apps(), s.dir, {"logos-chat-ui", "mail\napp"}), came = logos::lcn::ownRulesGrown({"mail\napp"}, s.dir);
    assert(more.value(QStringLiteral("grown")).toStringList() == QStringList({QStringLiteral("logos-chat-ui"), QStringLiteral("mail app")}));
    assert(more.value(QStringLiteral("apps")).toList().size() == 1 && !now.contains(QStringLiteral("grown")));
    assert(came.value(QStringLiteral("grown")).toStringList() == QStringList(QStringLiteral("mail app")) && came.value(QStringLiteral("readable")).toBool() &&
           !came.contains(QStringLiteral("apps")) && logos::lcn::ownRulesGrown({}, s.dir).isEmpty());

    // It changed: all of it again. What happened at this start alone comes without the list.
    facts.at = "four";
    facts.lasting.refused = 1;
    s.facts(facts);
    news = ownRulesNews(*s.apps(), s.dir, told);
    assert(news.value(QStringLiteral("refused")).toInt() == 1 && news.value(QStringLiteral("apps")).toList().size() == 1);
    facts.lasting.refused = 0;
    facts.lasting.apps.clear();
    facts.lasting.unmatched = 1;
    s.facts(facts);
    news = ownRulesNews(*s.apps(), s.dir, told);
    assert(news.value(QStringLiteral("unmatched")).toInt() == 1 && news.value(QStringLiteral("apps")).toList().isEmpty());
    facts.at = "five";
    facts.backAgain = 1;
    s.facts(facts);
    news = ownRulesNews(*s.apps(), s.dir, told);
    assert(news.value(QStringLiteral("backAgain")).toInt() == 1 && !news.contains(QStringLiteral("apps")));

    // It ended, and came again later: that is new.
    State clean;
    clean.at = "six";
    s.facts(clean);
    assert(ownRulesNews(*s.apps(), s.dir, told).isEmpty() && ownRulesNow(*s.apps(), s.dir).isEmpty());
    facts.at = "seven";
    facts.backAgain = 0;
    s.facts(facts);
    assert(ownRulesNews(*s.apps(), s.dir, told).value(QStringLiteral("unmatched")).toInt() == 1);

    // Written down in another form: every app waits.
    put(s.dir + QStringLiteral("/") + QLatin1String(logos::ownrules::kState), {1});
    assert(ownRulesNow(*s.apps(), s.dir).value(QStringLiteral("allWait")) == QVariant(true));
    // Without facts it is said each time, since the hold is there each time. A session of nobody's launcher has no rules.
    assert(QFile::remove(s.dir + QStringLiteral("/") + QLatin1String(logos::ownrules::kState)));
    assert(ownRulesNews(*s.apps(), s.dir, told).value(QStringLiteral("readable")) == QVariant(false));
    assert(ownRulesNow(*s.apps(), s.dir).value(QStringLiteral("readable")) == QVariant(false));
    assert(ownRulesNow(*s.apps(), s.dir).value(QStringLiteral("allWait")) == QVariant(false));
    assert(QFile::remove(s.dir + QStringLiteral("/") + QLatin1String(logos::ownrules::kMark)));
    assert(ownRulesNews(*s.apps(), s.dir, told).isEmpty() && ownRulesNow(*s.apps(), s.dir).isEmpty());
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    whichStartIsHeldBack();
    whyAnAppIsNotSetUp();
    whatTheWindowIsToldAndWhen();
    std::cout << "tst_own_rules_news: ALL PASSED\n";
    return 0;
}
