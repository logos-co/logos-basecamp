// What a start makes of a session that exists: what is decided (launcher/SessionRenewal.h), without a file, and the
// steps on the session's files (launcher/RenewSession.h), with an end after each of them. No logosd runs.

#undef NDEBUG
#include "RenewSession.h"
#include "SessionRenewal.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using namespace logos::launcher;
using logos::builtin::InstanceNames;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

std::array<std::uint8_t, 32> filled(std::uint8_t b) {
    std::array<std::uint8_t, 32> a{};
    a.fill(b);
    return a;
}

// A package: `at` is where it lies, `build` changes the bytes of its built-ins.
struct Package {
    std::string at = "/mnt/one";
    std::uint8_t build = 1;
    std::set<std::string> same = {};        // built-ins whose bytes are those of build 1
    std::set<std::string> without = {};     // built-ins that it does not have
    std::uint8_t catalog = 0x70;

    std::array<std::uint8_t, 32> digest(const std::string& of) const {
        return filled(static_cast<std::uint8_t>(same.count(of) != 0u ? 1u : build));
    }
    DaemonConfigSpec spec() const {
        DaemonConfigSpec s;
        s.runtimeInstanceId = "of-this-start";
        s.moduleHostPath = at + "/libexec/logos-module-host";
        s.qtHostPath = at + "/bin/lcn-qt-host";
        s.qtViewHostPath = at + "/bin/lcn-qt-view-host";
        s.shell.libPath = at + "/lib/libbasecamp_shell.so";
        s.shell.blake3Hash = digest("shell");
        s.shell.configDeclaration = {0xA0};
        for (const char* name : {"intents", "local_store", "https_fetch"}) {
            if (without.count(name) != 0u) continue;
            CompanionModuleSpec m;
            m.instance = name;
            m.module = std::string(name) + "_module";
            m.libPath = at + "/lib/" + name + ".so";
            m.blake3Hash = digest(name);
            m.stateAssignment = name;
            m.autoStart = true;
            m.configDeclaration = {0xA0};
            m.provisioned = [name = std::string(name)](const InstanceNames& n) {
                return Value::map({Entry{Value::text("me"), Value::text(n.present(name))}});
            };
            s.extraModules.push_back(m);
        }
        PackageManagerSpec pm;
        pm.storageName = "local";
        pm.storageInstance = "local_store";
        pm.catalogDigest = filled(catalog);
        s.packageManager = pm;
        return s;
    }
};

// A session, as logosctl and logosd leave it: the configuration, the mark beside it, and the state directories.
struct Session {
    Bytes held;
    std::optional<SessionMark> mark;
    std::vector<StateEntry> states;
    int asked = 0;

    explicit Session(const Package& p, bool marked = true) {
        DaemonConfigSpec spec = p.spec();
        spec.runtimeInstanceId = "of-the-session";
        held = DaemonConfigBuilder::buildCbor(spec);
        if (marked) start(p);
        else run();
    }

    Value config() const { return *logos::sdk::cbor::decode(held); }
    void edit(const std::function<void(Value&)>& by) {
        Value v = config();
        by(v);
        held = logos::sdk::cbor::encode(v);
    }
    StateEntry* state(const std::string& name) {
        for (auto& s : states)
            if (s.assignment == name) return &s;
        return nullptr;
    }
    // logosd: moves what the file says, and every running built-in but https_fetch writes something.
    void run() {
        const Value c = config();
        if (const Value* transfers = c.find("state_transfers")) {
            for (const Value& t : transfers->items()) {
                const std::string from(t.find("from")->text_view()), to(t.find("to")->text_view());
                if (state(to) && state(to)->taken) continue;
                assert(state(from) && state(from)->present);   // "the transfer source has no state directory"
                assert(!state(to) || !state(to)->present);
                state(from)->present = false;
                states.push_back({to, to, true, true});
            }
        }
        for (const Value& m : c.find("modules")->items()) {
            const std::string name(m.find("instance")->text_view());
            if (m.find("state_assignment") && name.find("https") == std::string::npos && !state(name))
                states.push_back({name, name, true, false});
        }
        if (mark) mark->before.reset();
    }
    Renewal plan(const Package& p, const std::string& version = "2", std::set<std::string> fresh = {}) {
        const DaemonConfigSpec spec = p.spec();
        RenewalInput in;
        in.package = &spec;
        in.version = version;
        in.linkRoot = "aa";
        in.packageManagerRoot = "bb";
        in.held = held;
        in.mark = mark;
        in.startFresh = std::move(fresh);
        in.states = [this](std::string*) {
            ++asked;
            return std::optional(states);
        };
        return planRenewal(in);
    }
    // Up to where logosd starts.
    Renewal set(const Package& p, const std::string& version = "2") {
        Renewal r = plan(p, version);
        if (!r.refused.empty()) std::cerr << r.refused << "\n";
        assert(r.refused.empty());
        held = r.mark.held;
        mark = decodeMark(encodeMark(r.mark));   // as it goes through its file
        assert(mark.has_value());
        return r;
    }
    Renewal start(const Package& p, const std::string& version = "2") {
        Renewal r = set(p, version);
        run();
        return r;
    }
    std::string transfers() const {
        std::string out;
        const Value c = config();
        if (const Value* all = c.find("state_transfers"))
            for (const Value& t : all->items())
                out += std::string(t.find("from")->text_view()) + ">" + std::string(t.find("to")->text_view()) + " ";
        return out;
    }
    std::string instances() const {
        std::string out;
        const Value c = config();
        for (const Value& m : c.find("modules")->items()) out += std::string(m.find("instance")->text_view()) + " ";
        return out;
    }
};

#define EQ(a, b)                                                                          \
    do {                                                                                  \
        const auto x = (a);                                                               \
        const decltype(x) y = (b);                                                        \
        if (!(x == y)) std::cerr << __LINE__ << ": " << x << "\n   wanted " << y << "\n"; \
        assert(x == y);                                                                   \
    } while (false)

// The case that everybody had: an AppImage lies at another path each time.
void anotherPath() {
    Session s(Package{});
    const Bytes before = s.held;
    s.asked = 0;
    const Renewal same = s.plan(Package{});
    assert(!same.write && same.renewed.empty() && s.asked == 0);

    const Renewal moved = s.start(Package{.at = "/mnt/two"});
    assert(moved.write && moved.renewed.empty() && !moved.keepReplaced);
    assert(moved.mark.before && moved.mark.before->held == before);
    EQ(s.instances(), std::string("shell intents local_store https_fetch "));
    EQ(s.transfers(), std::string());
    const std::string bytes(s.held.begin(), s.held.end());
    assert(bytes.find("/mnt/two/lib/intents.so") != std::string::npos && bytes.find("/mnt/one") == std::string::npos);
    EQ(std::string(s.config().find("runtime")->find("runtime_instance_id")->text_view()), std::string("of-the-session"));
    // Nothing had to be moved: what is stored was not even looked at.
    assert(s.asked == 0);
}

void threePackagesInARow() {
    Session s(Package{});
    const Renewal two = s.start(Package{.at = "/p2", .build = 2});
    assert((two.renewed == std::vector<std::string>{"shell", "intents", "local_store", "https_fetch"}));
    EQ(s.instances(), std::string("shell_g2 intents_g2 local_store_g2 https_fetch_g2 "));
    // Only what has a state moves: a transfer from one that never ran is refused by logosd.
    EQ(s.transfers(), std::string("intents>intents_g2 local_store>local_store_g2 "));
    // The same package again finds its own file, with transfers that are done, and leaves it.
    assert(!s.plan(Package{.at = "/p2", .build = 2}).write);

    // One that changed only the shell and intents.
    const Renewal three = s.start(Package{.at = "/p3", .build = 3, .same = {}});
    EQ(three.renewed.size(), std::size_t(4));
    EQ(s.instances(), std::string("shell_g3 intents_g3 local_store_g3 https_fetch_g3 "));
    EQ(s.transfers(), std::string("intents_g2>intents_g3 local_store_g2>local_store_g3 "));
    const auto& names = s.mark->names.all();
    const auto intents = std::find_if(names.begin(), names.end(), [](const auto& n) { return n.first == "intents"; });
    assert(intents != names.end() && intents->present == "intents_g3" && intents->former.size() == 2u);
    assert(intents->former[0].instance == "intents" && intents->former[1].instance == "intents_g2");
    // Its own value names it by the present name, and the shell is told of the former ones.
    const std::string bytes(s.held.begin(), s.held.end());
    assert(bytes.find("built_in_instances") != std::string::npos);

    // And back to the first package: a name that was used never returns.
    s.start(Package{});
    EQ(s.instances(), std::string("shell_g4 intents_g4 local_store_g4 https_fetch_g4 "));
}

void onlyWhatChangedIsRenewed() {
    Session s(Package{});
    const Renewal r = s.start(Package{.build = 2, .same = {"local_store", "https_fetch", "intents"}});
    assert((r.renewed == std::vector<std::string>{"shell"}));
    EQ(s.instances(), std::string("shell_g2 intents local_store https_fetch "));
    EQ(s.transfers(), std::string());
}

// 3.1: the update wrote its file, and logosd never came so far.
void anUpdateThatDidNotFinish() {
    const Package two{.at = "/p2", .build = 2}, three{.at = "/p3", .build = 3};
    {
        // Not applied: another package's facts go to the name that waits for the state.
        Session s(Package{});
        const Bytes first = s.held;
        s.set(two);
        const Renewal r = s.set(three);
        EQ(s.transfers(), std::string("intents>intents_g2 local_store>local_store_g2 "));
        // What has no state counts up all the same.
        EQ(s.instances(), std::string("shell_g3 intents_g2 local_store_g2 https_fetch_g3 "));
        // logosd never ran with the second one: the way back leads to the first.
        assert(r.mark.before->held == first && canGoBack(r.mark, s.states));
        s.run();
        assert(s.state("intents_g2")->present && !s.state("intents")->present);
    }
    {
        // Applied, and then the end came: the state is the second one's, and goes on from there.
        Session s(Package{});
        s.set(two);
        auto kept = s.mark->before;
        s.run();
        s.mark->before = kept;
        const Bytes second = s.held;
        const Renewal r = s.set(three);
        EQ(s.transfers(), std::string("intents_g2>intents_g3 local_store_g2>local_store_g3 "));
        assert(r.mark.before->held == second);
        s.run();
    }
}

void whenTheDirectoriesDoNotFit() {
    const Package two{.build = 2}, three{.build = 3};
    {
        Session s(Package{});
        s.set(two);
        const Bytes held = s.held;
        s.state("intents")->present = false;   // neither has it
        const Renewal r = s.plan(three);
        assert(!r.write && s.held == held);
        assert(r.refused.find("intents") != std::string::npos && r.refused.find("--start-fresh intents") != std::string::npos);
        const Renewal fresh = s.plan(three, "2", {"intents"});
        assert(fresh.refused.empty() && fresh.write);
        s.held = fresh.mark.held;
        EQ(s.transfers(), std::string("local_store>local_store_g2 "));
    }
    {
        Session s(Package{});
        s.set(two);
        s.states.push_back({"intents_g2", "", true, false});   // both, and the new one is nobody's
        s.set(three);
        EQ(s.transfers(), std::string("intents>intents_g3 local_store>local_store_g2 "));
        EQ(s.instances(), std::string("shell_g3 intents_g3 local_store_g2 https_fetch_g3 "));
        s.run();
        assert(s.state("intents_g2")->present && !s.state("intents_g2")->taken);
        assert(s.mark->names.present("intents") == "intents_g3");
    }
    Session s(Package{});
    assert(s.plan(two, "2", {"wallet"}).refused.find("wallet") != std::string::npos);
}

// A built-in that one package does not have: its state waits for the next one that has it.
void aBuiltInThatIsMissingForAWhile() {
    Session s(Package{});
    s.start(Package{.build = 2});
    s.start(Package{.build = 3, .without = {"intents"}});
    EQ(s.instances(), std::string("shell_g3 local_store_g3 https_fetch_g3 "));
    assert(s.mark->names.isFormer("intents_g2") && s.mark->names.present("intents") == "intents");
    s.start(Package{.build = 4});
    EQ(s.instances(), std::string("shell_g4 intents_g3 local_store_g4 https_fetch_g4 "));
    EQ(s.transfers(), std::string("intents_g2>intents_g3 local_store_g3>local_store_g4 "));
}

void whatIsThePersonsStays() {
    const auto byHand = [](Value& c) {
        c.entries().push_back(Entry{Value::text("remote"), Value::map({Entry{Value::text("enabled"), Value::boolean(true)}})});
        c.entries().push_back(Entry{Value::text("stop_deadlines"),
                                    Value::array({Value::map({Entry{Value::text("deadline_ms"), Value::uint(7000u)},
                                                              Entry{Value::text("instance"), Value::text("intents")}})})});
        c.find_mut("runtime")->entries().push_back(Entry{Value::text("shutdown_grace_ms"), Value::uint(9000u)});
        c.find_mut("policy")->entries().push_back(Entry{Value::text("recovery"), Value::boolean(true)});
        c.find_mut("orchestration")->entries().push_back(Entry{Value::text("resync_ms"), Value::uint(5u)});
    };
    const auto isThere = [](const Value& c) {
        assert(c.find("remote") && c.find("remote")->find("enabled")->as_bool());
        assert(c.find("runtime")->find("shutdown_grace_ms")->arg() == 9000u);
        assert(c.find("policy")->find("recovery")->as_bool());
        assert(c.find("orchestration")->find("resync_ms")->arg() == 5u);
        return std::string(c.find("stop_deadlines")->items()[0].find("instance")->text_view());
    };
    {
        Session s(Package{});
        s.edit(byHand);
        s.edit([](Value& c) {
            auto& rules = c.find_mut("policy")->find_mut("rules")->items();
            rules.push_back(Value::map({Entry{Value::text("kind"), Value::text("deny")}}));
        });
        const Renewal r = s.start(Package{.build = 2});
        assert(r.keepReplaced);
        EQ(r.rulesByHand, std::size_t(1));
        // Its own setting for a built-in goes on with the built-in.
        EQ(isThere(s.config()), std::string("intents_g2"));
        // The next one finds nothing more to keep a copy of.
        const Renewal next = s.start(Package{.build = 3});
        assert(!next.keepReplaced && next.rulesByHand == 0u);
        EQ(isThere(s.config()), std::string("intents_g3"));
    }
    {
        // Another catalog holds as long as the package does not bring another one itself.
        Session s(Package{});
        const auto digest = [&s] { return s.config().find("package_manager")->find("catalog")->find("digest")->data()[0]; };
        s.edit([](Value& c) {
            *c.find_mut("package_manager")->find_mut("catalog")->find_mut("digest") = Value::bytes(Bytes(32, 0x99));
        });
        s.start(Package{.build = 2});
        assert(digest() == 0x99);
        s.start(Package{.build = 3});
        assert(digest() == 0x99);
        s.start(Package{.build = 4, .catalog = 0x71});
        assert(digest() == 0x71);
    }
}

// A session from before the marks: its package's parts are renewed too, and what no package wrote stays.
void aSessionWithoutAMark() {
    Session s(Package{}, false);
    s.edit([](Value& c) {
        c.entries().push_back(Entry{Value::text("remote"), Value::map({Entry{Value::text("enabled"), Value::boolean(true)}})});
        // That package had a folder for resources; this one has none.
        assert(!c.find("resource_folders"));
        c.entries().push_back(Entry{Value::text("resource_folders"), Value::array({Value::text("x")})});
        *c.find_mut("runtime")->find_mut("module_host_env") = Value::array({});
    });
    const Renewal r = s.start(Package{.build = 2});
    assert(r.keepReplaced && r.mark.before->mark.empty());
    EQ(s.instances(), std::string("shell_g2 intents_g2 local_store_g2 https_fetch_g2 "));
    assert(s.config().find("remote") && !s.config().find("resource_folders"));
    assert(s.config().find("runtime")->find("module_host_env")->items().size() == 2u);
    assert(!s.plan(Package{.build = 2}).write);
}

void whatIsRefused() {
    Session s(Package{});
    s.mark->storedForms = kStoredForms + 1u;
    s.mark->version = "9.1";
    assert(s.plan(Package{.build = 2}, "9.0").refused.find("9.1") != std::string::npos);
    s.mark->storedForms = kStoredForms;
    s.mark->packageManagerRoot = "cc";
    assert(s.plan(Package{}).refused.find("Package Manager") != std::string::npos);
    s.mark->packageManagerRoot = "bb";
    assert(s.plan(Package{}).refused.empty());

    // The name of a built-in, and another module behind it.
    Session other(Package{}, false);
    other.edit([](Value& c) { *c.find_mut("modules")->items()[1].find_mut("module") = Value::text("my_intents"); });
    assert(other.plan(Package{.build = 2}).refused.find("my_intents") != std::string::npos);

    Session broken(Package{});
    broken.held = {0xff};
    assert(!broken.plan(Package{}).refused.empty());

    // What is stored cannot be told: an update stops, a start that moves nothing does not ask.
    RenewalInput in;
    const DaemonConfigSpec two = Package{.build = 2}.spec();
    in.package = &two;
    in.held = s.held;
    in.states = [](std::string* why) {
        *why = "no answer";
        return std::optional<std::vector<StateEntry>>();
    };
    assert(planRenewal(in).refused.find("no answer") != std::string::npos);
}

void theWayBack() {
    Session s(Package{});
    const Bytes first = s.held;
    s.set(Package{.build = 2});
    assert(canGoBack(*s.mark, s.states));
    assert(s.mark->before->held == first);
    const auto older = decodeMark(s.mark->before->mark);
    assert(older && older->held == first && older->names.present("intents") == "intents" && !older->before);
    s.run();
    assert(!canGoBack(*s.mark, s.states));   // nothing kept any more
    // One transfer done is enough: the old configuration names an instance that is retired.
    Session half(Package{});
    half.set(Package{.build = 2});
    half.states.push_back({"local_store_g2", "local_store_g2", true, true});
    assert(half.mark->before && !canGoBack(*half.mark, half.states));
}

void whosePackageItIs() {
    const Package one;
    Session s(one);
    const auto another = [&s](const Package& p, const std::string& version) { return anotherPackages(*s.mark, p.spec(), version); };
    const std::string version = s.mark->version;
    assert(!another(one, version));
    assert(!another({.at = "/mnt/two"}, version));   // an AppImage lies in another place each time
    assert(another(one, version + "x"));
    assert(another({.build = 2}, version));
    assert(another({.build = 2, .same = {"shell", "intents", "local_store"}}, version));
    assert(another({.without = {"https_fetch"}}, version));
    // The names of the session do not make it another package's.
    s.start({.build = 2});
    assert(another(one, version) && !another({.at = "/mnt/two", .build = 2}, version));
}

void theMark() {
    Session s(Package{});
    s.set(Package{.build = 2});
    SessionMark m = *s.mark;
    m.names = InstanceNames({{"intents", "intents_g2", {{"intents", {{filled(9), "p-1-7"}, {filled(8), "p-1-8"}}}}}});
    const auto back = decodeMark(encodeMark(m));
    assert(back && encodeMark(*back) == encodeMark(m));
    const auto& former = back->names.all()[0].former[0];
    assert(former.providers.size() == 2u && former.providers[0].id == "p-1-7" && former.providers[1].contract == filled(8));

    assert(!decodeMark(Bytes{}) && !decodeMark(Bytes{0xa0}) && !decodeMark(Bytes{0x01}));
    Bytes cut = encodeMark(m);
    cut.pop_back();
    assert(!decodeMark(cut));
    // The mark of a later package, in a form that nobody knows yet: enough is read to refuse it by name.
    const auto later = decodeMark(logos::sdk::cbor::encode(
        Value::map({Entry{Value::text("format"), Value::text("logos-basecamp.session-mark.v7")},
                    Entry{Value::text("stored_forms"), Value::uint(7u)}, Entry{Value::text("version"), Value::text("9")}})));
    assert(later && later->storedForms == 7u && later->version == "9");
}

void theListOfStates() {
    const auto all = parseStateList(R"({"command":"state list","deployment":"production","result":{"entries":[
        {"name":"intents","holder":"retired","instance":"intents","present":false,"link":false,"bytes":0,"files":0,"origin":"","moved":"to intents_g2, move"},
        {"name":"intents_g2","holder":"live","instance":"intents_g2","present":true,"link":false,"bytes":12,"files":1,"origin":"from intents (intents), move","moved":""},
        {"name":"a \"b\" \u00e4","holder":"none","instance":"","present":true,"link":false,"bytes":-1.5e3,"files":1,"origin":"","moved":""}]},"status":"ok"})");
    assert(all && all->size() == 3u);
    assert(!(*all)[0].present && !(*all)[0].taken && (*all)[0].instance == "intents");
    assert((*all)[1].present && (*all)[1].taken);
    assert((*all)[2].instance.empty() && (*all)[2].assignment.rfind("a \"b\"", 0) == 0);
    assert(parseStateList(R"({"result":{"entries":[]}})")->empty());
    for (const char* bad : {"", "{", "[]", R"({"result":{}})", R"({"result":{"entries":[{"name":"x"}]}})",
                            R"({"result":{"entries":[]}} x)", R"({"result":{"entries":[],}})"})
        assert(!parseStateList(bad));
    EQ(messageOf(R"({"status":"error","message":"the session is \"held\""})"), std::string("the session is \"held\""));
    EQ(messageOf("logosctl: no such command"), std::string("logosctl: no such command"));
    EQ(messageOf(R"({"status":"error"})"), std::string(R"({"status":"error"})"));
}

// The steps on the files. `logosctl` is this test's own; `end` ends the start before that write or after that command.
namespace fs = std::filesystem;

struct OnDisk {
    struct End {};
    fs::path dir = fs::temp_directory_path() / "bc-renewal-test";
    Package package;
    std::string states = R"({"result":{"entries":[
        {"name":"intents","instance":"intents","present":true,"origin":""},
        {"name":"local_store","instance":"local_store","present":true,"origin":""}]}})";
    std::string refuses;   // what logosctl says to every command
    int step = 0, end = -1;

    OnDisk() {
        fs::remove_all(dir);
        fs::create_directories(dir);
        DaemonConfigSpec spec = package.spec();
        spec.runtimeInstanceId = "of-the-session";
        put("daemon-config.cbor", DaemonConfigBuilder::buildCbor(spec));
        const auto first = renew(package);
        assert(first.refused.empty() && first.said.empty());
        step = 0;
    }
    ~OnDisk() { fs::remove_all(dir); }

    void put(const std::string& name, const Bytes& bytes) {
        std::ofstream(dir / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    Bytes get(const std::string& name) const {
        std::ifstream in(dir / name, std::ios::binary);
        return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    RenewSession session() {
        return RenewSession(dir, "logosctl",
                            {[this](const fs::path& p, const Bytes& b) {
                                 if (step++ == end) throw End{};
                                 put(fs::relative(p, dir).string(), b);
                                 return true;
                             },
                             [](const fs::path& p) { return fs::create_directories(p) || fs::is_directory(p); }},
                            [this](const ProcessCommand& c) {
                                ProcessResult r;
                                r.exitCode = refuses.empty() ? 0 : 1;
                                r.stdErr = refuses;
                                if (!refuses.empty()) return r;
                                if (c.args[3] == "state") {
                                    r.stdOut = states;
                                    return r;
                                }
                                assert(c.args[2] == "daemon" && c.args[4] == "set" && c.finish);
                                fs::copy_file(c.args[5].substr(1), dir / "daemon-config.cbor", fs::copy_options::overwrite_existing);
                                if (step++ == end) throw End{};
                                return r;
                            });
    }
    RenewSession::Outcome renew(const Package& p) {
        const DaemonConfigSpec spec = p.spec();
        RenewalInput in;
        in.package = &spec;
        in.version = "2";
        in.linkRoot = "aa";
        return session().renew(in);
    }
};

void anEndAfterEachStep() {
    const Package two{.at = "/p2", .build = 2};
    Bytes wanted, wantedMark;
    int steps = 0;
    {
        OnDisk d;
        const auto r = d.renew(two);
        assert(r.refused.empty() && r.said.size() == 1u && r.names.present("shell") == "shell_g2");
        wanted = d.get("daemon-config.cbor");
        wantedMark = d.get("basecamp-mark.cbor");
        steps = d.step;
        // It answers, and nothing leads back any more. Said again, it changes nothing.
        d.session().answered();
        assert(!d.session().mark()->before);
        assert(d.renew(two).said.empty() && d.get("daemon-config.cbor") == wanted);
        assert(d.session().goBack("").empty());
    }
    assert(steps == 3);   // the mark beside, the configuration for logosctl, logosctl
    for (int end = 0; end < steps; ++end) {
        OnDisk d;
        d.end = end;
        bool ended = false;
        try {
            d.renew(two);
        } catch (const OnDisk::End&) {
            ended = true;
        }
        assert(ended);
        d.end = -1;
        const bool set = d.get("daemon-config.cbor") == wanted;
        assert(set == (end == 2));
        assert(d.session().mark()->names.present("shell") == (set ? "shell_g2" : "shell"));
        // The same package again: it ends where an undisturbed update ends.
        const auto again = d.renew(two);
        assert(again.refused.empty());
        assert(d.get("daemon-config.cbor") == wanted && d.get("basecamp-mark.cbor") == wantedMark);
        assert(!fs::exists(d.dir / "basecamp-mark-next.cbor") && !fs::exists(d.dir / "basecamp-next.cbor"));
    }
}

void theWayBackOnDisk() {
    const Package two{.build = 2};
    OnDisk d;
    const Bytes held = d.get("daemon-config.cbor"), mark = d.get("basecamp-mark.cbor");
    d.renew(two);
    // An end between the configuration and the mark: the held file decides which mark holds.
    d.step = 0;
    d.end = 1;
    try {
        d.session().goBack("");
        assert(false);
    } catch (const OnDisk::End&) {
    }
    d.end = -1;
    assert(d.get("daemon-config.cbor") == held && d.session().mark()->names.present("shell") == "shell");
    d.renew(two);
    assert(d.session().goBack("").find("former configuration again") != std::string::npos);
    assert(d.get("daemon-config.cbor") == held && d.get("basecamp-mark.cbor") == mark);

    // One transfer is done: the new configuration stays.
    d.renew(two);
    const Bytes renewed = d.get("daemon-config.cbor");
    d.states = R"({"result":{"entries":[{"name":"intents_g2","instance":"intents_g2","present":true,"origin":"from intents"}]}})";
    assert(d.session().goBack("").find("keeps the new") != std::string::npos);
    assert(d.get("daemon-config.cbor") == renewed);

    // The core cannot move a state again before what has it now has run: the person is told what helps.
    const Package three{.build = 3};
    d.states = R"({"result":{"entries":[{"name":"intents_g2","instance":"intents_g2","present":true,"origin":"from intents"},
                                       {"name":"local_store_g2","instance":"local_store_g2","present":true,"origin":"from local_store"}]}})";
    assert(d.renew(three).refused.empty());
    const std::string last = d.session().mark()->before ? "(2) once more" : "";
    assert(d.session().goBack("NOT_READY: the transfer source is hosted and its restart lock is missing").find(last) !=
           std::string::npos);
    assert(!last.empty());
    assert(d.get("daemon-config.cbor") == renewed);
}

void aSessionInUse() {
    OnDisk d;
    const Bytes held = d.get("daemon-config.cbor");
    d.refuses = "another logosd or an offline logosctl command holds this session";
    auto r = d.renew(Package{.build = 2});
    assert(r.busy && !r.refused.empty());
    r = d.renew(Package{.at = "/p2"});   // nothing to ask, but the configuration cannot be set
    assert(r.busy && d.get("daemon-config.cbor") == held && !fs::exists(d.dir / "basecamp-mark-next.cbor"));
    d.refuses = "no such thing";
    r = d.renew(Package{.build = 2});
    assert(!r.busy && r.refused.find("no such thing") != std::string::npos);

    // One start at a time.
    RenewSession one = d.session(), two = d.session();
    assert(one.lock() && one.lock() && !two.lock());
    one.unlock();
    assert(two.lock());

    // A mark that cannot be read is nothing to guess about.
    d.refuses.clear();
    d.put("basecamp-mark.cbor", Bytes{0x01});
    assert(!d.renew(Package{}).refused.empty() && d.get("basecamp-mark.cbor") == Bytes{0x01});
}

}  // namespace

int main() {
    anotherPath();
    threePackagesInARow();
    onlyWhatChangedIsRenewed();
    anUpdateThatDidNotFinish();
    whenTheDirectoriesDoNotFit();
    aBuiltInThatIsMissingForAWhile();
    whatIsThePersonsStays();
    aSessionWithoutAMark();
    whatIsRefused();
    theWayBack();
    whosePackageItIs();
    theMark();
    theListOfStates();
    anEndAfterEachStep();
    theWayBackOnDisk();
    aSessionInUse();
    std::cout << "tst_session_renewal: ALL PASSED\n";
}
