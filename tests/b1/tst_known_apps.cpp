// The apps of this session, as the shell keeps them for the person's own access rules, and which one it does not start
// (app/lcn/KnownApps.h). The Package Manager's folder is made here, in the form of its records.

#undef NDEBUG
#include "lcn/KnownApps.h"

#include <logos/sdk/cbor.hpp>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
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
                     const std::string& key = kKey, const std::string& local = "data/one.lcnbd") {
        const std::string rid = std::string(31u, '0') + "0123456789abcdef"[records.size()];
        const fs::path folder = pm / "install" / "r" / rid;
        fs::remove_all(folder);
        put(folder / "a" / "data" / "one.lcnbd", description(of));
        std::vector<Entry> fields{
            field("artifacts", Value::array({Value::map({field("id", Value::text("bd")), field("local_path", Value::text(local))}),
                                             Value::map({field("id", Value::text("lib")), field("local_path", Value::text("lib/x.so"))})})),
            field("identity", Value::map({field("package", Value::text(package)), field("version", Value::text(version))})),
            field("modules", Value::array({Value::map({field("module", Value::text(module)),
                                                       field("primary_contract", Value::map({field("schema_root", ofHex(root(of)))}))}),
                                           Value::map({field("module", Value::text(module + "_view"))})})),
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
    void rules(const std::map<std::string, std::set<std::string>>& denied, bool follow = true) {
        State s;
        s.at = "today";
        s.denied = denied;
        s.follow = follow;
        put(dir / kMark, {1});
        put(dir / kState, encodeState(s));
    }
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
        assert(readPrivate(dir / kKnownApps, b, why) == Found::Yes);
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

void theBoundOfTheList() {
    std::vector<SeenApp> known;
    const std::string many(1000u, 'x');
    for (int i = 0; i < 1100; ++i) known.push_back({"p" + std::to_string(i), many, kKey, i == 0, {}, {}});
    Installed first, second;
    first.app = known[0];
    second.app = {"p1", many, kKey, true, {}, {}};
    const auto all = withInstalled(known, {first, second});
    // The oldest that is gone goes first; what is there stays, and so do the newer ones.
    assert(encodeApps(all).size() <= kMostBytes && all.size() < known.size() && all.size() > 800u);
    assert(all.front() == first.app && all[1].package != "p2" && all[all.size() - 2u].package == "p1099" && all.back() == second.app);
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
    Session::put(s.dir / kState, {1});
    assert(s.apps(start).held("logos-chat-ui", "2.0.0", "chat").held == Held::Facts);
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
    Session other;
    other.install("chess", "1.0.0", "chess", 11);
    KnownApps foreign = other.apps(0);
    foreign.look();
    assert(!foreign.isKept() && foreign.held("chess", "1.0.0", "chess").held == Held::No && other.writes == 0 && other.log.empty());
}

}  // namespace

int main() {
    theListOfApps();
    whatIsNotAsItShouldBe();
    theBoundOfTheList();
    whichAppIsHeld();
    std::cout << "tst_known_apps: ALL PASSED\n";
}
