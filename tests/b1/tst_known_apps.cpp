// The apps of this session, as the shell keeps them for the person's own access rules, and which one it does not start
// (app/lcn/KnownApps.h). The Package Manager's folder is made here, in the form of its records.

#undef NDEBUG
#include "lcn/KnownApps.h"
#include "lcn/ReopenApp.h"

#include <logos/sdk/cbor.hpp>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <tuple>
#include <vector>

using namespace logos::ownrules;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;
namespace fs = std::filesystem;
using Held = KnownApps::Held;

namespace {

const std::string kKey(96u, 'a'), kOtherKey(96u, 'b');
std::string root(std::uint8_t b) {
    std::string out;
    for (int i = 0; i < 32; ++i) (out += "0123456789abcdef"[b >> 4u]) += "0123456789abcdef"[b & 15u];
    return out;
}
Entry field(const char* name, Value v) { return Entry{Value::text(name), std::move(v)}; }
Value ofHex(const std::string& hex) {
    Bytes b;
    for (std::size_t i = 0; i < hex.size(); i += 2u) b.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    return Value::bytes(std::move(b));
}
std::int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

struct Session {
    const fs::path dir = fs::temp_directory_path() / "bc-known-apps-test";
    const fs::path pm = dir / "pm";
    std::vector<Value> records;
    std::uint64_t sequence = 0;
    std::vector<std::string> log;
    bool full = false;   // nothing can be written
    int writes = 0;

    Session() {
        fs::remove_all(dir);
        fs::create_directories(dir / "known-contracts");
        fs::permissions(dir, fs::perms::owner_all);
    }
    ~Session() { fs::remove_all(dir); }
    static void put(const fs::path& p, const Bytes& b) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
        fs::permissions(p, fs::perms::owner_read | fs::perms::owner_write);
    }
    static Bytes description(std::uint8_t of) {
        return logos::sdk::cbor::encode(Value::map({field("documents", Value::array({Value::map(
            {field("place", Value::text("primary")), field("root", ofHex(root(of)))})}))}));
    }
    void index() {
        put(pm / "install" / "index", logos::sdk::cbor::encode(Value::map({field("format", Value::uint(1u)), field("records", Value::array(records)),
                                                                        field("sequence", Value::uint(++sequence))})));
    }
    // An app with a view and one module that others can call.
    fs::path install(const std::string& package, const std::string& version, const std::string& module, std::uint8_t of,
                     const std::string& key = kKey, const std::string& local = "data/one.lcnbd", const std::vector<std::string>& more = {}) {
        const std::string rid = std::string(31u, '0') + "0123456789abcdef"[records.size()];
        const fs::path folder = pm / "install" / "r" / rid;
        fs::remove_all(folder);
        put(folder / "a" / "data" / "one.lcnbd", description(of));
        const auto contract = [of] { return field("primary_contract", Value::map({field("schema_root", ofHex(root(of)))})); };
        std::vector<Value> modules{Value::map({field("module", Value::text(module)), contract()}),
                                   Value::map({field("module", Value::text(module + "_view"))})};
        for (const std::string& name : more) modules.push_back(Value::map({field("module", Value::text(name)), contract()}));
        std::vector<Entry> fields{
            field("artifacts", Value::array({Value::map({field("id", Value::text("bd")), field("local_path", Value::text(local))}),
                                             Value::map({field("id", Value::text("lib")), field("local_path", Value::text("lib/x.so"))})})),
            field("identity", Value::map({field("package", Value::text(package)), field("version", Value::text(version))})),
            field("modules", Value::array(std::move(modules))),
        };
        if (!key.empty()) fields.push_back(field("signer", Value::map({field("public_key", ofHex(key))})));
        const Bytes record = logos::sdk::cbor::encode(Value::map(std::move(fields)));
        put(folder / "m" / "record.3", logos::sdk::cbor::encode(Value::map({field("format", Value::uint(1u)), field("generation", Value::uint(3u)),
                                                                         field("record", Value::bytes(record))})));
        put(folder / "m" / "manifest.cbor", {1});
        records.push_back(Value::map({field("generation", Value::uint(3u)), field("package", Value::text(package)), field("rid", Value::text(rid)),
                                      field("version", Value::text(version))}));
        index();
        return folder;
    }
    // The Package Manager keeps one version of an app.
    void update(const std::string& package, const std::string& version, const std::string& module, std::uint8_t of,
                const std::string& key = kKey, const std::vector<std::string>& more = {}) {
        records.clear();
        install(package, version, module, of, key, "data/one.lcnbd", more);
    }
    void rules(const std::map<std::string, std::set<std::string>>& denied, bool follow = true, std::uint32_t unmatched = 0) {
        State s;
        s.at = "today";
        s.denied = denied;
        for (const auto& [name, roots] : denied) s.rules[name] = "the rule for " + name;
        s.follow = follow;
        s.lasting.unmatched = unmatched;
        s.modules = modules;
        put(dir / kMark, {1});
        put(dir / kState, encodeState(s));
    }
    std::vector<ModuleDeny> modules;   // that the rules name, for the next rules()
    KnownApps apps(std::int64_t runSince) {
        return KnownApps(dir, pm, runSince,
                         [this](const fs::path& p, const Bytes& b) {
                             ++writes;
                             if (!full) put(p, b);
                             return !full;
                         },
                         [this](const std::string& line) { log.push_back(line); });
    }
    std::string list() {
        Bytes b;
        std::string why, out;
        assert(readPrivate(dir / kKnownApps, b, why, kMostListBytes) == Found::Yes);
        const auto all = decodeApps(b);
        for (const SeenApp& a : all.value()) {
            out += a.package + " " + a.version + " " + a.signer.substr(0, 1) + (a.installed ? "+" : "-");
            for (const auto& [name, r] : a.contracts) out += " " + name + "=" + r.substr(0, 2);
            out += "; ";
        }
        return out;
    }
};

#define EQ(got, want)                                                                \
    do {                                                                             \
        const auto g = (got);                                                        \
        const auto w = (want);                                                       \
        if (!(g == w)) {                                                             \
            std::cerr << __LINE__ << ": got  " << g << "\n      want " << w << "\n"; \
            std::abort();                                                            \
        }                                                                            \
    } while (false)

void theListOfApps() {
    Session s;
    s.rules({});
    KnownApps apps = s.apps(nowMs());
    apps.look();   // no package was ever installed
    EQ(s.list(), std::string());
    const fs::path chat = s.install("logos-chat-ui", "1.0.0", "chat", 8);
    s.install("mail", "2.0.0", "mail", 9, "");
    apps.look();
    EQ(s.list(), std::string("logos-chat-ui 1.0.0 a+ chat=08; mail 2.0.0 + mail=09; "));
    // Its description stays when the app goes, and so does its entry: that is what an allow is bound to.
    assert(fs::exists(contractFile(s.dir, root(8))) && fs::exists(contractFile(s.dir, root(9))));
    s.records.erase(s.records.begin());
    fs::remove_all(chat);
    s.index();
    apps.look();
    EQ(s.list(), std::string("logos-chat-ui 1.0.0 a- chat=08; mail 2.0.0 + mail=09; "));
    assert(fs::exists(contractFile(s.dir, root(8))));
    // One that came and went while Basecamp ran is seen, and the same app from somebody else is another entry.
    s.records.clear();
    s.install("logos-chat-ui", "1.0.0", "chat", 8, kOtherKey);
    apps.look();
    EQ(s.list(), std::string("logos-chat-ui 1.0.0 a- chat=08; mail 2.0.0 - mail=09; logos-chat-ui 1.0.0 b+ chat=08; "));
    // What comes back is the newest again.
    s.records.clear();
    s.install("logos-chat-ui", "1.0.0", "chat", 8);
    apps.look();
    EQ(s.list(), std::string("mail 2.0.0 - mail=09; logos-chat-ui 1.0.0 b- chat=08; logos-chat-ui 1.0.0 a+ chat=08; "));
    // Nothing changed: nothing is written. Also after a new start.
    const int before = s.writes;
    apps.look();
    s.apps(nowMs()).look();
    EQ(s.writes, before);
    // Nor is it read: the Package Manager's number says whether there is anything new.
    fs::remove_all(s.pm / "install" / "r");
    apps.look();
    assert(s.log.empty());
}

void whatIsNotAsItShouldBe() {
    Session s;
    s.rules({});
    KnownApps apps = s.apps(nowMs());
    // Not written: said once, and tried again at the next look.
    s.full = true;
    const fs::path chat = s.install("logos-chat-ui", "1.0.0", "chat", 8);
    apps.look();
    apps.look();
    assert(s.log.size() == 1u && s.log[0].find("cannot write ") == 0u);
    s.full = false;
    apps.look();
    EQ(s.list(), std::string("logos-chat-ui 1.0.0 a+ chat=08; "));
    // A list that is not ours, or is open to others, is made anew.
    s.log.clear();
    Session::put(s.dir / kKnownApps, {1});
    s.apps(nowMs()).look();
    EQ(s.list(), std::string("logos-chat-ui 1.0.0 a+ chat=08; "));
    assert(s.log.size() == 1u && s.log[0].find("another form") != std::string::npos);
    // A record that is damaged: the former list stays.
    s.log.clear();
    Session::put(chat / "m" / "record.3", {1});
    s.index();
    apps.look();
    assert(s.log.size() == 1u && s.log[0].find("record.3") != std::string::npos);
    EQ(s.list(), std::string("logos-chat-ui 1.0.0 a+ chat=08; "));
    std::string why;
    // The folders are named by the Package Manager. A name that leads out of them is none.
    s.records[0].find_mut("rid")->operator=(Value::text("../../../../../../../../../../../"));
    s.index();
    assert(!readInstalled(s.pm, why) && why.find("index") != std::string::npos);
    // The same for a description.
    s.records.clear();
    s.install("mail", "2.0.0", "mail", 9, kKey, "../a/data/one.lcnbd");
    const auto now = readInstalled(s.pm, why);
    assert(now && now->size() == 1u && now->front().descriptions.empty());
}

// An app of this many modules, each with a contract, all with the longest names. `n` tells one version from another.
SeenApp large(int n, std::size_t modules = kMostModules, std::size_t length = kLongestModule) {
    SeenApp a{"p" + std::to_string(n), "1", kKey, false, {}, {}};
    for (std::size_t m = 0; m < modules; ++m) {
        std::string name = std::to_string(m);
        name.insert(0, length - name.size(), 'm');
        a.modules.push_back(name);
        a.contracts[name] = root(static_cast<std::uint8_t>(m));
    }
    a.contracts.begin()->second = std::string(60u, '0') + std::to_string(1000 + n);
    return a;
}

void theBoundOfTheList() {
    std::vector<SeenApp> known;
    for (int i = 0; i < 120; ++i) known.push_back(large(i));
    known[0].installed = true;
    Installed first, second;
    first.app = known[0];
    second.app = large(1);
    second.app.installed = true;
    // The oldest that is gone goes first. What is there stays, the newer ones, and one that a rule names.
    const auto all = withInstalled(known, {first, second}, {known[2].contracts.begin()->second});
    const Bytes bytes = encodeApps(all);
    assert(bytes.size() <= kMostListBytes && bytes.size() > kMostListBytes * 9u / 10u);
    assert(all.front() == first.app && all[1].package == "p2" && all[2].package != "p3" && all[all.size() - 2u].package == "p119" && all.back() == second.app);
    // What is written can be read, up to the last byte.
    assert(decodeApps(bytes) == all);

    // One app cannot fill the list, whatever its record says, nor push another out.
    assert(large(1).fitsTheList() && !large(1, kMostModules + 1u).fitsTheList() && !large(1, 1u, kLongestModule + 1u).fitsTheList());
    second.app = large(1, 40'000u);
    const auto without = withInstalled({known[0], known[2]}, {first, second});
    assert(without.size() == 2u && without[0] == first.app && without[1] == known[2]);

    // The records have one app twice, and the list did not have it.
    assert(withInstalled({}, {first, first}) == std::vector<SeenApp>{first.app});
}

// A package with a record that no list can hold: the list and the start stay as they are.
void anAppThatIsTooLarge() {
    Session s;
    s.install("logos-chat-ui", "1.0.0", "chat", 8);
    std::vector<std::string> many;
    for (int m = 0; m < 40'000; ++m) many.push_back("a_module_with_a_name_as_long_as_the_package_manager_takes_" + std::to_string(10'000 + m));
    s.rules({});
    const std::int64_t start = nowMs() + 60'000;
    s.apps(start).look();
    const std::string before = s.list();
    s.install("large", "1.0.0", "large", 9, kKey, "data/one.lcnbd", many);
    KnownApps apps = s.apps(start);
    apps.look();
    EQ(s.list(), before);
    assert(s.log.size() == 1u && s.log[0].find("so many modules") != std::string::npos && s.log[0].find(": large.") != std::string::npos);
    assert(apps.held("large", "1.0.0", "large").held == Held::No);
    // Nor does another look read it all again.
    fs::remove_all(s.pm / "install" / "r");
    apps.look();
    assert(s.log.size() == 1u);
    s.records.clear();
    s.install("logos-chat-ui", "1.0.0", "chat", 8);
    s.install("large", "1.0.0", "large", 9, kKey, "data/one.lcnbd", many);
    // A rule with a contract that no app of the list has can be for this one. Not for one that the list has.
    s.rules({}, false, 1u);
    assert(s.apps(start).held("large", "1.0.0", "large").held == Held::Unlisted && s.apps(start).held("", "", many[0]).held == Held::Unlisted);
    assert(s.apps(start).held("logos-chat-ui", "1.0.0", "chat").held == Held::No);
    // One that was matched is not.
    s.rules({{"chat", {root(8)}}}, false);
    assert(s.apps(start).held("large", "1.0.0", "large").held == Held::No);
    // Its own contract is looked at in the record itself, so the size hides nothing.
    s.rules({{"large", {root(7)}}}, false);
    assert(s.apps(start).held("large", "1.0.0", "large").held == Held::Version);
}

void whichAppIsHeld() {
    Session s;
    s.install("logos-chat-ui", "1.0.0", "chat", 8);
    const std::int64_t start = nowMs() + 60'000;   // what is there now was there before this run
    // No rule about an app's contract: nothing is asked of the disk.
    s.rules({});
    KnownApps none = s.apps(start);
    assert(none.held("logos-chat-ui", "1.0.0", "chat").held == Held::No && s.writes == 0);
    // The version that the rules were made with, and an app that no rule is about.
    s.rules({{"chat", {root(8)}}});
    s.install("mail", "2.0.0", "mail", 9);
    KnownApps apps = s.apps(start);
    assert(apps.held("logos-chat-ui", "1.0.0", "chat").held == Held::No && apps.held("mail", "2.0.0", "mail").held == Held::No);
    assert(apps.held("", "", "logosd_thing").held == Held::No);
    // An update of the app in this run. The former version is still there and is not held.
    const fs::path next = s.install("logos-chat-ui", "2.0.0", "chat", 10);
    const auto later = [&next](std::int64_t ms) {
        fs::last_write_time(next / "m" / "manifest.cbor", fs::file_time_type::clock::now() + std::chrono::milliseconds(ms));
    };
    later(120'000);
    assert(s.apps(start).held("logos-chat-ui", "2.0.0", "chat").held == Held::Rule);
    assert(s.apps(start).held("logos-chat-ui", "1.0.0", "chat").held == Held::No);
    // Each app is asked for by what it is, or by its module where that is all there is.
    assert(s.apps(start).held("", "", "chat").held == Held::Rule && s.apps(start).held("", "", "chat_view").held == Held::Rule);
    // Its new version was there at the start already, and the launcher could not read it: another start does not help.
    later(-120'000);
    assert(s.apps(start).held("logos-chat-ui", "2.0.0", "chat").held == Held::Contract);
    // A rule for a contract whose former version nobody knows any more holds it too.
    s.rules({{"chat", {}}});
    assert(s.apps(start).held("logos-chat-ui", "1.0.0", "chat").held == Held::Contract);

    // Rules that no start makes anew: another start helps neither the version of this run nor one from before.
    s.rules({{"chat", {root(8)}}}, false);
    for (const std::int64_t when : {120'000, -120'000}) {
        later(when);
        assert(s.apps(start).held("logos-chat-ui", "2.0.0", "chat").held == Held::Version);
        assert(s.apps(start).held("logos-chat-ui", "1.0.0", "chat").held == Held::No);
    }

    // By its module: the answer has the app's name.
    assert(s.apps(start).held("", "", "chat").package == "logos-chat-ui");

    // Nobody can say what the rules are for: only what came in this run waits.
    fs::remove(s.dir / kState);
    s.log.clear();
    later(120'000);
    KnownApps blind = s.apps(start);
    assert(s.log.size() == 1u && s.log[0].find("is not there") != std::string::npos && !blind.facts());
    assert(blind.held("logos-chat-ui", "2.0.0", "chat").held == Held::Facts && blind.held("mail", "2.0.0", "mail").held == Held::No);
    // Written down and not to be read, as another package writes it: no app opens, whenever it came. Each part of Basecamp does.
    Session::put(s.dir / kState, {1});
    KnownApps other = s.apps(start);
    assert(!blind.factsAreUnfit() && other.factsAreUnfit() && !other.facts());
    for (const char* version : {"1.0.0", "2.0.0"}) assert(other.held("logos-chat-ui", version, "chat").held == Held::Facts);
    assert(other.held("mail", "2.0.0", "mail").held == Held::Facts && other.held("", "", "mail").held == Held::Facts);
    assert(other.held("", "", "storage_module").held == Held::No);
    assert(s.log.back().find("No app opens before the next start") != std::string::npos);
    // The Package Manager's records cannot be read: an app that was not seen before waits, one that was does not.
    s.records.erase(s.records.begin() + 2);
    s.index();
    s.rules({{"chat", {root(8)}}});
    KnownApps seen = s.apps(start), late = s.apps(start);
    assert(seen.held("logos-chat-ui", "1.0.0", "chat").held == Held::No && seen.held("", "", "chat").held == Held::No);
    Session::put(s.pm / "install" / "index", {1});
    assert(seen.held("logos-chat-ui", "1.0.0", "chat").held == Held::No && seen.held("chess", "1.0.0", "chess").held == Held::Facts);
    assert(late.held("logos-chat-ui", "1.0.0", "chat").held == Held::List);   // a rule is for a contract of that name
    // The shell asks by the module. A rule's contract has the name of the module that provides it, so that is enough, and what
    // was seen before says nothing of now.
    for (KnownApps* k : {&seen, &late}) assert(k->held("", "", "chat").held == Held::List && k->held("", "", "mail").held == Held::No);
    assert(seen.held("", "", "chat").package == "logos-chat-ui" && late.held("", "", "chat").package == "chat");
    assert(seen.held("", "", "storage_module").held == Held::No);   // a part of Basecamp's has no package
    // Without the launcher's facts as well, nobody can tell an app of this run from any other.
    fs::remove(s.dir / kState);
    KnownApps neither = s.apps(start);
    assert(neither.held("", "", "chat").held == Held::Facts && neither.held("", "", "mail").held == Held::Facts);
    assert(neither.held("", "", "mail").package == "mail");

    // A session that Basecamp's launcher does not keep: nothing is held, and nothing is written into it.
    Session unkept;
    unkept.install("chess", "1.0.0", "chess", 11);
    KnownApps foreign = unkept.apps(0);
    foreign.look();
    assert(!foreign.isKept() && foreign.held("chess", "1.0.0", "chess").held == Held::No && unkept.writes == 0 && unkept.log.empty());
}

// The name of a contract is in the app's own record. A version that gives another one does not slip past the rule.
void anAppWithAnotherNameForIt() {
    const std::string app = "logos-chat-ui";
    const std::map<std::string, std::set<std::string>> forChat{{"chat", {root(8)}}};
    for (const bool follow : {true, false}) {
        Session s;
        std::int64_t runSince = 0;   // the version came in this run, or was there at its start
        const auto held = [&](const std::string& package = "logos-chat-ui", const std::string& module = "chat2") {
            return s.apps(runSince).held(package, package.empty() ? "" : "2.0.0", module);
        };
        s.rules(forChat, follow);
        s.install(app, "1.0.0", "chat", 8);
        assert(s.apps(runSince).held(app, "1.0.0", "chat").held == Held::No);
        s.update(app, "2.0.0", "chat2", 9);
        for (const std::int64_t since : {std::int64_t(0), nowMs() + 60'000}) {
            runSince = since;
            const auto a = held();
            assert(a.held == Held::Renamed && a.package == app && !a.module && a.name == "chat" && a.rule == "the rule for chat" && a.lasting.empty());
            assert(a.names == std::vector<std::string>{"chat2"});
            for (const char* module : {"chat2", "chat2_view"}) assert(held("", module).held == Held::Renamed);
        }
        EQ(s.list(), "logos-chat-ui 1.0.0 a- chat=08; logos-chat-ui 2.0.0 a+ chat2=09; ");
        // A rule beside it for the new name does not say what became of the former one.
        s.rules({{"chat", {root(8)}}, {"chat2", {root(9)}}}, follow);
        assert(held().held == Held::Renamed);
        // The person changes the line, or takes it out.
        s.rules({{"chat2", {root(9)}}}, follow);
        assert(held().held == Held::No);
        s.rules({}, follow);
        assert(held().held == Held::No);
        s.rules(forChat, follow);

        // A module of the former name that provides nothing says nothing. A contract of that name does, and beside it an app
        // can have as many others as it likes.
        s.rules({{"chat2_view", {root(8)}}}, follow);
        s.update(app, "1.5.0", "chat2_view", 8);
        assert(s.apps(runSince).held(app, "1.5.0", "chat2_view").held == Held::No);
        s.update(app, "2.0.0", "chat2", 9);
        assert(held().held == Held::Renamed);
        s.rules(forChat, follow);
        s.update(app, "2.0.0", "chat", 8, kKey, {"chat2"});
        assert(held().held == Held::No);

        // The same package from another publisher is another app.
        s.update(app, "2.0.0", "chat2", 9, kOtherKey);
        assert(held().held == Held::No);
        s.update(app, "2.0.0", "chat2", 9);
        assert(held().held == Held::Renamed);
        // Nobody knows the former version any more: the launcher says at each start that the rule has no app.
        fs::remove(s.dir / kKnownApps);
        s.rules(follow ? forChat : std::map<std::string, std::set<std::string>>{}, follow, follow ? 0u : 1u);
        assert(held().held == Held::No);
    }
}

// logosd says late when it started. Until then every version counts as one that came in this run.
void aRunWhoseStartIsKnownLate() {
    const std::string app = "logos-chat-ui";
    Session s;
    s.rules({{"chat", {root(8)}}}, true);
    s.install(app, "1.0.0", "chat", 9);
    KnownApps apps = s.apps(0);
    assert(apps.held(app, "1.0.0", "chat").held == Held::Rule);
    apps.setRunSince(nowMs() + 60'000);
    assert(apps.held(app, "1.0.0", "chat").held == Held::Contract);
    // Without the facts of the start only what was there at the start opens.
    fs::remove(s.dir / kState);
    KnownApps without = s.apps(0);
    assert(without.held(app, "1.0.0", "chat").held == Held::Facts);
    without.setRunSince(nowMs() + 60'000);
    assert(without.held(app, "1.0.0", "chat").held == Held::No);
}

// A package that comes again under the same version text, with other names: the former names stay in the list.
void theSameVersionWithOtherNames() {
    const std::string app = "logos-chat-ui", line = "policy add-rule --kind=deny --subject-module=chat --action=call --contract=intents_module";
    for (const bool follow : {true, false})
        for (const bool byModule : {false, true})
            for (const bool goneBetween : {false, true}) {
                Session s;
                const auto held = [&s, &app] { return s.apps(0).held(app, "1.0.0", "chat2"); };
                if (byModule) s.modules = {{"chat", "", "", line}};
                s.rules(byModule ? std::map<std::string, std::set<std::string>>{} : std::map<std::string, std::set<std::string>>{{"chat", {root(8)}}}, follow);
                s.install(app, "1.0.0", "chat", 8);
                s.apps(0).look();
                if (goneBetween) {
                    s.records.clear();
                    s.index();
                    s.apps(0).look();
                    EQ(s.list(), "logos-chat-ui 1.0.0 a- chat=08; ");
                }
                s.update(app, "1.0.0", "chat2", 9);
                for (int looks = 0; looks < 2; ++looks) assert(held().held == Held::Renamed && held().name == "chat");
                EQ(s.list(), "logos-chat-ui 1.0.0 a- chat=08; logos-chat-ui 1.0.0 a+ chat2=09; ");
                // The former one again: its entry is the installed one, and comes last.
                s.update(app, "1.0.0", "chat", 8);
                assert(s.apps(0).held(app, "1.0.0", "chat").held == Held::No);
                EQ(s.list(), "logos-chat-ui 1.0.0 a- chat2=09; logos-chat-ui 1.0.0 a+ chat=08; ");
            }
}

// The very contract under another name. A rule has its root, so it goes on, and the person has nothing to change.
void aContractWithAnotherNameAlone() {
    const std::string app = "logos-chat-ui";
    for (const bool follow : {true, false}) {
        Session s;
        const auto held = [&s, &app] { return s.apps(0).held(app, "2.0.0", "chat2").held; };
        s.rules({{"chat", {root(8)}}}, follow);
        s.install(app, "1.0.0", "chat", 8);
        s.apps(0).look();
        s.update(app, "2.0.0", "chat2", 8);
        assert(held() == Held::No);
        // One of the rules for that name has the root, or none has it.
        s.rules({{"chat", {root(7), root(8)}}}, follow);
        assert(held() == Held::No);
        s.rules({{"chat", {root(7)}}}, follow);
        assert(held() == Held::Renamed);
    }
}

// The same where the rule names a module, also one without a contract.
// A version that keeps the name of a rule and brings another one beside it: it opens, and each window's log says it once.
void aVersionThatBringsMore() {
    const std::string app = "logos-chat-ui", line = "policy add-rule --kind=deny --subject-module=chat --action=call";
    const auto said = [](Session& s) {
        std::string out;
        for (const std::string& l : s.log) out += (out.empty() ? "" : "|") + l;
        s.log.clear();
        return out;
    };
    const auto opens = [&](Session& s, const std::string& version) { return s.apps(0).held(app, version, "chat").held == Held::No; };
    const std::string byModule = "logos-chat-ui 2.0.0 has something new, the module chat2. One of your rules is for its module chat and for no other: ";
    const std::string byContract = "logos-chat-ui 2.0.0 has something new, the contract chat2. One of your rules is for its contract chat and for no other: ";
    Session s;
    s.modules = {{"chat", "", "", line}};
    s.rules({});
    s.install(app, "1.0.0", "chat", 8);
    assert(opens(s, "1.0.0"));
    s.update(app, "1.1.0", "chat", 9);
    assert(opens(s, "1.1.0"));
    EQ(said(s), "");   // nothing new in it
    assert(s.apps(0).look().now.empty());
    {
        // The window's notice has it once, and the page as long as it is so: also after an answer about a start came first.
        KnownApps shell = s.apps(0);
        assert(shell.look().now.empty());
        s.update(app, "2.0.0", "chat", 9, kKey, {"chat2"});
        assert(shell.held(app, "2.0.0", "chat").held == Held::No);
        const auto first = shell.look(), later = shell.look();
        assert(first.now == std::vector<std::string>{app} && first.news == first.now && later.now == first.now && later.news.empty());
    }
    const std::string whole = byModule + line + "\nThis one says the same of every module of the app, whatever it is called, and of a package of that name "
                              "from another publisher too: policy add-rule --kind=deny --subject-package=logos-chat-ui --action=call";
    EQ(said(s), whole);
    assert(opens(s, "2.0.0"));
    EQ(said(s), whole);   // the next window, whose log is a new one
    for (const bool stays : {true, false}) {   // over a restart, and not with the line for the package, which names no module
        if (!stays) s.modules.clear();
        s.rules({});
        const auto after = s.apps(0).look();
        assert(after.now == (stays ? std::vector<std::string>{app} : std::vector<std::string>{}) && after.news.empty());
        EQ(said(s), stays ? whole : "");
    }
    // Who gives a rule for the new one too has done what there is to do. One for that name in another app is none.
    for (const bool same : {true, false}) {
        s.modules = {{"chat", "", "", line}, {"chat2", same ? "" : "mail-app", "", line + "2"}};
        s.rules({});
        assert(s.apps(0).look().now.empty() == same);
        EQ(said(s), same ? "" : whole);
    }
    s.modules = {{"chat", "", "", line}};
    s.rules({});
    s.update(app, "1.1.0", "chat", 9);
    assert(s.apps(0).look().now.empty());
    s.update(app, "2.0.0", "chat", 9, kKey, {"chat2"});
    assert(opens(s, "2.0.0"));
    EQ(said(s), whole);
    // By a contract, and a rule that is about what others do with the app.
    fs::remove(s.dir / kKnownApps);
    s.modules.clear();
    s.rules({{"chat", {root(9)}}});
    for (const auto& [version, more] : std::vector<std::pair<std::string, std::vector<std::string>>>{{"1.0.0", {}}, {"2.0.0", {"chat2"}}}) {
        s.update(app, version, "chat", 9, kKey, more);
        assert(opens(s, version));
    }
    EQ(said(s), byContract + "the rule for chat\n" + kForTheNamedOne);
    s.rules({{"chat", {root(9)}}, {"chat2", {root(10)}}});
    assert(s.apps(0).look().now.empty());
    EQ(said(s), "");
    // Another publisher's app of that package, a rule for another app, and no rule: nothing to say.
    for (const int which : {0, 1, 2}) {
        fs::remove(s.dir / kKnownApps);
        s.modules = which == 1 ? std::vector<ModuleDeny>{{"chat", "mail-app", "", line}} : std::vector<ModuleDeny>{{"chat", "", "", line}};
        if (which == 2) s.modules.clear();
        s.rules({});
        s.update(app, "1.0.0", "chat", 9);
        s.apps(0).look();
        s.update(app, "2.0.0", "chat", 9, which == 0 ? kOtherKey : kKey, {"chat2"});
        s.apps(0).look();
        EQ(said(s), "");
    }
    // What the app calls its modules is its own choice.
    fs::remove(s.dir / kKnownApps);
    s.modules = {{"chat", "", "", ""}};
    s.rules({});
    s.update(app, "1.0.0", "chat", 9);
    s.apps(0).look();
    std::vector<std::string> many{"a\nown rules: b"};
    for (int i = 0; i < 9; ++i) many.push_back("m" + std::to_string(i));
    s.update(app, "2.0.0", "chat", 9, kKey, many);
    s.apps(0).look();
    const std::string got = said(s);
    assert(got.find("a?own rules: b, m0") != std::string::npos && got.find(" and 2 more. One of") != std::string::npos);
    assert(std::count(got.begin(), got.end(), '\n') == 1);
}

void anAppWithAnotherNameForAModule() {
    const std::string app = "logos-chat-ui", line = "policy add-rule --kind=deny --subject-module=chat --action=call --contract=intents_module";
    for (const bool follow : {true, false}) {
        Session s;
        std::int64_t runSince = 0;
        const auto held = [&](const std::string& package = "logos-chat-ui", const std::string& module = "chat2") {
            return s.apps(runSince).held(package, package.empty() ? "" : "2.0.0", module);
        };
        const auto rules = [&](std::vector<ModuleDeny> named) {
            s.modules = std::move(named);
            s.rules({}, follow);
        };
        rules({{"chat", "", "", line}});
        s.install(app, "1.0.0", "chat", 8);
        assert(s.apps(runSince).held(app, "1.0.0", "chat").held == Held::No);
        s.update(app, "2.0.0", "chat2", 9);
        for (const std::int64_t since : {std::int64_t(0), nowMs() + 60'000}) {
            runSince = since;
            const auto a = held();
            assert(a.held == Held::Renamed && a.module && a.package == app && a.name == "chat" && a.rule == line);
            assert(a.names == (std::vector<std::string>{"chat2", "chat2_view"}));
            EQ(a.lasting, "policy add-rule --kind=deny --subject-package=logos-chat-ui --action=call --contract=intents_module");
            for (const char* module : {"chat2", "chat2_view"}) assert(held("", module).held == Held::Renamed);
        }
        // What the rule asks for beside the name: it is not for an app that it never held for.
        for (const auto& [package, signer, is] : std::vector<std::tuple<std::string, std::string, Held>>{
                 {app, "", Held::Renamed}, {"mail", "", Held::No}, {"", kKey, Held::Renamed}, {"", kOtherKey, Held::No}, {app, kOtherKey, Held::No}}) {
            rules({{"chat", package, signer, line}});
            assert(held().held == is);
        }
        // Too long for the facts: the name is there all the same.
        rules({{"chat", "", "", ""}});
        assert(held().held == Held::Renamed && held().rule.empty() && held().lasting.empty());
        // The view has no contract.
        rules({{"chat_view", "", "", line}});
        assert(held().held == Held::Renamed && held().name == "chat_view");
        // The person changes the line, or takes it out.
        rules({{"chat2", "", "", line}});
        assert(held().held == Held::No);
        rules({});
        assert(held().held == Held::No);
        rules({{"chat", "", "", line}});

        // A version that has the former name and one more. The rule is for that name and no other.
        s.update(app, "2.0.0", "chat", 8, kKey, {"chat2"});
        assert(held().held == Held::No);
        // Another publisher's app of that package. Where the key is not known, it can be the same one.
        s.update(app, "2.0.0", "chat2", 9, kOtherKey);
        assert(held().held == Held::No);
        // Both are lost: the contract comes first, since the line for the package does not cure that one.
        s.update(app, "2.0.0", "chat2", 9);
        s.modules = {{"chat", "", "", line}};
        s.rules({{"chat", {root(8)}}}, follow);
        assert(held().held == Held::Renamed && !held().module);
        rules({{"chat", "", "", line}});
        assert(held().module);
        fs::remove(s.dir / kKnownApps);   // the limit, as for a contract
        assert(held().held == Held::No);
    }
    // The version that the rule is for stays in the list, however full that is.
    std::vector<SeenApp> known;
    for (int i = 0; i < 120; ++i) known.push_back(large(i));
    known[2].modules.back() = "chat";
    const auto has = [&known](const std::vector<SeenApp>& all) { return std::find(all.begin(), all.end(), known[2]) != all.end(); };
    assert(!has(withInstalled(known, {})) && has(withInstalled(known, {}, {}, {{"chat", "", "", ""}})));
}

// What a window that ends leaves for the next one (ReopenApp.h).
void theAppThatIsOpenedAgain() {
    using logos::lcn::kReopenFile;
    using logos::lcn::kReopenWithinMs;
    using logos::lcn::leaveToReopen;
    using logos::lcn::takeToReopen;
    Session s;
    const fs::path file = s.dir / kReopenFile;
    const auto write = [](const fs::path& p, const Bytes& b) { return Session::put(p, b), true; };
    const std::int64_t now = 1'000'000'000;
    assert(!takeToReopen(s.dir, now));
    // Once.
    assert(leaveToReopen(s.dir, "logos-chat-ui", now, write) && fs::exists(file));
    EQ(takeToReopen(s.dir, now + kReopenWithinMs).value(), "logos-chat-ui");
    assert(!fs::exists(file) && !takeToReopen(s.dir, now));
    // Too late, or of a clock that was set back since: gone all the same.
    for (const std::int64_t later : {now + kReopenWithinMs + 1, now - 1, std::int64_t(0)}) {
        assert(leaveToReopen(s.dir, "logos-chat-ui", now, write));
        assert(!takeToReopen(s.dir, later) && !fs::exists(file));
    }
    // Something else under that name.
    const auto map = [](Value app, Value at) { return logos::sdk::cbor::encode(Value::map({field("app", std::move(app)), field("at_ms", std::move(at))})); };
    for (const Bytes& other : {Bytes{}, Bytes{1, 2, 3}, logos::sdk::cbor::encode(Value::text("logos-chat-ui")), map(Value::uint(1u), Value::uint(1u)),
                               map(Value::text(""), Value::uint(1u)), map(Value::text("a"), Value::text("1")), Bytes(5000u, 0x61)}) {
        Session::put(file, other);
        assert(!takeToReopen(s.dir, 1) && !fs::exists(file));
    }
#if !defined(_WIN32)
    // A link: what it leads to stays.
    Session::put(s.dir / "behind", map(Value::text("logos-chat-ui"), Value::uint(1u)));
    fs::create_symlink(s.dir / "behind", file);
    assert(!takeToReopen(s.dir, 1) && fs::exists(s.dir / "behind") && !fs::is_symlink(file));
#endif
    assert(!leaveToReopen(s.dir, "", now, write) && !leaveToReopen({}, "a", now, write));
    assert(!leaveToReopen(s.dir, "a", now, [](const fs::path&, const Bytes&) { return false; }));
}

}  // namespace

int main() {
    theListOfApps();
    whatIsNotAsItShouldBe();
    theBoundOfTheList();
    anAppThatIsTooLarge();
    whichAppIsHeld();
    anAppWithAnotherNameForIt();
    aRunWhoseStartIsKnownLate();
    theSameVersionWithOtherNames();
    aContractWithAnotherNameAlone();
    anAppWithAnotherNameForAModule();
    aVersionThatBringsMore();
    theAppThatIsOpenedAgain();
    std::cout << "tst_known_apps: ALL PASSED\n";
}
