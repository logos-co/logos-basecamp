// How the launcher asks the reader of `own-changes` (launcher/OwnRulesReader.h), with a program of the test's own in its
// place, and the files that launcher and shell read of each other (app/lcn/OwnRulesFiles.h).

#undef NDEBUG
#include "OwnRulesReader.h"
#include "../../app/lcn/OwnRulesFiles.h"
#include "own_rules_standin.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace logos::launcher;
using logos::ownrules::Found;
using logos::ownrules::SeenApp;
using logos::ownrules::State;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;
namespace fs = std::filesystem;

namespace {

#define EQ(got, want)                                                                                     \
    do {                                                                                                  \
        const auto g = (got);                                                                             \
        const auto w = (want);                                                                            \
        if (!(g == w)) {                                                                                  \
            std::cerr << __LINE__ << ": got  " << g << "\n      want " << w << "\n";                      \
            std::abort();                                                                                 \
        }                                                                                                 \
    } while (false)

const std::string kKey(96u, 'a'), kOtherKey(96u, 'b');
std::string root(std::uint8_t b) { return standin::Reader::root(b); }

struct Folder {
    fs::path dir = fs::temp_directory_path() / "bc-own-rules-reader-test";
    standin::Program program;
    std::vector<InstanceState> instances;
    int asked = 0;

    Folder() {
        fs::remove_all(dir);
        fs::create_directories(dir / "known-contracts");
        fs::permissions(dir, fs::perms::owner_all);
        for (const std::uint8_t b : {7, 8, 9}) put("known-contracts/" + root(b) + ".lcnbd", "x");
    }
    ~Folder() { fs::remove_all(dir); }
    void put(const std::string& name, const std::string& text) {
        std::ofstream(dir / name, std::ios::binary) << text;
        fs::permissions(dir / name, fs::perms::owner_read | fs::perms::owner_write);
    }
    void list(const std::vector<SeenApp>& apps) {
        const auto b = logos::ownrules::encodeApps(apps);
        put("known-apps.cbor", std::string(b.begin(), b.end()));
    }
    OwnRulesReader reader() {
        OwnRulesReader r(dir, "reader", "logosctl",
                         {[this](const fs::path& p, const Bytes& b) {
                              put(fs::relative(p, dir).string(), std::string(b.begin(), b.end()));
                              return true;
                          },
                          [](const fs::path&) { return true; }},
                         [this](const ProcessCommand& c) { return c.program == "reader" ? program.read(c) : program.policy(c); });
        r.instances = [this](std::string* why) {
            ++asked;
            *why = "unread";
            return std::optional(instances);
        };
        return r;
    }
};
InstanceState there(const std::string& instance, const std::string& module, const std::string& package, const std::string& version) {
    InstanceState i;
    i.instance = instance;
    i.module = module;
    i.package = package;
    i.version = version;
    return i;
}
const OwnNames kNames{{{"intents", "intents_module", "intents_g2"}, {"shell", "basecamp_shell", "shell"}}, {{"intents_module", root(7)}}};

std::string in(const Value& table, const char* what) { return toJson(*table.find(what)); }
std::string told(const std::vector<KnownApp>& apps) {
    std::string out;
    for (const KnownApp& a : apps) {
        out += a.origin.package + "/" + a.origin.signer.substr(0, 2) + (a.there ? "+" : "-");
        for (const auto& m : a.modules) out += " " + m;
        for (const auto& [name, r] : a.contracts) out += " " + name + "=" + r.substr(0, 2);
        out += "; ";
    }
    return out;
}

void whichAppsThereAre() {
    Folder f;
    std::string why;
    auto r = f.reader();
    EQ(told(*r.apps(kNames, &why)), std::string());
    // Two keys for one version: the one that the shell calls installed. A name of Basecamp's own is no app's.
    f.list({{"a b", "1", kKey, true, {"a_ui"}, {}},
            {"chat", "1", kKey, false, {"chat_ui", "intents_module", "a,b", "a\xc2\x85"}, {{"chat_ui", root(8)}, {"intents_module", root(9)}}},
            {"chat", "1", kOtherKey, true, {"chat_ui"}, {{"chat_ui", root(8)}}},
            {"mail", "3", kKey, true, {"mail_ui"}, {}}});
    f.instances = {there("m-1-1", "chat_ui", "chat", "1"), there("intents_g2", "intents_module", "", "")};
    EQ(told(*r.apps(kNames, &why)), std::string("chat/aa- chat_ui chat_ui=08; chat/bb+ chat_ui chat_ui=08; mail/aa- mail_ui; "));
    // Nor is the name of a contract of Basecamp's that is no module's.
    OwnNames more = kNames;
    more.contracts.emplace("mail_ui", root(6));
    f.list({{"mail", "3", kKey, true, {"mail_ui"}, {{"mail_ui", root(9)}}}});
    EQ(told(*r.apps(more, &why)), std::string("mail/aa- mail_ui; chat/+ chat_ui; "));
    f.list({{"chat", "1", kKey, false, {"chat_ui"}, {{"chat_ui", root(8)}}}, {"chat", "1", kOtherKey, true, {"chat_ui"}, {{"chat_ui", root(8)}}},
            {"mail", "3", kKey, true, {"mail_ui"}, {}}});
    // Another version than the list has: it is there, and nobody says who signed it.
    f.instances = {there("m-1-2", "chat_ui", "chat", "2")};
    EQ(told(*r.apps(kNames, &why)), std::string("chat/aa- chat_ui chat_ui=08; chat/bb- chat_ui chat_ui=08; mail/aa- mail_ui; chat/+ chat_ui; "));
    // Two keys, and the list calls neither or both installed: not known either.
    f.list({{"chat", "1", kKey, false, {"chat_ui"}, {}}, {"chat", "1", kOtherKey, false, {"chat_ui"}, {}}});
    f.instances = {there("m-1-1", "chat_ui", "chat", "1")};
    EQ(told(*r.apps(kNames, &why)), std::string("chat/aa- chat_ui; chat/bb- chat_ui; chat/+ chat_ui; "));
    // One key and two contents under one version: the one that the list calls installed, else the newest.
    for (const bool installed : {true, false}) {
        f.list({{"chat", "1", kKey, installed, {"chat_ui"}, {{"chat_ui", root(8)}}}, {"chat", "1", kKey, false, {"chat_ui"}, {{"chat_ui", root(9)}}}});
        EQ(told(*r.apps(kNames, &why)), installed ? std::string("chat/aa+ chat_ui chat_ui=08; chat/aa- chat_ui chat_ui=09; ")
                                                  : std::string("chat/aa- chat_ui chat_ui=08; chat/aa+ chat_ui chat_ui=09; "));
    }
    f.list({{"chat", "1", kKey, false, {"chat_ui"}, {}}, {"chat", "1", kOtherKey, false, {"chat_ui"}, {}}});
    // An app under the name of a part of Basecamp is none.
    f.instances = {there("m-1-1", "intents_module", "chat", "1")};
    EQ(told(*r.apps(kNames, &why)), std::string("chat/aa- chat_ui; chat/bb- chat_ui; "));
}

void whatTheTableHas() {
    Folder f;
    f.list({{"chat", "1", kKey, false, {"chat_ui"}, {{"chat_ui", root(8)}}},
            {"chat", "2", kKey, true, {"chat_ui", "chat_module"}, {{"chat_ui", root(9)}, {"chat_module", root(10)}}}});
    f.instances = {there("m-1-1", "chat_ui", "chat", "2"), there("intents_g2", "intents_module", "", "")};
    std::string why;
    auto r = f.reader();
    auto own = r.functions();
    // Without the file no program runs.
    assert(own.lines(kNames, {}, &why)->empty() && f.program.calls.empty() && f.asked == 0);
    f.put("own-changes", "# mine\npolicy add-rule --kind=deny --subject-module=chat_ui --action=call --contract=intents_module\n");
    auto lines = own.lines(kNames, {}, &why);
    assert(lines && lines->size() == 1u);
    const Value t = f.program.lastTable;
    EQ(in(t, "instances"), std::string(R"([{"base":"intents","module":"intents_module","present":"intents_g2"},{"base":"shell","module":"basecamp_shell","present":"shell"}])"));
    EQ(in(t, "unlasting"), std::string(R"([{"instance":"m-1-1","module":"chat_ui"}])"));
    EQ(in(t, "modules"), R"([{"module":"chat_ui","package":"chat","signers":[")" + kKey + R"("]},{"module":"chat_module","package":"chat","signers":[")" + kKey + R"("]}])");
    // Basecamp's own first, then an app's, the present version before an earlier one. chat_module's description is not there.
    std::string contracts;
    for (const Value& c : t.find("contracts")->items())
        contracts += std::string(c.find("name")->text_view()) + ":" + std::string(c.find("version")->text_view()) + "=" + std::string(c.find("root")->text_view()).substr(0, 2) + " ";
    EQ(contracts, std::string("intents_module:=07 chat_ui:09090909=09 chat_ui:08080808=08 "));

    const OwnLine& l = lines->front();
    assert(l.number == 2u && !l.taken && l.kind == "deny" && l.commands.size() == 1u && l.faults.empty() && !l.key.empty() && !l.oneVersion);
    // The program names the contract too, but it is Basecamp's own.
    assert(l.names.size() == 1u && l.names[0].at == "subject" && l.names[0].module == "chat_ui");
    // One for a version of an app's contract does not follow.
    f.put("own-changes", "policy add-rule --kind=deny --contract=" + root(8) + " --subject-module=chat_ui\n");
    lines = own.lines(kNames, {}, &why);
    assert(lines && lines->front().oneVersion && lines->front().notes.size() == 1u);

    // A description that the program does not take is left out, and the others stay.
    f.program.unreadable = {root(9)};
    f.program.calls.clear();
    lines = own.lines(kNames, {}, &why);
    assert(lines && lines->size() == 1u);
    EQ(f.program.lastTable.find("contracts")->items().size(), std::size_t(2));
    EQ(f.program.calls.size(), std::size_t(5));   // read, each of the three alone, read
    f.program.calls.clear();
    assert(own.lines(kNames, {}, &why) && f.program.calls.size() == 1u);   // known by now

    // Not known here: the list of apps is named, if that is the reason.
    f.put("own-changes", "policy add-rule --subject-module=gone_ui --action=call --contract=intents_module\n");
    lines = own.lines(kNames, {}, &why);
    EQ(lines->front().faults.front().text, std::string("there is no module gone_ui"));
    f.put("known-apps.cbor", "x");
    lines = own.lines(kNames, {}, &why);
    assert(lines->front().faults.front().text.find("there is no module gone_ui (and the list of the apps that were here is not used: ") == 0u);

    f.program.otherForm = "read";
    assert(!own.lines(kNames, {}, &why) && why.find("another form") != std::string::npos);
}

// The reader takes 256 contracts. A version past them gets no rule, so it is none that the rules cover.
void moreVersionsThanTheReaderTakes() {
    Folder f;
    const auto rootOf = [](std::size_t n) {
        std::string out;
        for (int i = 0; i < 16; ++i) out += {"0123456789abcdef"[n >> 8u], "0123456789abcdef"[(n >> 4u) & 15u], "0123456789abcdef"[n & 15u], 'f'};
        return out;
    };
    std::vector<SeenApp> versions;
    for (std::size_t n = 0; n < 300u; ++n) {
        versions.push_back({"chat", std::to_string(n), kKey, n == 0u, {"chat_ui"}, {{"chat_ui", rootOf(n)}}});
        f.put("known-contracts/" + rootOf(n) + ".lcnbd", "x");
    }
    f.list(versions);
    f.instances = {there("m-1-1", "chat_ui", "chat", "0")};
    std::string why;
    auto r = f.reader();
    const auto apps = r.apps(kNames, &why);
    assert(apps && apps->size() == 300u);
    // One is Basecamp's. Of the app's 255 are left: the installed one, and of the others the newest.
    for (std::size_t n = 0; n < 300u; ++n) assert(((*apps)[n].undescribed == std::set<std::string>{rootOf(n)}) == (n > 0u && n < 46u));
    f.put("own-changes", "policy add-rule --kind=deny --subject-module=chat_ui --action=call --contract=intents_module\n");
    assert(r.functions().lines(kNames, {}, &why));
    EQ(f.program.lastTable.find("contracts")->items().size(), std::size_t(256));
}

void wordsAndRules() {
    Folder f;
    std::string why;
    auto r = f.reader();
    auto own = r.functions();
    const std::vector<std::string> words{"policy", "add-rule", "--kind=deny", "--subject-instance=intents_g2", "--action=call", "--contract=" + root(7)};
    const auto rule = own.gives(words, &why);
    assert(rule && rule->find("kind")->text_view() == "deny");
    const auto written = own.written(kNames, {*rule}, &why);
    assert(written && written->size() == 1u);
    EQ(written->front().text, std::string("policy add-rule --kind=deny --subject-instance=intents_g2 --action=call --contract=intents_module"));
    assert(own.gives(written->front().commands.at(0), &why) == rule);
    assert(!own.gives({"policy", "add-rule", "--refuse=x"}, &why));
    EQ(why, std::string("logosctl does not take it"));
    // Another command, or another file, is never run.
    for (const std::vector<std::string>& other : {std::vector<std::string>{"policy", "set", "@x"}, {"daemon", "stop", "--now"},
                                                  {"policy", "add-rule", "--file", "x"}, {"policy", "add-rule", "--file=x"}, {"policy", "add-rule"}})
        assert(!own.gives(other, &why) && why.find("no rule") != std::string::npos);
    for (const auto& e : fs::directory_iterator(f.dir)) assert(e.path().filename() == "known-contracts");
}

void whatIsAdded() {
    Folder f;
    std::string why;
    auto r = f.reader();
    auto own = r.functions();
    const std::string deny = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=intents_module";
    const std::vector<OwnBlock> add{{{"taken over by Logos Basecamp, now"}, {deny}}};
    assert(own.lines(kNames, {}, &why)->empty());
    auto lines = own.lines(kNames, add, &why);
    assert(lines->size() == 1u && lines->front().taken && !fs::exists(f.dir / "own-changes"));
    bool changed = true;
    assert(r.add(add, &changed, &why) && !changed);
    std::string text = *standin::Program::file((f.dir / "own-changes").string());
    assert(text.rfind("# Your own access rules.", 0) == 0 && text.find("\n# taken over by Logos Basecamp, now\n" + deny + "\n") != std::string::npos);
    // Somebody writes it between the reading and the adding: nothing is lost.
    assert(own.lines(kNames, add, &why)->size() == 2u);
    f.program.beforeAdd = [&f] { f.put("own-changes", "# another\n"); };
    assert(!r.add(add, &changed, &why) && changed);
    EQ(*standin::Program::file((f.dir / "own-changes").string()), std::string("# another\n"));
}

// The line for a whole package, from one that names a module of it.
void theLineForThePackage() {
    const std::string start = "policy add-rule --kind=deny ";
    const auto line = [&start](const std::string& rest, const std::string& package = "logos-chat-ui") {
        const std::string all = logos::ownrules::forThePackage(start + rest, "chat", package);
        assert(all.empty() || all.rfind(start, 0) == 0);
        return all.empty() ? all : all.substr(start.size());
    };
    EQ(line("--subject-module=chat --action=call --contract=intents_module"), "--subject-package=logos-chat-ui --action=call --contract=intents_module");
    EQ(line("--subject-module chat --action call --contract chat"), "--subject-package=logos-chat-ui --action call --contract chat");
    EQ(line("--subject-module=chat --action=call --contract=mail --provider-module=mail"),
       "--subject-package=logos-chat-ui --action=call --contract=mail --provider-module=mail");
    // The line has the package already.
    EQ(line("--subject-module=chat --subject-package=logos-chat-ui"), "--subject-package=logos-chat-ui");
    // Not what the app does, but what others may do with it.
    for (const char* others : {"--contract=x --provider-module=chat", "--subject-module=chat --contract=x --provider-module=chat",
                               "--subject-module=chat --scope=module-execution --action=start --target-module=chat"})
        EQ(line(others), "");
    // Except where it is started or stopped: such a rule can name a package.
    EQ(line("--scope=module-execution --action=start --target-module=chat"), "--scope=module-execution --action=start --target-package=logos-chat-ui");
    EQ(line("--subject-instance logosctl --scope module-execution --action start --target-module chat"),
       "--subject-instance logosctl --scope module-execution --action start --target-package=logos-chat-ui");
    EQ(line("--scope=module-execution --target-package=logos-chat-ui --target-module=chat --action=start"),
       "--scope=module-execution --target-package=logos-chat-ui --action=start");
    EQ(line("--subject-module=mail --scope=module-execution --target-module=chat"), "");   // its own module is another app's
    for (const char* other : {"--scope=module-execution --target-module=chat,mail", "--scope=module-execution --target-module=chat --target-module=mail",
                              "--scope=module-execution --target-module:chat", "--scope=module-execution --module=chat", "--scope=module-execution --module chat",
                              "--scope=module-execution --target-module=chat --module=mail", "--scope=module-execution --target-module=chat --package=mail-app",
                              "--scope=module-execution --target-module=chat --target-package=mail-app", "--scope:module-execution --target-module=chat",
                              "--scope=module-execution --target-module=chat --target-instance=chat-1",
                              "--scope=module-execution --scope=runtime-control --target-module=chat"})
        EQ(line(other), "");
    // Runtime Control can be asked by a package.
    EQ(line("--subject-module=chat --scope=runtime-control --method=stop_module"),
       "--subject-package=logos-chat-ui --scope=runtime-control --method=stop_module");
    for (const char* none : {"--scope=runtime-control --method=stop_module --target-module=chat", "--target-module chat --scope runtime-control",
                             "--subject-module=chat,mail", "--subject-module=mail", "--subject-module=chatter", "--subject-instance=chat",
                             "--subject-module=\"chat\"", "--subject-module=chat --provider-module=chat,mail", "--subject-module"})
        EQ(line(none), "");
    // The reader joins what comes twice, and takes a colon too. One word changed would make such a line another one.
    for (const char* other : {"--subject-module=chat --subject-module=mail --contract=x", "--subject-module=chat --subject-module chat",
                              "--subject-module:chat --contract=x", "--subject-module:chat --provider-module=chat --contract=x",
                              "--subject-module=chat --provider-module:chat --contract=x", "--scope:runtime-control --subject-module=chat",
                              "--subject-module=chat --subject-package=logos-chat-ui,mail-app", "--subject-module=chat --subject-package=mail-app",
                              "--subject-package=logos-chat-ui --subject-package=mail-app --subject-module=chat",
                              // The reader takes a tab for a space, so there is an option behind it.
                              "--contract=x\t--subject-module=mail --subject-module=chat", "--contract=x\t--module=chat --subject-module=chat",
                              "--contract=x\t--subject-instance=chat-1 --subject-module=chat",
                              "--contract=x\t--subject-package=mail-app --subject-module=chat", "--subject-module=chat\t--contract=x",
                              // One instance of the app, and an app of another computer.
                              "--subject-module=chat --subject-instance=chat-1", "--subject-runtime=r --subject-module=chat"})
        EQ(line(other), "");
    EQ(line("--subject-package logos-chat-ui --subject-module chat --contract=x:y"), "--subject-package=logos-chat-ui --contract=x:y");
    // A rule without a line, and a package's name that would be more than a word of it.
    EQ(logos::ownrules::forThePackage("{\"kind\":\"deny\",\"subject\":{\"modules\":[\"chat\"]}}", "chat", "logos-chat-ui"), "");
    for (const char* package : {"", "a b", "a\n", "a\" --kind=allow"}) EQ(line("--subject-module=chat", package), "");
    // Another publisher's package is meant too, unless the side that names the package has the key.
    const std::string whole = "This one says the same of every module of the app, whatever it is called", also = ", and of a package of that name from another publisher too";
    for (const auto& [rest, package, everyPublisher] : std::vector<std::tuple<std::string, std::string, bool>>{
             {"--subject-package=mail", "mail", true},
             {"--subject-package=mail --subject-signer=aa", "mail", false},
             {"--subject-package=my-signer --action=call", "my-signer", true},
             {"--subject-package=mail --provider-signer=aa", "mail", true},
             {"--subject-package=shell --subject-signer=aa --target-package=mail", "mail", true},
             {"--subject-package=shell --target-signer=aa --target-package=mail", "mail", false},
         })
        EQ(logos::ownrules::wordsForThePackage(start + rest, package), whole + (everyPublisher ? also : "") + ":");
}

// The same through the real reader and the real logosctl: what the offered line gives is what the person's line gives, with the
// package in the place of the module, and nothing else changed. In the Nix build both programs are there.
void theLineForThePackageAsLogosdHasIt() {
    const auto given = [](const char* name) { const char* v = std::getenv(name); return std::string(v ? v : ""); };
    const std::string program = given("BASECAMP_TEST_OWN_RULES_READER"), logosctl = given("BASECAMP_TEST_LOGOSCTL"), described = given("BASECAMP_TEST_LCNBD");
    if (program.empty() || logosctl.empty() || described.empty()) {
        std::cout << "[LEFT OUT] the line for the package through the real reader: no reader is given\n";
        return;
    }
#if !defined(_WIN32)
    Folder f;
    std::ifstream in(described, std::ios::binary);
    const std::string description((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto its = logos::ownrules::primaryRoot(std::span(reinterpret_cast<const std::uint8_t*>(description.data()), description.size()));
    assert(its);
    f.put("known-contracts/" + *its + ".lcnbd", description);
    f.instances = {there("chat-1", "chat", "logos-chat-ui", "1"), there("mail-1", "mail", "mail-app", "1")};
    f.list({{"logos-chat-ui", "1", kKey, true, {"chat"}, {}}, {"mail-app", "1", kOtherKey, true, {"mail"}, {}}});
    OwnRulesReader reader(f.dir, program, logosctl,
                          {[&f](const fs::path& p, const Bytes& b) {
                               f.put(fs::relative(p, f.dir).string(), std::string(b.begin(), b.end()));
                               return true;
                           },
                           [](const fs::path&) { return true; }},
                          runPosixProcess);
    reader.instances = [&f](std::string*) { return std::optional(f.instances); };
    const OwnNames names{{{"shell", "basecamp_shell", "shell"}}, {{"lcn_local_store", *its}}};
    const auto rulesOf = [&](const std::vector<std::string>& lines) {
        std::string text, why;
        for (const std::string& l : lines) text += l + "\n";
        f.put("own-changes", text);
        const auto own = reader.functions();
        const auto read = own.lines(names, {}, &why);
        if (!read) std::cerr << why << "\n";
        assert(read && read->size() == lines.size());
        std::vector<Value> rules;
        for (const OwnLine& l : *read) {
            for (const auto& fault : l.faults) std::cerr << l.shown << ": " << fault.text << "\n";
            assert(l.faults.empty() && l.commands.size() == 1u);
            const auto rule = own.gives(l.commands.front(), &why);
            if (!rule) std::cerr << l.shown << ": " << why << "\n";
            assert(rule);
            rules.push_back(*rule);
        }
        return rules;
    };
    const auto partsOf = [](Value& selector) {
        std::map<std::string, Bytes> out;
        for (const Entry& e : selector.entries()) out[std::string(e.key.text_view())] = logos::sdk::cbor::encode(e.value);
        selector = Value::map({});
        return out;
    };
    const Bytes package = logos::sdk::cbor::encode(Value::array({Value::text("logos-chat-ui")}));
    for (const auto& [rest, starts] : std::vector<std::pair<std::string, bool>>{
             {"--subject-module=chat --action=call --contract=lcn_local_store", false},
             {"--subject-module chat --action call --contract lcn_local_store", false},
             {"--subject-module=chat --subject-package=logos-chat-ui --action=call --contract=lcn_local_store", false},
             {"--subject-package logos-chat-ui --action=call --subject-module chat --contract=lcn_local_store", false},
             {"--subject-module=chat --subject-signer=" + kKey + " --action=call --contract=lcn_local_store", false},
             {"--subject-module=chat --scope=runtime-control --method=stop_module", false},
             {"--subject-module=chat --scope=runtime-control --method=stop_module --target-module=mail", false},
             {"--subject-module=chat --scope=module-execution --action=start --target-module=mail", false},
             {"--subject-any --scope=module-execution --action=start --target-module=chat", true},
             {"--subject-instance shell --scope module-execution --action start --target-module chat", true},
             {"--subject-any --scope=module-execution --target-package=logos-chat-ui --target-module=chat --action=start", true},
             {"--subject-module=mail --subject-package=mail-app --scope=module-execution --action=start --target-package=logos-chat-ui --target-module=chat", true},
         }) {
        const std::string line = "policy add-rule --kind=deny " + rest;
        const std::string offered = logos::ownrules::forThePackage(line, "chat", "logos-chat-ui");
        if (starts && rest.rfind("--subject-module=mail", 0) == 0) {
            EQ(offered, "");   // see theLineForThePackage()
            continue;
        }
        std::cout << "  " << line << "\n  " << offered << "\n";
        assert(!offered.empty());
        auto rules = rulesOf({line, offered});
        const auto selectorOf = [starts = starts](Value& rule) { return starts ? rule.find_mut("scopes")->items().at(0).find_mut("targets") : rule.find_mut("subject"); };
        auto had = partsOf(*selectorOf(rules[0])), has = partsOf(*selectorOf(rules[1]));
        assert(had.count("modules") == 1u && has.count("modules") == 0u && has["packages"] == package);
        had.erase("modules");
        had["packages"] = package;
        assert(had == has);
        assert(rules[0] == rules[1]);
    }
    fs::remove(f.dir / "own-changes");
#endif
}

void theFiles() {
    const std::vector<SeenApp> apps{{"chat", "1", kKey, true, {"chat_ui"}, {{"chat_ui", root(8)}}}, {"dev", "2", "", false, {}, {}}};
    assert(logos::ownrules::decodeApps(logos::ownrules::encodeApps(apps)) == apps);
    State s;
    s.at = "now";
    s.lasting.apps["chat"] = {1, 2, 3, 4, 5, 6, 7};
    s.lasting.asBefore = 8;
    s.lasting.refused = 9;
    s.taken = 10;
    s.gone = 11;
    s.backAgain = 12;
    s.denied["chat_ui"] = {root(8), root(9)};
    s.controlled = {{"chat_ui", true}, {"mail", false}};
    s.modules = {{"chat_ui", "", "", "a rule"}, {"mail", "mail-app", kKey, ""}};
    for (const bool follow : {true, false}) {
        s.follow = follow;
        assert(logos::ownrules::decodeState(logos::ownrules::encodeState(s)) == s);
    }
    // Another form, a field more, one less, another kind, and what is no root or key.
    const auto edited = [](const Bytes& b, const std::function<void(Value&)>& by) {
        Value v = *logos::sdk::cbor::decode(b);
        by(v);
        return logos::sdk::cbor::encode(v);
    };
    const std::vector<std::function<void(Value&)>> both{
        [](Value& v) { *v.find_mut("form") = Value::uint(3u); },
        [](Value& v) { v.entries().push_back(Entry{Value::text("more"), Value::uint(1u)}); },
        [](Value& v) { v.entries().pop_back(); },
        [](Value& v) { v = Value::array({}); },
    };
    for (const auto& by : both) {
        assert(!logos::ownrules::decodeApps(edited(logos::ownrules::encodeApps(apps), by)));
        assert(!logos::ownrules::decodeState(edited(logos::ownrules::encodeState(s), by)));
    }
    for (const std::function<void(Value&)>& by : std::vector<std::function<void(Value&)>>{
             [](Value& a) { *a.find_mut("signer") = Value::text("aa"); }, [](Value& a) { *a.find_mut("package") = Value::text(""); },
             [](Value& a) { *a.find_mut("installed") = Value::uint(1u); }, [](Value& a) { *a.find_mut("modules") = Value::array({Value::uint(1u)}); },
             [](Value& a) { *a.find_mut("contracts") = Value::map({Entry{Value::text("chat_ui"), Value::text("08")}}); }})
        assert(!logos::ownrules::decodeApps(edited(logos::ownrules::encodeApps(apps), [&by](Value& v) { by(v.find_mut("apps")->items().front()); })));
    assert(!logos::ownrules::decodeState(edited(logos::ownrules::encodeState(s), [](Value& v) {
        *v.find_mut("denied") = Value::map({Entry{Value::text("chat_ui"), Value::array({Value::text("08")})}});
    })));
    assert(!logos::ownrules::decodeState(edited(logos::ownrules::encodeState(s), [](Value& v) { *v.find_mut("follow") = Value::uint(0u); })));
    for (const Entry& bad : {Entry{Value::text("mail"), Value::uint(1u)}, Entry{Value::text(""), Value::boolean(true)}})
        assert(!logos::ownrules::decodeState(edited(logos::ownrules::encodeState(s), [&bad](Value& v) { *v.find_mut("controlled") = Value::map({bad}); })));

    for (const std::function<void(Value&)>& by : std::vector<std::function<void(Value&)>>{
             [](Value& d) { *d.find_mut("signer") = Value::text("aa"); }, [](Value& d) { *d.find_mut("module") = Value::text(""); },
             [](Value& d) { d.entries().pop_back(); }, [](Value& d) { *d.find_mut("rule") = Value::uint(1u); }})
        assert(!logos::ownrules::decodeState(edited(logos::ownrules::encodeState(s), [&by](Value& v) { by(v.find_mut("modules")->items().front()); })));
    // What another version wrote, which had no such list: it is not read as "no rule names a module". The list of the apps has kept its form.
    const Bytes facts = logos::ownrules::encodeState(s), list = logos::ownrules::encodeApps(apps);
    const auto without = [](Value& v) { std::erase_if(v.entries(), [](const Entry& e) { return e.key.text_view() == "modules"; }); };
    assert(!logos::ownrules::decodeState(edited(facts, without)));
    assert(!logos::ownrules::decodeState(edited(facts, [&without](Value& v) { without(v), *v.find_mut("form") = Value::uint(1u); })));
    assert(!logos::ownrules::decodeState(edited(facts, [](Value& v) { *v.find_mut("form") = Value::uint(1u); })));
    assert(logos::sdk::cbor::decode(list)->find("form")->arg() == 1u);

    Folder f;
    Bytes out;
    std::string why;
    assert(logos::ownrules::readPrivate(f.dir / "none", out, why) == Found::No);
    f.put("one", "abc");
    assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Yes && out == Bytes({'a', 'b', 'c'}));
    f.put("one", std::string(logos::ownrules::kMostBytes, 'x'));
    assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Yes && out.size() == logos::ownrules::kMostBytes);
    f.put("one", std::string(logos::ownrules::kMostBytes + 1u, 'x'));
    assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Unfit && why.find("one") != std::string::npos);
    assert(logos::ownrules::readPrivate(f.dir / "one", out, why, logos::ownrules::kMostListBytes) == Found::Yes);
    fs::create_directories(f.dir / "folder");
    assert(logos::ownrules::readPrivate(f.dir / "folder", out, why) == Found::Unfit);
#if !defined(_WIN32)
    f.put("one", "abc");
    for (const mode_t rights : {0644, 0660, 0604, 0700, 0400}) {
        assert(::chmod((f.dir / "one").c_str(), rights) == 0);
        assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Unfit);
    }
    assert(::chmod((f.dir / "one").c_str(), 0600) == 0);
    fs::create_symlink("one", f.dir / "link");
    assert(logos::ownrules::readPrivate(f.dir / "link", out, why) == Found::Unfit && why.find("is a link") != std::string::npos);
    assert(::mkfifo((f.dir / "pipe").c_str(), 0600) == 0);
    assert(logos::ownrules::readPrivate(f.dir / "pipe", out, why) == Found::Unfit);   // and it does not wait
    // A folder that others can change.
    assert(::chmod(f.dir.c_str(), 0770) == 0);
    assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Unfit);
    assert(::chmod(f.dir.c_str(), 0700) == 0);
    fs::create_directory_symlink(f.dir, f.dir / "itself");
    assert(logos::ownrules::readPrivate(f.dir / "itself" / "one", out, why) == Found::Unfit);
#else
    // Whoever can change the file, or the folder that it is in. One that may only read it does no harm.
    f.put("one", "abc");
    const auto icacls = [](const fs::path& p, const std::wstring& how) {
        assert(::_wsystem((L"icacls \"" + p.wstring() + L"\" " + how + L" >nul").c_str()) == 0);
    };
    for (const fs::path& open : {f.dir / "one", f.dir}) {
        icacls(open, L"/grant *S-1-5-11:(RX)");
        assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Yes);
        icacls(open, L"/grant *S-1-5-11:(M)");
        assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Unfit);
        assert(why.find(open.string() + " is not a ") == 0u && why.find("that this account alone can change (") != std::string::npos);
        icacls(open, L"/remove *S-1-5-11");
        assert(logos::ownrules::readPrivate(f.dir / "one", out, why) == Found::Yes);
    }
#endif

    const auto description = [](const char* place, std::size_t size) {
        return logos::sdk::cbor::encode(Value::map({Entry{Value::text("documents"), Value::array({Value::map({
            Entry{Value::text("place"), Value::text(place)}, Entry{Value::text("root"), Value::bytes(Bytes(size, 8))}})})}}));
    };
    EQ(logos::ownrules::primaryRoot(description("primary", 32u)).value_or("none"), root(8));
    assert(!logos::ownrules::primaryRoot(description("interface", 32u)) && !logos::ownrules::primaryRoot(description("primary", 31u)) &&
           !logos::ownrules::primaryRoot(Bytes{1}));
}

}  // namespace

int main() {
    whichAppsThereAre();
    whatTheTableHas();
    moreVersionsThanTheReaderTakes();
    wordsAndRules();
    whatIsAdded();
    theLineForThePackage();
    theLineForThePackageAsLogosdHasIt();
    theFiles();
    std::cout << "tst_own_rules_reader: ALL PASSED\n";
}
