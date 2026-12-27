// The person's own access rules when apps come and go (launcher/OwnRules.h), without a file and without a program.

#undef NDEBUG
#include "Json.h"
#include "OwnRules.h"
#include "own_rules_standin.h"

#include <iostream>

using namespace logos::launcher;
using logos::builtin::InstanceNames;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

namespace {

#define EQ(a, b)                                                                          \
    do {                                                                                  \
        const auto x = (a);                                                               \
        const decltype(x) y = (b);                                                        \
        if (!(x == y)) std::cerr << __LINE__ << ": " << x << "\n   wanted " << y << "\n"; \
        assert(x == y);                                                                   \
    } while (false)

const std::string kKey(96, 'a'), kOther(96, 'b');
KnownApp app(const std::string& package, const std::string& key, const std::string& module, std::uint8_t root, bool there = true) {
    return {{package, key}, {module}, {{module, standin::Reader::root(root)}}, there, {}};
}
const KnownApp kChat = app("logos-chat-ui", kKey, "chat", 8);

std::string shownSelector(const Value* v) {
    std::string out;
    if (!v) return out;
    auto entries = v->entries();   // by name: a line's own order is not the policy's
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.key.text_view() < b.key.text_view(); });
    for (const Entry& e : entries) {
        out += (out.empty() ? "" : "&") + std::string(e.key.text_view().substr(0, 1));
        for (const Value& one : e.value.items())
            out += ":" + (one.is(logos::sdk::cbor::Kind::Bytes) ? std::string(one.data()[0] == 0xaa ? "aa" : "bb") : std::string(one.text_view()));
    }
    return out;
}
// "deny chat -> 7" and so on: enough to see whom a rule is for.
std::string shown(const OwnRules& own) {
    std::string out;
    std::vector<Value> rules;
    for (const auto& g : own.given)
        for (const Bytes& r : g.record.rules) rules.push_back(*logos::sdk::cbor::decode(r));
    for (const Value& r : rules) {
        const Value& s = r.find("scopes")->items().front();
        out += std::string(r.find("kind")->text_view()) + " " + shownSelector(r.find("subject")) + " > " +
               (s.find("contract") ? std::to_string(s.find("contract")->find("schema_root")->data()[0]) : std::string(s.find("kind")->text_view())) +
               (s.find("providers") ? " by " + shownSelector(s.find("providers")) : "") +
               (s.find("targets") ? " on " + shownSelector(s.find("targets")) : "") + "\n";
    }
    return out;
}

struct Bench {
    standin::Reader reader;
    std::vector<OwnRecord> records;
    Bench() {
        reader.builtIns = {{"shell", "basecamp_shell"}, {"intents", "intents_module"}};
        reader.contracts = {{"intents_module", {7}}, {"chat", {8}}, {"notes", {6}}};
        reader.apps = {kChat};
    }
    OwnRules start(const std::string& file) {
        reader.file = file;
        OwnRulesInput in;
        in.lines = reader.read(file, InstanceNames{});
        in.apps = reader.apps;
        in.before = records;
        in.gives = [this](const std::vector<std::string>& words, std::string* why) { return reader.gives(words, why); };
        OwnRules out = ownRules(in);
        if (out.faults.empty()) {   // as the mark gives them back
            std::vector<OwnRecord> all;
            for (const auto& g : out.given) all.push_back(g.record);
            const auto kept = logos::sdk::cbor::decode(logos::sdk::cbor::encode(recordsValue(all)));
            assert(kept);
            records = recordsFrom(&*kept);
        }
        return out;
    }
};
std::string news(const OwnRules& r) {
    std::string out;
    for (const auto& [who, n] : r.news)
        out += who + " stay=" + std::to_string(n.stay) + " wait=" + std::to_string(n.wait) + " another=" + std::to_string(n.another) +
               " several=" + std::to_string(n.several) + " unknown=" + std::to_string(n.unknown) + "\n";
    return out;
}

const std::string kDeny = "policy add-rule --kind=deny --subject-module=chat --contract=intents_module --action=call\n";
const std::string kAllow = "policy add-rule --kind=allow --subject-module=chat --contract=intents_module --action=call\n";

void aNoteIsSaidOnce() {
    Bench b;
    const std::string line = "policy add-rule --kind=deny --subject-instance=m-1-1 --contract=intents_module --action=call\n";
    OwnRules r = b.start(kDeny + line);
    assert(r.faults.empty() && r.given.size() == 2u);
    EQ(r.notes.size(), std::size_t(1));
    EQ(r.notes[0], "own-changes, line 2: the name m-1-1 is for this installation alone:\n  " + line.substr(0, line.size() - 1u));
    assert(b.start(kDeny + line).notes.empty());
    // Not of one that the launcher wrote, and not of one that cannot be used.
    assert(Bench().start("# taken over by Logos Basecamp\n" + line).notes.empty());
    r = Bench().start("policy add-rule --kind=deny --subject-instance=m-1-1 --contract=nobody --action=call\n");
    assert(r.faults.size() == 1u && r.notes.empty());
}

void anAllowIsForOneApp() {
    Bench b;
    const std::string bound = "allow m:chat&p:logos-chat-ui&s:aa > 7\n";
    EQ(shown(b.start(kAllow)), bound);

    // Gone: the same rule, which matches nobody then. It holds again the moment that this app is back.
    b.reader.apps[0].there = false;
    OwnRules r = b.start(kAllow);
    EQ(shown(r), bound);
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=1 another=0 several=0 unknown=0\n"));

    // Another key, or another package, under the same module name: the rule is still for the first one.
    for (const AppOrigin& other : {AppOrigin{"logos-chat-ui", kOther}, AppOrigin{"chat-of-somebody", kKey}}) {
        b.reader.apps = {kChat, app(other.package, other.signer, "chat", 8)};
        b.reader.apps[0].there = false;
        r = b.start(kAllow);
        EQ(shown(r), bound);
        EQ(news(r), std::string("logos-chat-ui stay=0 wait=0 another=1 several=0 unknown=0\n"));
        EQ(r.said.size(), std::size_t(1));
        const std::string line = kAllow.substr(0, kAllow.size() - 1u) + " --subject-package=" + other.package + " --subject-signer=" + other.signer;
        assert(r.said[0].find(line) != std::string::npos);

        // It does not pass to the other one by an edit, by a second line of the same words, or with a lost mark.
        const std::string edited = std::string(kAllow).replace(kAllow.find("=call"), 5u, "=discover");
        const std::string second = std::string(kAllow).replace(kAllow.find(" --kind=allow"), 13u, "");
        for (const auto& [file, lost] : {std::pair{edited, false}, std::pair{second, false}, std::pair{kAllow, true}}) {
            Bench after = b;
            if (lost) after.records.clear();
            r = after.start(file);
            assert(r.faults.empty());
            EQ(shown(r), std::string());
            EQ(news(r), std::string("chat stay=0 wait=0 another=0 several=1 unknown=0\n"));
            assert(r.said[0].find("--subject-package=" + other.package + " --subject-signer=" + other.signer) != std::string::npos);
        }
        // The person puts the line in the place of the first.
        Bench after = b;
        r = after.start(line + "\n");
        assert(r.faults.empty() && r.news.empty());
        EQ(shown(r), "allow m:chat&p:" + other.package + "&s:" + std::string(other.signer == kKey ? "aa" : "bb") + " > 7\n");
    }
    // The first one again: nothing to tell.
    b.reader.apps = {kChat};
    r = b.start(kAllow);
    EQ(shown(r), bound);
    assert(r.news.empty() && r.said.empty());

    // A line written while the app is gone is for the one that was there, if there was only one.
    Bench late;
    late.reader.apps[0].there = false;
    EQ(shown(late.start(kAllow)), bound);
    late = Bench();
    late.reader.apps = {app("logos-chat-ui", kOther, "chat", 8, false), app("logos-chat-ui", kKey, "chat", 8, false)};
    r = late.start(kAllow);
    EQ(shown(r), std::string());
    assert(r.said[0].find("replace the line") == std::string::npos);
}

void severalAppsInOneLine() {
    Bench b;
    b.reader.apps.push_back(app("notes", kOther, "notes", 6));
    const std::string both = "policy add-rule --kind=allow --subject-module=basecamp_shell,chat,notes --contract=intents_module\n";
    EQ(shown(b.start(both)), std::string("allow m:chat&p:logos-chat-ui&s:aa > 7\n"
                                               "allow m:notes&p:notes&s:bb > 7\n"
                                               "allow m:basecamp_shell > 7\n"));
    // Whom a rule is for, on both sides.
    const std::string sides = "policy add-rule --kind=allow --subject-module=chat --provider-module=notes --contract=intents_module\n";
    EQ(shown(b.start(sides)), std::string("allow m:chat&p:logos-chat-ui&s:aa > 7 by m:notes&p:notes&s:bb\n"));
}

void aPackageWithoutAKey() {
    const std::string line = "policy add-rule --kind=allow --subject-module=chat --subject-package=logos-chat-ui --contract=intents_module\n";
    const std::string bound = "allow m:chat&p:logos-chat-ui&s:aa > 7\n", written = "allow m:chat&p:logos-chat-ui > 7\n";
    Bench b;
    EQ(shown(b.start(line)), bound);
    // Another key for that package: the line stays with the one that it got.
    b.reader.apps = {app("logos-chat-ui", kKey, "chat", 8, false), app("logos-chat-ui", kOther, "chat", 8)};
    OwnRules r = b.start(line);
    EQ(shown(r), bound);
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=0 another=1 several=0 unknown=0\n"));
    assert(r.said[0].find("\n  " + line.substr(0, line.size() - 1u) + " --subject-signer=" + kOther) != std::string::npos);
    // The one that is gone: it waits, also where the list is lost.
    b.reader.apps = {app("logos-chat-ui", kKey, "chat", 8, false)};
    r = b.start(line);
    EQ(shown(r), bound);
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=1 another=0 several=0 unknown=0\n"));
    // A new line where no key is known, or two: as the person wrote it. With two it is for both publishers, and that is said
    // once, with the line that is for the present one alone.
    const std::string alone = std::string(line).replace(line.find(" --subject-module=chat"), 22u, "");
    const auto withKey = [](const std::string& l) { return l.substr(0, l.size() - 1u) + " --subject-signer=" + kOther; };
    Bench none, two;
    none.reader.apps = {app("logos-chat-ui", "", "chat", 8)};
    r = none.start(line);
    EQ(shown(r), written);
    assert(r.news.empty() && r.notes.empty());
    two.reader.apps = {app("logos-chat-ui", kKey, "chat", 8, false), app("logos-chat-ui", kOther, "chat", 8)};
    for (const std::string& l : {line, alone}) {
        r = two.start(l);
        EQ(shown(r), l == line ? written : std::string("allow p:logos-chat-ui > 7\n"));
        assert(r.news.empty() && r.said.empty());
        EQ(r.notes.size(), std::size_t(1));
        assert(r.notes[0].find("own-changes, line 1: logos-chat-ui has come from more than one publisher") == 0u);
        assert(r.notes[0].find("It holds for each of them: " + l.substr(0, l.size() - 1u) + "\n") != std::string::npos);
        assert(r.notes[0].substr(r.notes[0].rfind("\n  ") + 3u) == withKey(l));
        assert(two.start(l).notes.empty());
        assert(two.start(withKey(l) + "\n").notes.empty());
        assert(two.start(std::string(l).replace(l.find("allow"), 5u, "deny")).notes.empty());
    }
    // The mark is lost, or the line edited: the key that it had got is gone as well.
    b.reader.apps = two.reader.apps;
    EQ(shown(b.start(line)), bound);
    b.records.clear();
    r = b.start(line);
    EQ(shown(r), written);
    EQ(r.notes.size(), std::size_t(1));
    two.reader.apps[1].there = false;   // no key can be proposed
    two.records.clear();
    r = two.start(line);
    assert(r.notes.size() == 1u && r.notes[0].find("replace the line") == std::string::npos);
    // A key in the line, a package alone, and a deny: nothing is added.
    EQ(shown(Bench().start(withKey(line) + "\n")), std::string("allow m:chat&p:logos-chat-ui&s:bb > 7\n"));
    r = Bench().start(alone);
    EQ(shown(r), std::string("allow p:logos-chat-ui > 7\n"));
    assert(r.notes.empty());
    EQ(shown(Bench().start(std::string(line).replace(line.find("allow"), 5u, "deny"))), "deny" + written.substr(5));
    // Two packages: one rule for each, with its own key.
    Bench both;
    both.reader.apps.push_back(app("notes", kOther, "notes", 6));
    EQ(shown(both.start("policy add-rule --kind=allow --subject-module=chat,notes --subject-package=logos-chat-ui,notes "
                        "--contract=intents_module\n")),
       std::string("allow m:chat:notes&p:logos-chat-ui&s:aa > 7\nallow m:chat:notes&p:notes&s:bb > 7\n"));
    // One of them has had two keys. A key in the line would be for the other one as well, so no line is proposed.
    both.records.clear();
    both.reader.apps.push_back(app("notes", kKey, "notes", 6, false));
    r = both.start("policy add-rule --kind=allow --subject-module=chat,notes --subject-package=logos-chat-ui,notes --contract=intents_module\n");
    EQ(shown(r), std::string("allow m:chat:notes&p:logos-chat-ui&s:aa > 7\nallow m:chat:notes&p:notes > 7\n"));
    assert(r.notes.size() == 1u && r.notes[0].find("line 1: notes has come") != std::string::npos &&
           r.notes[0].find("replace the line") == std::string::npos);
    // Where a start is allowed as well. Runtime Control takes no key (G295), so there it stays as it is.
    const std::string start = "policy add-rule --kind=allow --subject-instance=logosctl --scope=SCOPE --action=start --target-module=chat "
                              "--target-package=logos-chat-ui\n";
    const auto in = [&start](const std::string& scope) { return std::string(start).replace(start.find("SCOPE"), 5u, scope); };
    EQ(shown(Bench().start(in("module-execution"))), std::string("allow i:logosctl > module-execution on m:chat&p:logos-chat-ui&s:aa\n"));
    EQ(shown(Bench().start(in("runtime-control"))), std::string("allow i:logosctl > runtime-control on m:chat&p:logos-chat-ui\n"));
    two.records.clear();
    assert(two.start(in("runtime-control")).notes.empty() && two.start(in("module-execution")).notes.size() == 1u);
}

void theNameOfAnAppsContract() {
    // By its contract alone a provider is whoever has that interface.
    const std::string line = "policy add-rule --kind=allow --subject-instance=shell --contract=chat\n";
    Bench b;
    EQ(shown(b.start(line)), std::string("allow i:shell > 8\n"));
    // The app has a new version of it.
    b.reader.apps = {app("logos-chat-ui", kKey, "chat", 9)};
    b.reader.contracts["chat"] = {9, 8};
    EQ(shown(b.start(line)), std::string("allow i:shell > 9\n"));
    // Somebody else's app has a contract of that name: the line does not go over to it.
    b.reader.apps[0].there = false;
    b.reader.apps.push_back(app("chat-of-somebody", kOther, "chat", 5));
    b.reader.contracts["chat"] = {5, 9, 8};
    OwnRules r = b.start(line);
    EQ(shown(r), std::string("allow i:shell > 9\n"));
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=0 another=1 several=0 unknown=0\n"));
    const std::string named = line.substr(0, line.size() - 1u) + " --provider-package=chat-of-somebody --provider-signer=" + kOther;
    assert(r.said[0].find(named) != std::string::npos);
    b.records.clear();
    r = b.start(line);
    EQ(shown(r), std::string());
    EQ(news(r), std::string("chat stay=0 wait=0 another=0 several=1 unknown=0\n"));
    r = b.start(named + "\n");
    EQ(shown(r), std::string("allow i:shell > 5 by p:chat-of-somebody&s:bb\n"));
    assert(r.news.empty());
}

void startAndStop() {
    Bench b;
    const std::string line = "policy add-rule --kind=allow --subject-instance=logosctl --scope=SCOPE --action=start --target-module=chat\n";
    const auto in = [&line](const std::string& scope) { return std::string(line).replace(line.find("SCOPE"), 5u, scope); };
    const std::string execution = "allow i:logosctl > module-execution on m:chat&p:logos-chat-ui&s:aa\n",
                      control = "allow i:logosctl > runtime-control on m:chat\n";
    OwnRules both = b.start(in("module-execution") + in("runtime-control"));
    EQ(shown(both), execution + control);
    using Controlled = std::map<std::string, bool>;
    assert((controlledModules(both.given) == Controlled{{"chat", true}}));
    both.given[1].record.leftOut = true;
    assert(controlledModules(both.given).empty());
    std::string deny = in("runtime-control");
    deny.replace(deny.find("allow"), 5u, "deny");
    assert(controlledModules(b.start(deny).given).empty());
    b.records.clear();
    b.start(in("module-execution") + in("runtime-control"));
    // Runtime Control knows a target by its module alone (G295): that half goes while another one could have the name.
    b.reader.apps[0].there = false;
    OwnRules r = b.start(in("module-execution") + in("runtime-control"));
    EQ(shown(r), execution);
    assert(controlledModules(r.given).empty());
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=2 another=0 several=0 unknown=0\n"));
    b.reader.apps.push_back(app("logos-chat-ui", kOther, "chat", 8));
    EQ(shown(b.start(in("module-execution") + in("runtime-control"))), execution);
    b.reader.apps = {kChat};
    EQ(shown(b.start(in("module-execution") + in("runtime-control"))), execution + control);
    // The app is gone and in no list: what the lines gave last holds, and no start takes it out.
    b.reader.apps.clear();
    r = b.start(in("module-execution") + in("runtime-control"));
    EQ(shown(r), execution + control);
    assert(r.asBefore == 2u && (controlledModules(r.given) == Controlled{{"chat", false}}));
    // Beside one that can be read, for the same name.
    r.given.push_back(both.given[1]);
    r.given.back().record.leftOut = false;
    assert((controlledModules(r.given) == Controlled{{"chat", false}}));
}

void aDenyIsForTheName() {
    Bench b;
    const std::string rule = "deny m:chat > 7\n";
    EQ(shown(b.start(kDeny)), rule);
    b.reader.apps[0].there = false;
    OwnRules r = b.start(kDeny);
    EQ(shown(r), rule);
    EQ(news(r), std::string("logos-chat-ui stay=1 wait=0 another=0 several=0 unknown=0\n"));
    // It holds for another app of that name too, and there is nothing to tell.
    b.reader.apps.push_back(app("chat-of-somebody", kOther, "chat", 8));
    r = b.start(kDeny);
    EQ(shown(r), rule);
    assert(r.news.empty());
}

void aDenyKeepsEveryRootThatItHasGiven() {
    const std::string line = "policy add-rule --kind=deny --subject-instance=shell --contract=chat --action=call\n";
    Bench b;
    EQ(shown(b.start(line)), std::string("deny i:shell > 8\n"));
    // The next version of the contract can extend this one, and the app then serves both.
    b.reader.apps = {app("logos-chat-ui", kKey, "chat", 9)};
    b.reader.contracts["chat"] = {9};
    for (int again = 0; again < 2; ++again) EQ(shown(b.start(line)), std::string("deny i:shell > 9\ndeny i:shell > 8\n"));
    const OwnRules r = b.start(line);
    using Roots = std::map<std::string, std::set<std::string>>;
    const auto root = [](std::uint8_t b) { return standin::Reader::root(b); };
    // Whose app is held back when it comes with a third one.
    assert((deniedContracts(r.given, {app("logos-chat-ui", kKey, "chat", 9), app("logos-chat-ui", kKey, "chat", 8)}, true) ==
            Roots{{"chat", {root(8), root(9)}}}));
    // By the line's own word too: without the list of apps nobody knows whose root 8 is.
    assert((deniedContracts(r.given, {}, true) == Roots{{"chat", {root(8), root(9)}}}));
    // One that the rules were made with is not held for good, also when none of them is for it. An app of another name does
    // not matter, and a version whose description is missing counts as unseen.
    assert((deniedContracts(r.given, {app("logos-chat-ui", kKey, "chat", 10), app("mail", kKey, "mail", 11)}, true) ==
            Roots{{"chat", {root(8), root(9), root(10)}}}));
    KnownApp without = app("logos-chat-ui", kKey, "chat", 10);
    without.undescribed = {root(10)};
    assert((deniedContracts(r.given, {without}, true) == Roots{{"chat", {root(8), root(9)}}}));
    assert(deniedContracts(b.start(kAllow).given, b.reader.apps, true).empty());
    // Not made from lines: the rules are for the versions that they name, whatever is known of the others.
    assert((deniedContracts(r.given, {app("logos-chat-ui", kKey, "chat", 10), app("logos-chat-ui", kKey, "chat", 9)}, false) ==
            Roots{{"chat", {root(8), root(9)}}}));
    // A line by the root alone: the name comes from the list.
    const OwnRules byRoot = b.start("policy add-rule --kind=deny --subject-instance=shell --contract=" + root(9) + "\n");
    assert((deniedContracts(byRoot.given, b.reader.apps, true) == Roots{{"chat", {root(9)}}}));
    // `#` before the line takes all of it away, and a line that is written again begins anew.
    EQ(shown(b.start("# " + line)), std::string());
    EQ(shown(b.start(line)), std::string("deny i:shell > 9\n"));
}

void aRuleThatNoNameSays() {
    // By the root, or whole: neither follows the app, and both hold when nothing here has the contract.
    const std::string byRoot = "policy add-rule --kind=deny --subject-module=basecamp_shell --contract=" + standin::Reader::root(8) + "\n";
    Bench b;
    b.reader.contracts.erase("chat");
    b.reader.apps.clear();
    EQ(shown(b.start(byRoot)), std::string("deny m:basecamp_shell > 8\n"));
    const std::string whole = "kept-rule " + toHex(b.records[0].rules[0]) + "\n";
    EQ(shown(b.start(whole)), std::string("deny m:basecamp_shell > 8\n"));
    // Told by what the rule itself says.
    b.reader.apps = {kChat};
    b.reader.apps[0].there = false;
    b.reader.contracts["chat"] = {8};
    EQ(news(b.start(whole)), std::string("logos-chat-ui stay=1 wait=0 another=0 several=0 unknown=0\n"));
    // Something else was made of it, also in the launcher's own block.
    const OwnRules r = b.start("# taken over by Logos Basecamp, today\nkept-rule 00\n");
    assert(r.faults.size() == 1u && r.faults[0].find("line 2: that is no rule") != std::string::npos);
}

void onlyALineThatNeverAppliedStopsAStart() {
    const std::string onChat = "policy add-rule --kind=deny --subject-instance=shell --contract=chat --action=call\n";
    Bench b;
    EQ(shown(b.start(onChat)), std::string("deny i:shell > 8\n"));
    // Everything about the app is lost. What the line gave last holds.
    b.reader.apps.clear();
    b.reader.contracts.erase("chat");
    OwnRules r = b.start(onChat + kAllow);
    EQ(r.faults.size(), std::size_t(1));   // the other one is new, and names what never was
    assert(r.faults[0].find("line 2: there is no module chat") != std::string::npos && r.faults[0].find("--kind=allow") != std::string::npos);
    r = b.start(onChat);
    assert(r.faults.empty());
    EQ(shown(r), std::string("deny i:shell > 8\n"));
    EQ(r.asBefore, 1u);
    r = b.start(onChat);   // and again
    EQ(shown(r), std::string("deny i:shell > 8\n"));
    // An edited line is a new one.
    r = b.start("policy add-rule --kind=deny --subject-instance=shell --contract=chat --action=discover\n");
    EQ(r.faults.size(), std::size_t(1));
    // One that the launcher wrote is none of the person's typing, also where the mark is lost.
    b.records.clear();
    r = b.start("# taken over by Logos Basecamp, today\n" + onChat);
    assert(r.faults.empty() && r.given.empty());
    EQ(r.asBefore, 1u);
    assert(r.said[0].find("It does nothing now") != std::string::npos);
    // The empty line ends what the launcher wrote.
    EQ(b.start("# taken over by Logos Basecamp, today\n\n" + onChat).faults.size(), std::size_t(1));

    // What logosctl does not take is the same: a stop for a new line, the last rule for an old one.
    Bench c;
    const std::string refused = "policy add-rule --kind=deny --subject-instance=shell --contract=chat --refuse=1\n";
    r = c.start(refused);
    assert(r.faults.size() == 1u && r.faults[0].find("logosctl does not take it") != std::string::npos);
    // The name of an app's instance is gone with the next installation.
    r = c.start("policy add-rule --kind=allow --subject-instance=m-1f-7 --contract=chat\n");
    assert(r.faults.size() == 1u && r.faults[0].find("write the module's name") != std::string::npos);
    // A setting has a value that may be secret: the line is not in the message.
    r = c.start("daemon config module-config intents --set password=hunter2\n");
    assert(r.faults.size() == 1u && r.faults[0].find("hunter2") == std::string::npos);
}

void anAppThatNobodySigned() {
    Bench b;
    b.reader.apps = {app("logos-chat-ui", "", "chat", 8)};
    OwnRules r = b.start(kAllow + kDeny);
    EQ(shown(r), std::string("deny m:chat > 7\n"));
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=0 another=0 several=0 unknown=1\n"));
    // Then a signed one comes: the name has had two, and the line does not say which.
    b.reader.apps = {app("logos-chat-ui", "", "chat", 8, false), kChat};
    EQ(news(b.start(kAllow)), std::string("chat stay=0 wait=0 another=0 several=1 unknown=0\n"));
    // The list of the apps is lost: the one that was bound keeps its rule, a new line waits.
    b = Bench();
    (void)b.start(kAllow);
    b.reader.apps = {app("logos-chat-ui", "", "chat", 8)};
    r = b.start(kAllow);
    EQ(shown(r), std::string("allow m:chat&p:logos-chat-ui&s:aa > 7\n"));
    EQ(news(r), std::string("logos-chat-ui stay=0 wait=0 another=0 several=0 unknown=1\n"));
    b.records.clear();
    EQ(shown(b.start(kAllow)), std::string());
    // A developer names the package.
    b.reader.apps = {app("logos-chat-ui", "", "chat", 8)};
    r = b.start("policy add-rule --kind=allow --subject-package=logos-chat-ui --contract=intents_module\n");
    EQ(shown(r), std::string("allow p:logos-chat-ui > 7\n"));
    assert(r.news.empty());
}

void whatNobodyWroteInTheFile() {
    const auto rule = [](const char* kind, std::vector<const char*> scopes, const char* who) {
        std::vector<Value> all;
        for (const char* s : scopes) all.push_back(Value::map({Entry{Value::text("kind"), Value::text(s)}}));
        return Value::map({Entry{Value::text("kind"), Value::text(kind)}, Entry{Value::text("scopes"), Value::array(std::move(all))},
                           Entry{Value::text("subject"), Value::map({Entry{Value::text("modules"), Value::array({Value::text(who)})}})}});
    };
    const auto kinds = [](const std::vector<Value>& rules) {
        std::string out;
        for (const Value& r : rules) {
            for (const Value& s : r.find("scopes")->items()) out += std::string(s.find("kind")->text_view()) + "+";
            out += " ";
        }
        return out;
    };
    const std::vector<Value> packaged{rule("allow", {"a", "b"}, "x"), rule("deny", {"c"}, "x"), rule("allow", {"start", "permission"}, "x")};
    RulesByHand r = rulesByHand(packaged, packaged, {});
    assert(r.denies.empty() && r.others.empty() && r.takenOut.empty());
    // logosctl may have joined a new scope with a rule of the package.
    const std::vector<Value> held{rule("allow", {"a", "d"}, "x"), rule("deny", {"c", "e", "f"}, "x"), rule("allow", {"start", "permission"}, "x")};
    r = rulesByHand(held, packaged, {logos::sdk::cbor::encode(rule("deny", {"f"}, "x"))});
    EQ(kinds(r.denies), std::string("e+ "));
    EQ(kinds(r.others), std::string("d+ "));
    EQ(kinds(r.takenOut), std::string("b+ "));
    // A start and its permission hold together in one rule only (G207).
    EQ(kinds(apart(packaged)), std::string("a+ b+ c+ start+permission+ "));
}

}  // namespace

int main() {
    aNoteIsSaidOnce();
    anAllowIsForOneApp();
    severalAppsInOneLine();
    aPackageWithoutAKey();
    theNameOfAnAppsContract();
    startAndStop();
    aDenyIsForTheName();
    aDenyKeepsEveryRootThatItHasGiven();
    aRuleThatNoNameSays();
    onlyALineThatNeverAppliedStopsAStart();
    anAppThatNobodySigned();
    whatNobodyWroteInTheFile();
    std::cout << "tst_own_rules: ALL PASSED" << std::endl;
}
