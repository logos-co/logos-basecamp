// What a start makes of a session that exists: what is decided (launcher/SessionRenewal.h), without a file, and the
// steps on the session's files (launcher/RenewSession.h), with an end after each of them. No logosd runs.

#undef NDEBUG
#include "RenewSession.h"
#include "SessionRenewal.h"
#include "../../app/lcn/OwnRulesFiles.h"
#include "own_rules_standin.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <thread>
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
    std::set<std::string> waits = {};       // built-ins that it has and does not start
    std::uint8_t catalog = 0x70;
    std::uint8_t contract = 7;              // the root of what intents offers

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
            m.autoStart = waits.count(name) == 0u;
            m.configDeclaration = {0xA0};
            m.provisioned = [name = std::string(name)](const InstanceNames& n) {
                return Value::map({Entry{Value::text("presenter"), Value::text(n.present(name))}});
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
    // `state_root`, with what logosd's store says of each directory. `of`: the built-in that wrote what lies there.
    struct Directory {
        std::string assignment, instance;
        bool present = false, taken = false;
        std::string of = {}, to = {};   // `to`: where its state went
        bool live = true;
    };
    std::vector<Directory> states;
    int asked = 0;
    // What the Runtime keeps of an instance, and what a person changes there.
    struct Kept {
        std::map<std::string, Bytes> permissions;
        bool permissionsChanged = false;
        Bytes value, given;   // now, and what the file gave last
    };
    std::map<std::string, Kept> kept;
    std::string unusable, unread;               // the reader's answers that stop a start
    std::string untaken;                        // the instance whose value in the file no start takes
    std::set<std::string> refused = {};         // settings that logosd does not take, by name
    int read = 0, checked = 0;
    std::optional<standin::Reader> own;         // reads own-changes; none: this launcher has no reader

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
    // What `logosctl --json state list` answers, and what the launcher makes of it.
    std::vector<StateEntry> listed() const {
        std::string out;
        for (const Directory& d : states)
            out += (out.empty() ? "" : ",") + std::string(R"({"name":")") + d.assignment + R"(","holder":")" +
                   (d.instance.empty() ? "none" : d.live ? "live" : "retired") + R"(","instance":")" + d.instance + R"(","present":)" +
                   (d.present ? "true" : "false") + R"(,"origin":")" + (d.taken ? "from x (x), move" : "") + R"(","moved":")" +
                   (d.to.empty() ? "" : "to " + d.to + ", move") + R"("})";
        return *parseStateList(R"({"result":{"entries":[)" + out + "]}}");
    }
    Directory* state(const std::string& name) {
        for (auto& s : states)
            if (s.assignment == name) return &s;
        return nullptr;
    }
    // logosd: moves what the file says, and every running built-in but https_fetch writes something. With `ends`, it ends after it
    // recorded all moves, and before it renamed the directories of these.
    void run(const std::set<std::string>& ends = {}) {
        const Value c = config();
        for (Directory& d : states) {   // the renamings that an end before this left over
            if (!d.taken || d.present || !d.live) continue;
            for (Directory& from : states)
                if (from.to == d.instance && from.present) {
                    from.present = false;
                    d.present = true;
                }
        }
        if (const Value* transfers = c.find("state_transfers")) {
            for (const Value& t : transfers->items()) {
                const std::string from(t.find("from")->text_view()), to(t.find("to")->text_view());
                if (state(to) && state(to)->taken) continue;
                assert(state(from) && state(from)->present);   // "the transfer source has no state directory"
                assert(!state(to) || !state(to)->present);
                const std::string of = state(from)->of;
                const bool owed = ends.count(of) != 0u;
                state(from)->present = owed;
                state(from)->to = to;
                state(from)->live = false;
                states.push_back({to, to, !owed, true, of});
            }
        }
        for (Directory& d : states)
            if (!moduleIn(c, d.instance)) d.live = false;
        if (!ends.empty()) return;
        for (const Value& m : c.find("modules")->items()) {
            const std::string name(m.find("instance")->text_view());
            if (m.find("state_assignment") && name.find("https") == std::string::npos && !state(name))
                states.push_back({name, name, true, false, name.substr(0, name.find("_g"))});
        }
        const Value* permissions = c.find("permissions");
        const Value* initial = permissions ? permissions->find("initial") : nullptr;
        for (const Value& m : c.find("modules")->items()) {
            const std::string name(m.find("instance")->text_view());
            const Value* given = m.find("provisioned_configuration");
            const Bytes value = given ? Bytes(given->data().begin(), given->data().end()) : Bytes();
            if (kept.count(name) == 0u) {   // its first permissions come from the file, or are logosd's own
                Kept k{{{"logos-core-nim.host-ambient", {0xA0}}}, false, value, value};
                if (initial)
                    for (const Value& e : initial->items())
                        if (e.find("instance")->text_view() == name) k.permissions = permissionsOf(e);
                kept[name] = k;
            } else if (kept[name].given != value) {
                kept[name].value = kept[name].given = value;
            }
        }
        if (const Value* transfers = c.find("state_transfers"))
            for (const Value& t : transfers->items()) kept.erase(std::string(t.find("from")->text_view()));
        if (mark) {
            mark->before.reset();
            mark->answered = true;
        }
    }
    static bool moduleIn(const Value& config, const std::string& instance) {
        const auto& all = config.find("modules")->items();
        return std::any_of(all.begin(), all.end(), [&](const Value& m) { return m.find("instance")->text_view() == instance; });
    }
    static std::map<std::string, Bytes> permissionsOf(const Value& entry) {
        std::map<std::string, Bytes> out;
        for (const Value& p : entry.find("permissions")->items())
            out[std::string(p.find("permission")->text_view())] =
                Bytes(p.find("constraints")->data().begin(), p.find("constraints")->data().end());
        return out;
    }
    // A person, while logosd runs.
    void put(const std::string& instance, const std::string& key, std::optional<Value> value) {
        Value all = *logos::sdk::cbor::decode(kept.at(instance).value);
        std::erase_if(all.entries(), [&key](const Entry& e) { return e.key.text_view() == key; });
        if (value) all.entries().push_back(Entry{Value::text(key), *value});
        kept.at(instance).value = logos::sdk::cbor::encode(all);
    }
    void permit(const std::string& instance, const std::string& permission, std::optional<Bytes> constraints) {
        Kept& k = kept.at(instance);
        k.permissionsChanged = true;
        if (constraints) k.permissions[permission] = *constraints;
        else k.permissions.erase(permission);
    }
    // What a new instance gets from the file.
    std::string value(const std::string& instance) const {
        const Value c = config();
        for (const Value& m : c.find("modules")->items()) {
            if (m.find("instance")->text_view() != instance) continue;
            std::string out;
            const Value v = *logos::sdk::cbor::decode(m.find("provisioned_configuration")->data());
            for (const Entry& e : v.entries()) {
                const std::string is = e.value.is(Kind::Text) ? std::string(e.value.text_view()) : std::to_string(e.value.arg());
                // The package's own key, first: it names the instance itself.
                if (e.key.text_view() == "presenter") out = "me=" + is + " " + out;
                else out += std::string(e.key.text_view()) + "=" + is + " ";
            }
            return out;
        }
        return "none";
    }
    std::string permissions(const std::string& instance) const {
        const Value c = config();
        const Value* initial = c.find("permissions")->find("initial");
        if (initial)
            for (const Value& e : initial->items())
                if (e.find("instance")->text_view() == instance) {
                    std::string out;
                    for (const auto& [name, constraints] : permissionsOf(e)) out += name.substr(15) + ":" + std::to_string(constraints.size()) + " ";
                    return "[" + out + "]";
                }
        return "logosd's";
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
            return std::optional(listed());
        };
        in.shown = [this](const std::string& named, std::string* why) -> std::optional<std::vector<InstanceState>> {
            ++read;
            const Value file = config();
            if (!unread.empty()) {
                *why = unread;
                return std::nullopt;
            }
            std::vector<InstanceState> all;
            for (const auto& [name, k] : kept) {
                if (!named.empty() && name != named) continue;
                InstanceState i;
                i.instance = name;
                i.providers = {{filled(9), "p-" + name}};
                i.permissions = k.permissions;
                i.permissionsChanged = k.permissionsChanged;
                Bytes provided;
                for (const Value& m : file.find("modules")->items())
                    if (m.find("instance")->text_view() == name && m.find("provisioned_configuration"))
                        provided = Bytes(m.find("provisioned_configuration")->data().begin(),
                                         m.find("provisioned_configuration")->data().end());
                i.refused = name == untaken;
                i.configurationChanged = k.value != k.given && (i.refused || provided == k.given);
                i.unusable = name == unusable;
                if (!named.empty()) i.value = k.value;
                all.push_back(i);
            }
            return all;
        };
        in.fits = [this](const Bytes& bytes, std::string* why) {
            *why = "not this one";
            ++checked;
            const std::string text(bytes.begin(), bytes.end());
            return std::none_of(refused.begin(), refused.end(), [&text](const std::string& r) { return text.find(r) != text.npos; });
        };
        if (own) {
            in.own = own->reader();
            in.apps = [this](const OwnNames&, std::string*) { return std::optional(own->apps); };
        }
        in.now = "2026-12-26";
        return planRenewal(in);
    }
    // Up to where logosd starts.
    Renewal set(const Package& p, const std::string& version = "2") {
        Renewal r = plan(p, version);
        if (!r.refused.empty()) std::cerr << r.refused << "\n";
        assert(r.refused.empty());
        if (own) own->file += standin::Reader::text(r.addToOwn);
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

// A package that starts a built-in which the one before it only had, with other bytes or the same: the session starts it too, by its
// present name. A rule of the person's on it stays.
void aBuiltInThatIsNowStarted() {
    for (const std::uint8_t build : {1, 2}) {
        const auto started = [](const Session& s) {
            const Value config = s.config();
            std::string all;
            for (const Value& v : config.find("orchestration")->find("start")->items()) all += std::string(v.text_view()) + " ";
            return all;
        };
        Session s(Package{.waits = {"https_fetch"}});
        EQ(started(s), std::string("shell intents local_store "));
        const Value deny = Value::map({Entry{Value::text("kind"), Value::text("deny")}, Entry{Value::text("scopes"), Value::array({})},
                                       Entry{Value::text("subject"), Value::map({Entry{Value::text("modules"), Value::array({Value::text("https_fetch_module")})}})}});
        s.edit([&deny](Value& c) { c.find_mut("policy")->find_mut("rules")->items().push_back(deny); });
        assert(s.start(Package{.at = "/p2", .build = build}).write);
        EQ(started(s), std::string(build == 1 ? "shell intents local_store https_fetch " : "shell_g2 intents_g2 local_store_g2 https_fetch_g2 "));
        const Value config = s.config();
        const auto& rules = config.find("policy")->find("rules")->items();
        assert(std::count(rules.begin(), rules.end(), deny) == 1);
    }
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
        assert(r.mark.before->held == first && canGoBack(r.mark, s.listed()));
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

// logosd ended after it recorded a move and before it renamed the directory: the state lies under the former name, and belongs to the
// new one. Whatever starts next, also when that ends in the same way, no part begins without its state.
void aRenamingThatIsOwed() {
    const std::set<std::string> all{"intents", "local_store", "https_fetch"};
    for (const std::set<std::string>& owed : {std::set<std::string>{"intents"}, {"local_store"}, {"https_fetch"}, all}) {
        for (const std::uint8_t next : {2, 1, 3}) {          // the same package, the one before it, a third one
            for (const int again : {0, 1, 2, 3}) {           // ends in between: none, before logosd ran, at the same moment, and both
                Session s(Package{});
                s.states.push_back({"https_fetch", "https_fetch", true, false, "https_fetch"});
                s.set(Package{.build = 2});
                s.run(owed);
                if (again & 1) s.set(Package{.build = next});
                if (again & 2) {
                    s.set(Package{.build = next});
                    s.run(owed);
                }
                s.start(Package{.build = again == 0 ? next : std::uint8_t(4)});
                for (const std::string& part : all) {
                    const std::string now = s.mark->names.present(part);
                    const Session::Directory* its = s.state(now);
                    if (!its || !its->present || its->of != part)
                        std::cerr << part << " runs as " << now << " without its state (then " << int(next) << ", again " << again << ")\n";
                    assert(its && its->present && its->of == part);
                    assert(std::count_if(s.states.begin(), s.states.end(), [&](const auto& d) { return d.present && d.of == part; }) == 1);
                }
            }
        }
    }
    {
        // A package between that does not have the part: its state waits under the name that it was to get.
        Session s(Package{});
        s.set(Package{.build = 2});
        s.run({"intents"});
        s.set(Package{.build = 3, .without = {"intents"}});   // and logosd did not run
        s.start(Package{.build = 4});
        EQ(s.state(s.mark->names.present("intents"))->of, std::string("intents"));
    }
    {
        // Under neither name: no part begins empty without the person's word for it.
        Session s(Package{});
        s.start(Package{.build = 2});
        s.state("intents_g2")->present = false;
        const Renewal r = s.plan(Package{.build = 3});
        assert(!r.write && r.refused.find("--start-fresh intents") != std::string::npos);
        EQ(r.refused.substr(0, r.refused.find(". ")), std::string("The stored state of intents is neither under intents_g2 nor under intents"));
        const Renewal fresh = s.plan(Package{.build = 3}, "2", {"intents"});
        assert(fresh.refused.empty() && fresh.write);
        s.held = fresh.mark.held;
        EQ(s.transfers(), std::string("local_store_g2>local_store_g3 "));
    }
    {
        // The same when a package between did not have the part, and its state is gone since: removed by the person, or lost. Nothing
        // tells the two apart.
        Session s(Package{});
        s.start(Package{.build = 2});
        s.start(Package{.build = 3, .without = {"intents"}});
        s.state("intents_g2")->present = false;
        const Renewal r = s.plan(Package{.build = 4});
        assert(!r.write && r.refused.find("neither under intents_g2 nor under intents") != std::string::npos);
        const Renewal fresh = s.plan(Package{.build = 4}, "2", {"intents"});
        assert(fresh.refused.empty() && fresh.write);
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
            rules.push_back(Value::map({Entry{Value::text("kind"), Value::text("inspect")}, Entry{Value::text("policy_changes"), Value::boolean(true)}}));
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
const std::string kDisplay = "logos-core-nim.display", kAmbient = "logos-core-nim.host-ambient";

void whatAPersonSetOnABuiltIn() {
    Session s{Package{}};
    EQ(s.value("intents"), std::string("me=intents "));
    // Nothing is read as long as nothing is written.
    s.start(Package{});
    EQ(s.read + s.checked, 0);
    // Nobody has changed anything: one look, and no value is asked for.
    s.start(Package{.build = 2});
    EQ(s.read, 1);
    EQ(s.checked, 0);
    EQ(s.value("intents_g2") + s.permissions("intents_g2"), std::string("me=intents_g2 logosd's"));

    s.put("intents_g2", "limit", Value::uint(7u));
    s.put("intents_g2", "provider", Value::text("local_store_g2"));   // an instance, by the name that it has now
    s.permit("intents_g2", kDisplay, Bytes{0xA1, 1, 2});
    s.permit("local_store_g2", kAmbient, std::nullopt);
    // The same package from another place takes nothing back.
    s.start(Package{.at = "/mnt/two", .build = 2});
    EQ(s.value("intents_g2"), std::string("me=intents_g2 limit=7 provider=local_store_g2 "));
    assert(s.kept.at("intents_g2").value == s.kept.at("intents_g2").given);
    // An update, and one more: the instances are new each time.
    for (const std::string g : {"_g3", "_g4"}) {
        const Renewal r = s.start(Package{.build = static_cast<std::uint8_t>(g[2] - '0')});
        EQ(s.value("intents" + g), "me=intents" + g + " limit=7 provider=local_store" + g + " ");
        EQ(s.permissions("intents" + g), std::string("[display:3 host-ambient:1 ]"));
        EQ(s.permissions("local_store" + g), std::string("[]"));
        EQ(s.permissions("https_fetch" + g), std::string("logosd's"));
        assert(r.kept.size() == 4u && r.leftOut.empty());
        // Nothing is written by a start that has nothing new.
        assert(!s.plan(Package{.build = static_cast<std::uint8_t>(g[2] - '0')}).write);
    }
    // Set back to the package's own, and taken away: neither is a difference any more.
    s.put("intents_g4", "limit", std::nullopt);
    s.permit("local_store_g4", kAmbient, Bytes{0xA0});
    s.start(Package{.build = 5});
    EQ(s.value("intents_g5"), std::string("me=intents_g5 provider=local_store_g5 "));
    EQ(s.permissions("local_store_g5"), std::string("logosd's"));
    // The person's stands also where the package has a value of its own, and where the person took the package's away.
    s.put("intents_g5", "presenter", Value::text("mine"));
    s.put("local_store_g5", "presenter", std::nullopt);
    s.start(Package{.build = 6});
    EQ(s.value("intents_g6"), std::string("me=mine provider=local_store_g6 "));
    EQ(s.value("local_store_g6"), std::string());

    // An update that no logosd took: what the file says of the person stands, whatever the older value is.
    s.set(Package{.build = 7});
    s.start(Package{.build = 8});
    EQ(s.value("intents_g7"), std::string("me=mine provider=local_store_g7 "));
    EQ(s.permissions("intents_g7"), std::string("[display:3 host-ambient:1 ]"));

    // A built-in that a package does not have keeps them for a later one.
    const Renewal without = s.start(Package{.build = 9, .without = {"intents"}});
    assert(without.leftOut.empty() && s.mark->leftOut.size() == 3u);
    s.start(Package{.build = 10});
    EQ(s.value("intents_g8"), std::string("me=mine provider=local_store_g9 "));
    EQ(s.permissions("intents_g8"), std::string("[display:3 host-ambient:1 ]"));
    assert(s.mark->leftOut.empty());

    // From before the marks.
    Session old{Package{}, false};
    old.put("intents", "limit", Value::uint(7u));
    old.permit("local_store", kAmbient, std::nullopt);
    old.start(Package{.build = 2});
    EQ(old.value("intents_g2") + old.permissions("local_store_g2"), std::string("me=intents_g2 limit=7 []"));
}

void whatNoLongerFits() {
    Session s{Package{}};
    s.put("intents", "limit", Value::uint(7u));
    s.put("intents", "gone", Value::uint(1u));
    s.permit("intents", kDisplay, Bytes{0xA1, 1, 2});
    s.permit("intents", kAmbient, Bytes{0xA1, 'o', 'l', 'd'});
    // Each is left out alone and named. The package's own holds for a setting; a permission is denied.
    s.refused = {"gone", "old"};
    const Renewal r = s.start(Package{.build = 2});
    EQ(s.value("intents_g2") + s.permissions("intents_g2"), std::string("me=intents_g2 limit=7 [display:3 ]"));
    assert(r.kept.size() == 2u && r.leftOut.size() == 2u);
    EQ(describe(r.leftOut[0]) + ", " + describe(r.leftOut[1]),
       std::string("the setting gone of intents, the permission logos-core-nim.host-ambient of intents"));
    // The next package does not take them either, and the one after it does.
    assert(s.start(Package{.build = 3}).leftOut == r.leftOut);
    EQ(s.permissions("intents_g3"), std::string("[display:3 ]"));
    s.refused = {};
    assert(s.start(Package{.build = 4}).leftOut.empty() && s.mark->leftOut.empty());
    EQ(s.value("intents_g4") + s.permissions("intents_g4"),
       std::string("me=intents_g4 gone=1 limit=7 [display:3 host-ambient:4 ]"));
    // Not when the person has decided on the permissions since: then what they left denied stays denied.
    s.refused = {"old"};
    s.start(Package{.build = 5});
    s.permit("intents_g5", kDisplay, std::nullopt);
    s.refused = {};
    s.start(Package{.build = 6});
    EQ(s.permissions("intents_g6"), std::string("[]"));
    assert(s.mark->leftOut.empty());

    // A package whose own configuration logosd refuses: nothing is left out for that.
    s.refused = {"modules"};
    assert(s.plan(Package{.build = 7}).leftOut.empty());
}

void whatAnInstanceWasMadeWith() {
    // An older package gave `intents` a permission more. The instance stays as it is with one that does not.
    Session s{Package{}};
    const auto more = [](Bytes& bytes) {
        Value v = *logos::sdk::cbor::decode(bytes);
        const auto one = [](const std::string& p) {
            return Value::map({Entry{Value::text("constraints"), Value::bytes({0xA0u})}, Entry{Value::text("permission"), Value::text(p)}});
        };
        v.find_mut("permissions")->entries().push_back(
            Entry{Value::text("initial"),
                  Value::array({Value::map({Entry{Value::text("instance"), Value::text("intents")},
                                            Entry{Value::text("module"), Value::text("intents_module")},
                                            Entry{Value::text("permissions"), Value::array({one(kDisplay), one(kAmbient)})}})})});
        bytes = logos::sdk::cbor::encode(v);
    };
    more(s.held);
    more(s.mark->held);
    more(s.mark->packaged);
    s.kept.at("intents").permissions[kDisplay] = {0xA0};
    s.start(Package{.at = "/mnt/two"});
    EQ(s.permissions("intents"), std::string("logosd's"));
    s.start(Package{.at = "/mnt/three"});
    assert(s.mark->made.size() == 1u && s.mark->made.count("intents") == 1u);
    // The person takes the other one away. The first was never the person's: a new instance does not get it.
    s.permit("intents", kAmbient, std::nullopt);
    s.start(Package{.build = 2});
    EQ(s.permissions("intents_g2"), std::string("[]"));
    assert(s.mark->made.empty());
}

void whenTheSettingsCannotBeRead() {
    Session s{Package{}};
    s.unread = "no such command";
    const Renewal r = s.plan(Package{.build = 2});
    assert(!r.write && r.refused.find("no such command. Nothing was changed.") != std::string::npos);
    assert(s.plan(Package{}).refused.empty());   // nothing to write, nothing to read
    s.unread.clear();
    s.unusable = "local_store";
    assert(s.plan(Package{.build = 2}).refused.find("The settings of local_store cannot be read") == 0u);
}

// A value may have the text of a former name. It is a name only under a key that takes an instance.
void namesInAValue() {
    const auto shell = [](const char* now) {
        return Value::map({Entry{Value::text("intent"), Value::text("shell")},
                           Entry{Value::text("requesters"), Value::array({Value::text(now), Value::text("logosctl")})}});
    };
    Session s{Package{}};
    s.put("intents", "presenter", Value::text("shell"));
    s.put("intents", "restricted_intents", Value::array({shell("shell")}));
    s.put("intents", "word", Value::text("shell"));
    s.start(Package{.build = 2});
    const Value c = s.config();
    for (const Value& m : c.find("modules")->items()) {
        if (m.find("instance")->text_view() != "intents_g2") continue;
        const Value v = *logos::sdk::cbor::decode(m.find("provisioned_configuration")->data());
        EQ(std::string(v.find("presenter")->text_view()), std::string("shell_g2"));
        EQ(std::string(v.find("word")->text_view()), std::string("shell"));
        assert(v.find("restricted_intents")->items()[0] == *logos::sdk::cbor::decode(logos::sdk::cbor::encode(shell("shell_g2"))));
        return;
    }
    assert(false);
}

void aValueThatNoStartTakes() {
    const auto five = Value::uint(5u);
    const auto inTheFile = [&five](Session& s) {   // past logosctl, which would refuse it
        s.edit([&five](Value& c) {
            for (Value& m : c.find_mut("modules")->items())
                if (m.find("instance")->text_view() == "intents")
                    *m.find_mut("provisioned_configuration") = Value::bytes(logos::sdk::cbor::encode(
                        Value::map({Entry{Value::text("bad"), Value::uint(1u)}, Entry{Value::text("presenter"), Value::text("intents")},
                                    Entry{Value::text("same"), five}})));
        });
        s.untaken = "intents";
    };
    // A session from before the marks. The file is no value to compare with: what the person set is not lost.
    Session old{Package{}, false};
    old.put("intents", "mine", five);
    old.put("intents", "same", five);
    old.put("https_fetch", "mine", five);
    inTheFile(old);
    old.start(Package{.build = 2});
    EQ(old.value("intents_g2"), std::string("me=intents_g2 mine=5 same=5 "));
    EQ(old.value("https_fetch_g2"), std::string("me=https_fetch_g2 mine=5 "));

    // With a mark, what was put into the file is looked at on its own, and what logosd's store has counts beside it.
    Session s{Package{}};
    s.put("intents", "mine", five);
    s.put("https_fetch", "mine", five);
    inTheFile(s);
    s.refused = {"bad"};
    s.start(Package{.build = 2});
    EQ(s.value("intents_g2"), std::string("me=intents_g2 mine=5 same=5 "));
    EQ(s.value("https_fetch_g2"), std::string("me=https_fetch_g2 mine=5 "));
    assert(s.mark->leftOut.size() == 1u && s.mark->leftOut[0].name == "bad" && s.mark->leftOut[0].builtIn == "intents");

    // The same key on both sides. What the launcher carried into the file is older than what the person set since.
    // What somebody changed in the file wins, also where it was taken out there.
    Session both{Package{}};
    for (const char* key : {"carried", "changed", "taken"}) both.put("intents", key, five);
    both.start(Package{.build = 2});
    EQ(both.value("intents_g2"), std::string("me=intents_g2 taken=5 carried=5 changed=5 "));
    for (const char* key : {"carried", "changed", "taken"}) both.put("intents_g2", key, Value::uint(6u));
    both.edit([](Value& c) {
        for (Value& m : c.find_mut("modules")->items())
            if (m.find("instance")->text_view() == "intents_g2")
                *m.find_mut("provisioned_configuration") = Value::bytes(logos::sdk::cbor::encode(Value::map(
                    {Entry{Value::text("bad"), Value::uint(1u)}, Entry{Value::text("carried"), Value::uint(5u)},
                     Entry{Value::text("changed"), Value::uint(7u)}, Entry{Value::text("presenter"), Value::text("intents_g2")}})));
    });
    both.untaken = "intents_g2";
    both.refused = {"bad"};
    both.start(Package{.build = 3});
    EQ(both.value("intents_g3"), std::string("me=intents_g3 carried=6 changed=7 "));

    // A launcher's own file has what the person had set. The store's older value is not read.
    Session own{Package{}};
    own.put("intents", "mine", five);
    own.set(Package{.at = "/mnt/two"});
    own.untaken = "intents";
    const int before = own.read;
    Session edited = own;   // nor when somebody has changed the file since
    edited.edit([](Value& c) {
        for (Value& m : c.find_mut("modules")->items())
            if (m.find("instance")->text_view() == "intents")
                *m.find_mut("provisioned_configuration") = Value::bytes(logos::sdk::cbor::encode(
                    Value::map({Entry{Value::text("bad"), Value::uint(1u)}, Entry{Value::text("mine"), Value::uint(5u)},
                                Entry{Value::text("presenter"), Value::text("intents")}})));
    });
    edited.refused = {"bad"};
    edited.set(Package{.at = "/mnt/four"});
    assert(edited.read == before + 1);
    EQ(edited.value("intents"), std::string("me=intents mine=5 "));
    own.set(Package{.at = "/mnt/three"});
    assert(own.read == before + 1);
    EQ(own.value("intents"), std::string("me=intents mine=5 "));
    // Unless a logosd has run with that file: then the store's is the newer one.
    own.run();
    own.put("intents", "mine", Value::uint(6u));
    own.start(Package{.build = 2});
    EQ(own.value("intents_g2"), std::string("me=intents_g2 mine=6 "));
}

// The person's own rules (own_rules_standin.h reads them here).
standin::Reader aReader() {
    standin::Reader r;
    r.builtIns = {{"shell", "basecamp_shell"}, {"intents", "intents_module"}, {"local_store", "local_store_module"},
                  {"https_fetch", "https_fetch_module"}};
    r.contracts = {{"intents_module", {7}}, {"chat", {8}}};
    return r;
}
const std::string kOwnDeny = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=intents_module";

// The rules of the session that the package did not write, as lines.
std::string beside(const Session& s) {
    std::string out;
    const Value held = s.config(), packaged = *logos::sdk::cbor::decode(s.mark->packaged);
    for (const Value& r : rulesByHand(held.find("policy")->find("rules")->items(), packaged.find("policy")->find("rules")->items(), {}).denies)
        out += s.own->written(r, InstanceNames{}).text + "\n";
    return out;
}
void addRule(Session& s, const std::string& line) {
    std::string why;
    const auto read = s.own->read(line, 1, false, s.mark ? s.mark->names : InstanceNames{});
    assert(read.commands.size() == 1u);
    const auto rule = s.own->gives(read.commands[0], &why);
    assert(rule);
    s.edit([&rule](Value& c) {   // as logosctl does it: in the policy's order
        auto& rules = c.find_mut("policy")->find_mut("rules")->items();
        rules.push_back(*rule);
        rules = DaemonConfigBuilder::sortCanonicalSet(std::move(rules));
    });
}

void thePersonsOwnRules() {
    const auto as = [](std::string line, const std::string& shell) { return line.replace(line.find("=shell") + 1u, 5u, shell) + "\n"; };
    Session s(Package{});
    s.own = aReader();
    s.own->file = "# mine\n" + kOwnDeny + "\n";
    // In force at the next start, though nothing else has changed; and then there is nothing more to do.
    Renewal r = s.start(Package{});
    assert(r.write && r.addToOwn.empty() && r.gone.empty() && r.own.news.empty());
    EQ(beside(s), kOwnDeny + "\n");
    const Bytes held = s.held;
    r = s.set(Package{});
    assert(!r.write && s.held == held && s.mark->own.size() == 1u);
    // An update gives the shell another name: the rule is for the shell.
    s.start(Package{.build = 2});
    EQ(s.own->file, "# mine\n" + kOwnDeny + "\n");
    EQ(s.instances().substr(0, 9), std::string("shell_g2 "));
    EQ(beside(s), as(kOwnDeny, "shell_g2"));
    // The line is gone, and so is the rule.
    s.own->file.clear();
    s.start(Package{.build = 2});
    EQ(beside(s), std::string());
    assert(s.mark->own.empty());

    // What a line gives is not taken for something that somebody set by hand.
    const std::string allow = "policy add-rule --kind=allow --subject-instance=shell --action=call --contract=intents_module";
    s.own->file = allow + "\n";
    s.start(Package{.build = 2});
    addRule(s, "policy add-rule --kind=allow --subject-instance=local_store --action=call --contract=intents_module");
    r = s.start(Package{.build = 2});
    EQ(r.gone.size(), std::size_t(1));

    // A line has the name that a built-in gets in the end: the next one can belong to a directory of nobody's.
    Session taken(Package{});
    taken.own = aReader();
    taken.own->file = "policy add-rule --kind=deny --subject-instance=intents --action=call --contract=intents_module\n";
    taken.set(Package{.build = 2});
    taken.states.push_back({"intents_g2", "", true, false});
    taken.set(Package{.build = 3});
    EQ(beside(taken), std::string("policy add-rule --kind=deny --subject-instance=intents_g3 --action=call --contract=intents_module\n"));

    // A line that no version can read any more gives what it gave last, for the shell's present name.
    s = Session(Package{});
    s.own = aReader();
    s.start(Package{.build = 2});
    s.own->file = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=chat\n";
    s.start(Package{.build = 2});
    s.own->contracts.erase("chat");
    r = s.start(Package{.build = 3});
    EQ(r.own.asBefore, 1u);
    s.own->contracts["chat"] = {8};
    EQ(beside(s), std::string("policy add-rule --kind=deny --subject-instance=shell_g3 --action=call --contract=chat\n"));
    s.own->contracts.erase("chat");
    // And one that never applied stops the start.
    s.own->file += "policy add-rule --kind=deny --subject-instance=nobody --action=call --contract=intents_module\n";
    r = s.plan(Package{.build = 4});
    assert(r.refused.find("own-changes, line 2: there is no instance nobody") != std::string::npos);
    assert(r.refused.find("put # before the line") != std::string::npos);
    s.own->broken = "own-changes is a link";
    assert(s.plan(Package{.build = 4}).refused.find("own-changes is a link") != std::string::npos);
}

void rulesThatSomebodyGaveTheSession() {
    Session s(Package{});
    s.own = aReader();
    addRule(s, kOwnDeny);
    addRule(s, "policy add-rule --kind=allow --subject-instance=local_store --action=call --contract=intents_module");
    // The same package: the file stays as it is but for the allow, and the deny is a line now.
    Renewal r = s.start(Package{});
    EQ(s.own->file, "\n# taken over by Logos Basecamp, 2026-12-26: set by hand in this session's configuration\n" + kOwnDeny + "\n");
    EQ(r.gone.size(), std::size_t(1));
    EQ(r.gone[0], std::string("policy add-rule --kind=allow --subject-instance=local_store --action=call --contract=intents_module"));
    EQ(r.rulesByHand, std::size_t(1));
    EQ(beside(s), kOwnDeny + "\n");
    // Said once. It holds after two updates.
    for (std::uint8_t build = 2; build < 4u; ++build) {
        r = s.start(Package{.build = build});
        assert(r.addToOwn.empty() && r.gone.empty() && r.rulesByHand == 0u && r.own.faults.empty());
        EQ(beside(s), "policy add-rule --kind=deny --subject-instance=shell_g" + std::to_string(build) + " --action=call --contract=intents_module\n");
    }
    // A start that ended after the line was written and before the configuration was set: there is one line for it.
    addRule(s, "policy add-rule --kind=deny --subject-instance=shell_g3 --action=renew-route --contract=intents_module");
    r = s.plan(Package{.build = 3});
    assert(!r.addToOwn.empty());
    s.own->file += standin::Reader::text(r.addToOwn);
    r = s.start(Package{.build = 3});
    assert(r.addToOwn.empty() && r.taken.empty() && r.own.given.size() == 2u);
    // Another one, right before an update.
    addRule(s, "policy add-rule --kind=deny --subject-instance=shell_g3 --action=discover --contract=intents_module");
    r = s.start(Package{.build = 4});
    EQ(r.taken.size(), std::size_t(1));
    EQ(beside(s).find("shell_g3"), std::string::npos);
    EQ(standin::split(beside(s), '\n').size(), std::size_t(3));

    // The person's own line says the same in other words.
    Session same(Package{});
    same.own = aReader();
    same.own->file = "policy add-rule --action=call --contract=intents_module --kind=deny --subject-instance=shell\n";
    addRule(same, kOwnDeny);
    r = same.start(Package{});
    assert(r.addToOwn.empty() && r.taken.empty());
    EQ(beside(same), kOwnDeny + "\n");

    // Only the deny is there beside the package's: the file does not change, and own-changes gets its line all the same.
    Session one(Package{});
    one.own = aReader();
    addRule(one, kOwnDeny);
    r = one.set(Package{});
    assert(!r.write && !r.addToOwn.empty());
    EQ(beside(one), kOwnDeny + "\n");

    // A rule of the package that somebody took out is back, with the line that keeps it away.
    Session less(Package{});
    less.own = aReader();
    std::size_t before = 0;
    less.edit([&before](Value& c) {
        auto& rules = c.find_mut("policy")->find_mut("rules")->items();
        before = rules.size();
        const auto it = std::find_if(rules.begin(), rules.end(), [](const Value& x) {
            return x.find("kind")->text_view() == "allow" && x.find("scopes")->items().front().find("methods");
        });
        assert(it != rules.end());
        rules.erase(it);
    });
    r = less.start(Package{});
    EQ(less.config().find("policy")->find("rules")->items().size(), before);
    EQ(r.backAgain.size(), std::size_t(1));
    assert(r.backAgain[0].rfind("policy add-rule --kind=deny --subject-instance=logosctl --scope=runtime-control --method=", 0) == 0);
}

void theRulesOfASessionWithoutAMark() {
    Session s(Package{}, false);
    s.own = aReader();
    addRule(s, kOwnDeny);
    addRule(s, "policy add-rule --kind=allow --subject-instance=local_store --action=call --contract=intents_module");
    // The older package's own guard for `consent_prompt` is its own; the same on another contract is the person's.
    const auto guard = [&s](const std::string& root) {
        std::array<std::uint8_t, 32> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(std::stoi(root.substr(i * 2u, 2), nullptr, 16));
        s.edit([&bytes](Value& c) {
            auto& rules = c.find_mut("policy")->find_mut("rules")->items();
            rules.push_back(DaemonConfigBuilder::consentGuard("shell", bytes));
            rules = DaemonConfigBuilder::sortCanonicalSet(std::move(rules));
        });
    };
    guard(kPublishedConsentRoots.front());
    const Renewal r = s.start(Package{.build = 2});
    EQ(r.taken.size(), std::size_t(1));
    EQ(r.taken[0], kOwnDeny);
    EQ(r.gone.size(), std::size_t(1));
    assert(r.rulesByHand == 0u && r.backAgain.empty());
    const Renewal next = s.start(Package{.build = 3});
    assert(next.addToOwn.empty() && next.gone.empty());
    EQ(beside(s), std::string("policy add-rule --kind=deny --subject-instance=shell_g3 --action=call --contract=intents_module\n"));

    // The same rule on another contract is a person's. No line of the stand-in says it, so the rule itself is kept.
    s = Session(Package{}, false);
    s.own = aReader();
    guard(std::string(64, '1'));
    const auto inForce = [&s](const std::string& shell) {
        const Value c = s.config();
        const auto& rules = c.find("policy")->find("rules")->items();
        std::array<std::uint8_t, 32> root{};
        root.fill(0x11);
        return std::count(rules.begin(), rules.end(), *logos::sdk::cbor::decode(logos::sdk::cbor::encode(DaemonConfigBuilder::consentGuard(shell, root))));
    };
    const Renewal whole = s.start(Package{.build = 2});
    assert(whole.taken.size() == 1u && whole.taken[0].rfind("kept-rule ", 0) == 0 && whole.byName.empty());
    assert(whole.addToOwn[0].comment[1].find(std::string(64, '1')) != std::string::npos);
    EQ(inForce("shell_g2"), std::ptrdiff_t(1));
    assert(s.start(Package{.build = 2}).addToOwn.empty());
    // The line has the shell's name of then.
    assert(s.start(Package{.build = 3}).addToOwn.empty());
    EQ(inForce("shell_g3"), std::ptrdiff_t(1));
    // Also when the mark has nothing of it, since it was out of the file for a start.
    std::string without;
    std::swap(s.own->file, without);
    s.start(Package{.build = 3});
    EQ(inForce("shell_g3"), std::ptrdiff_t(0));
    std::swap(s.own->file, without);
    s.start(Package{.build = 3});
    EQ(inForce("shell_g3"), std::ptrdiff_t(1));

    // A package that changes the contract has to know the former one.
    assert(std::find(kPublishedConsentRoots.begin(), kPublishedConsentRoots.end(), PRESENT_CONSENT_ROOT) != kPublishedConsentRoots.end());
}

void aRuleThatIsKeptByItsRoot() {
    // Nothing here has the contract: the line has its root. Once names can say it, the person gets that line, one time.
    Session s(Package{});
    s.own = aReader();
    const std::string named = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=chat";
    addRule(s, named);
    s.own->contracts.erase("chat");
    Renewal r = s.start(Package{});
    EQ(r.taken.size(), std::size_t(1));
    assert(r.taken[0].find("--contract=" + standin::Reader::root(8)) != std::string::npos && r.byName.empty());
    s.own->contracts["chat"] = {8};
    r = s.start(Package{});
    assert(r.byName.size() == 1u && r.byName[0].find("line 3 ") != std::string::npos && r.byName[0].find(named) != std::string::npos);
    EQ(s.own->file.find(named), std::string::npos);   // the person decides
    assert(s.start(Package{}).byName.empty() && s.start(Package{.build = 2}).byName.empty());
}

void aRuleThatLogosdRefuses() {
    const auto line = [](const char* action) {
        return std::string("policy add-rule --kind=deny --subject-instance=shell --action=") + action + " --contract=intents_module";
    };
    Session s(Package{});
    s.own = aReader();
    addRule(s, line("one-that-is-refused"));
    addRule(s, line("call"));
    s.refused = {"one-that-is-refused"};
    // It is left out alone, and written down all the same. The next package may take it.
    Renewal r = s.start(Package{.build = 2});
    EQ(r.taken.size(), std::size_t(2));
    assert((r.refusedOwn == std::vector<std::string>{line("one-that-is-refused")}));
    EQ(beside(s), std::string("policy add-rule --kind=deny --subject-instance=shell_g2 --action=call --contract=intents_module\n"));
    const int checked = s.checked;
    r = s.set(Package{.build = 2});
    assert(!r.write && r.refusedOwn.size() == 1u && s.checked == checked);
    s.refused.clear();
    r = s.start(Package{.build = 3});
    assert(r.refusedOwn.empty());
    EQ(standin::split(beside(s), '\n').size(), std::size_t(2));
    // A line that the person has just written is a mistake to be told.
    s.own->file += "\n" + line("another") + "\n";
    s.refused = {"another"};
    r = s.plan(Package{.build = 3});
    assert(r.refused.find("own-changes, line 6: not this one\n  " + line("another")) != std::string::npos);
    // The package itself does not fit: it is not for the person's rules, and none of them is left out.
    s.refused = {"logos-module-host"};
    s.own->file = line("call") + "\n";
    r = s.set(Package{.build = 4});
    assert(r.refusedOwn.empty());
    EQ(standin::split(beside(s), '\n').size(), std::size_t(1));
}

// Windows, until the reader is there.
void anAppWhoseContractNobodyCanRead() {
    Session s(Package{});
    s.own = aReader();
    s.own->file = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=chat\n";
    s.own->apps = {{{"logos-chat-ui", std::string(96u, 'a')}, {"chat"}, {{"chat", standin::Reader::root(8)}}, true, {}}};
    EQ(s.start(Package{}).uncovered.size(), std::size_t(0));
    // Its new version came without a description that the reader takes. The shell holds it back, and here is why.
    s.own->apps[0].contracts["chat"] = standin::Reader::root(9);
    s.own->apps[0].undescribed = {standin::Reader::root(9)};
    Renewal r = s.start(Package{});
    EQ(r.uncovered.size(), std::size_t(1));
    assert(r.uncovered[0].find("logos-chat-ui does not open") == 0u);
    assert((r.denied == std::map<std::string, std::set<std::string>>{{"chat", {standin::Reader::root(8)}}}));
    s.own->apps[0].there = false;
    EQ(s.start(Package{}).uncovered.size(), std::size_t(0));
}

void withoutAReader() {
    for (const bool marked : {true, false}) {
        Session s(Package{}, marked);
        s.own = aReader();
        addRule(s, kOwnDeny);
        addRule(s, "policy add-rule --kind=allow --subject-instance=local_store --action=call --contract=intents_module");
        const standin::Reader words = *s.own;
        s.own.reset();
        for (std::uint8_t build = 1; build < 4u; ++build) {
            const Renewal r = s.start(Package{.build = build});
            EQ(r.gone.size(), std::size_t(build == 1u ? 1 : 0));
            EQ(r.rulesByHand, std::size_t(build == 1u && marked ? 1 : 0));
            s.own = words;
            EQ(beside(s), "policy add-rule --kind=deny --subject-instance=shell" + (build == 1u ? "" : "_g" + std::to_string(build)) +
                              " --action=call --contract=intents_module\n");
            s.own.reset();
        }
    }
}

void theProvidersOfFormerInstances() {
    Session s{Package{}};
    s.start(Package{.build = 2});
    s.start(Package{.build = 3});
    for (const auto& n : s.mark->names.all()) {
        assert(n.former.size() == 2u);
        for (const auto& f : n.former) assert(f.providers.size() == 1u && f.providers[0].id == "p-" + f.instance);
    }
}

void whatTheReaderSays() {
    const std::string root(64, 'a'), other(64, 'b');
    const auto instance = [&](const std::string& selected, const std::string& last, const std::string& given,
                              const std::string& by, const std::string& value, const std::string& revision) {
        return R"({"command":"state show","deployment":"production","result":{"instances":[{"configuration":{"current":{"bytes":3,"eligible":true,"provenance":")" +
               by + R"(","schema_root":"00","schema_subtree_root":"00","value":)" + value + R"(,"value_revision":2,"value_root":")" + root +
               R"("},"last_provisioned":)" + last + R"(,"root":"x","schema_root":"00","schema_subtree_root":"00","selected":")" + selected +
               R"(","staged":null,"state_revision":3},"in_file":null,"instance":"intents","module":"intents_module","package":null,)" +
               R"("permission_settings":{"application":"applied","failure":null,"permissions":[{"constraints":"a0","permission":"p"}],"revision":)" +
               revision + R"(},"provided":{"status":"accepted","value_root":)" + given +
               R"(},"providers":[{"extends":[],"implements":[")" + other + R"("],"primary":null,"provider":"p-1"}],"source":"host","state_assignment":"intents"}]},"status":"ok"})";
    };
    const auto with = [](std::string text, const std::string& was, const std::string& now) {
        const auto at = text.find(was);
        assert(at != std::string::npos);
        return text.replace(at, was.size(), now);
    };
    const std::string r = "\"" + root + "\"", o = "\"" + other + "\"", person = "runtime-control-update";
    const auto one = [](const std::string& json) {
        const auto all = parseStateShow(json);
        assert(all && all->size() == 1u);
        return all->front();
    };
    const InstanceState s = one(instance("current", o, o, person, "\"a10203\"", "1"));
    assert(s.instance == "intents" && s.configurationChanged && !s.permissionsChanged && !s.unusable);
    assert(s.value == Bytes({0xA1, 2, 3}) && s.permissions->at("p") == Bytes{0xA0});
    assert(s.providers.size() == 1u && s.providers[0].id == "p-1" && s.providers[0].contract == filled(0xBB));
    assert(!one(instance("current", o, o, person, "null", "2")).value && one(instance("current", o, o, person, "null", "2")).permissionsChanged);
    assert(one(instance("current", o, o, person, "null", R"("9007199254740993")")).permissionsChanged);
    assert(!one(instance("current", r, r, person, "null", "1")).configurationChanged);   // set back to what the file gave
    assert(!one(instance("current", o, r, person, "null", "1")).configurationChanged);   // the file was never taken
    assert(!one(instance("current", o, o, "protected-provisioning", "null", "1")).configurationChanged);
    assert(one(instance("ineligible", o, o, person, "null", "1")).unusable);
    // Of a value that no start takes there is no root, which is not the same as none that was given.
    const std::string never = instance("current", "null", "null", person, "null", "1"), given = R"({"status":"accepted","value_root":null)";
    const InstanceState nothing = one(with(never, given + "}", "null"));
    assert(nothing.configurationChanged && !nothing.refused);
    for (const char* status : {"refused", "other-declaration"})
        for (const std::string& last : {std::string("null"), o}) {
            const InstanceState x = one(with(instance("current", last, "null", person, "null", "1"), "accepted", status));
            assert(x.refused && x.configurationChanged);
        }
    assert(!one(with(instance("current", r, "null", person, "null", "1"), "accepted", "refused")).configurationChanged);
    assert(!one(instance("current", o, o, person, "null", "1")).refused);
    const InstanceState bare = one(R"({"result":{"instances":[{"instance":"a","providers":null,"permission_settings":null,"configuration":null}]}})");
    assert(!bare.permissions && !bare.configurationChanged && bare.providers.empty());
    for (const std::string& bad : {std::string("{}"), std::string(R"({"result":{"instances":[{"instance":"a"}]}})"),
                                   instance("staged", o, o, person, "null", "1"), never,
                                   with(instance("current", o, o, person, "null", "1"), "accepted", "refused"), instance("current", o, o, person, "\"a1x\"", "1")})
        assert(!parseStateShow(bad));
}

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
    assert(canGoBack(*s.mark, s.listed()));
    assert(s.mark->before->held == first);
    const auto older = decodeMark(s.mark->before->mark);
    assert(older && older->held == first && older->names.present("intents") == "intents" && !older->before);
    s.run();
    assert(!canGoBack(*s.mark, s.listed()));   // nothing kept any more
    // One transfer done is enough: the old configuration names an instance that is retired.
    Session half(Package{});
    half.set(Package{.build = 2});
    half.states.push_back({"local_store_g2", "local_store_g2", true, true});
    assert(half.mark->before && !canGoBack(*half.mark, half.listed()));
    // Also one that the update before had left over. That one ended in the middle, and the next one moved the rest.
    Session left(Package{});
    left.set(Package{.build = 2});
    left.state("intents")->present = false;
    left.states.push_back({"intents_g2", "intents_g2", true, true});
    const Bytes second = left.held;
    left.set(Package{.build = 3});
    assert(left.mark->before->held == second && canGoBack(*left.mark, left.listed()));
    assert(left.transfers().find("local_store>local_store_g2") != std::string::npos);
    left.states.push_back({"local_store_g2", "local_store_g2", true, true});
    assert(!canGoBack(*left.mark, left.listed()));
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
    assert((*all)[1].present && (*all)[1].taken && (*all)[1].from == "intents" && (*all)[0].from.empty());
    assert((*all)[2].instance.empty() && (*all)[2].assignment.rfind("a \"b\"", 0) == 0);
    // A move that is recorded, with the directory still under the former name. An instance that is retired gets none any more.
    for (const char* holder : {"live", "retired"}) {
        const auto owed = parseStateList(std::string(R"({"result":{"entries":[
            {"name":"intents","holder":"retired","instance":"intents","present":true,"origin":"","moved":"to intents_g2, move"},
            {"name":"intents_g2","holder":")") + holder + R"(","instance":"intents_g2","present":false,"origin":"from intents (intents), move","moved":""}]}})");
        const bool lives = std::string(holder) == "live";
        assert(owed && (*owed)[0].present == !lives && (*owed)[1].present == lives && (*owed)[1].taken);
    }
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
    std::string shown = R"({"result":{"instances":[]}})";
    std::string refuses;   // what logosctl says to every command
    std::optional<standin::Program> reader;   // reads own-changes; none: this package has none
    int step = 0, end = -1;
    std::string full;      // this file cannot be written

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
    ~OnDisk() {
        fs::remove_all(dir);
        fs::remove(dir.string() + ".lcnbd");
    }

    void put(const std::string& name, const Bytes& bytes) {
        std::ofstream(dir / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        fs::permissions(dir / name, fs::perms::owner_read | fs::perms::owner_write);
    }
    Bytes get(const std::string& name) const {
        std::ifstream in(dir / name, std::ios::binary);
        return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    RenewSession session() {
        return RenewSession(dir, "logosctl",
                            {[this](const fs::path& p, const Bytes& b) {
                                 if (step++ == end) throw End{};
                                 if (p == dir / full) return false;
                                 put(fs::relative(p, dir).string(), b);
                                 return true;
                             },
                             [](const fs::path& p) { return fs::create_directories(p) || fs::is_directory(p); }},
                            [this](const ProcessCommand& c) {
                                ProcessResult r;
                                r.exitCode = refuses.empty() ? 0 : 1;
                                r.stdErr = refuses;
                                if (c.program == "reader") return reader->read(c);
                                if (!refuses.empty()) return r;
                                if (c.args[0] == "policy" || c.args[1] == "policy") return reader->policy(c);
                                if (c.args[3] == "state") {
                                    r.stdOut = c.args[4] == "list" ? states : shown;
                                    return r;
                                }
                                if (c.args[4] == "check") return r;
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
        RenewSession::ForOwnRules own;
        if (reader) own.reader = "reader";
        // The contract of intents, in the package that has it.
        const auto description = [](std::uint8_t root) {
            return logos::sdk::cbor::encode(Value::map({Entry{Value::text("documents"), Value::array({Value::map(
                {Entry{Value::text("place"), Value::text("primary")}, Entry{Value::text("root"), Value::bytes(filled(root))}})})}}));
        };
        const Bytes b = description(p.contract);
        std::ofstream(dir.string() + ".lcnbd", std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
        own.contracts["intents_module"] = dir.string() + ".lcnbd";
        return session().renew(in, own);
    }
    std::string text(const std::string& name) const {
        const Bytes b = get(name);
        return std::string(b.begin(), b.end());
    }
    logos::ownrules::State told() const {
        const auto s = logos::ownrules::decodeState(get("own-changes-state.cbor"));
        assert(s);
        return *s;
    }
    // The deny rules of the held configuration that name this method's action, by the byte of their contract's root.
    std::string denies(const std::string& action) const {
        std::string out;
        const Value held = *logos::sdk::cbor::decode(get("daemon-config.cbor"));
        for (const Value& rule : held.find("policy")->find("rules")->items())
            for (const Value& scope : rule.find("scopes") ? rule.find("scopes")->items() : std::vector<Value>{}) {
                const Value *actions = scope.find("actions"), *instances = rule.find("subject")->find("instances");
                if (rule.find("kind")->text_view() != "deny" || !actions || actions->items().front().text_view() != action) continue;
                out += std::string(instances ? instances->items().front().text_view() : rule.find("subject")->find("modules")->items().front().text_view()) +
                       "@" + standin::Reader::rootIn(scope).substr(0, 2) + " ";
            }
        return out;
    }
    void byHand(const std::string& kind, const std::string& instance, std::uint8_t root) {
        Value c = *logos::sdk::cbor::decode(get("daemon-config.cbor"));
        std::string why;
        auto& rules = c.find_mut("policy")->find_mut("rules")->items();
        rules.push_back(*standin::Reader{}.gives({"policy", "add-rule", "--kind=" + kind, "--subject-instance=" + instance, "--action=discover",
                                                  "--contract=" + standin::Reader::root(root)}, &why));
        rules = DaemonConfigBuilder::sortCanonicalSet(std::move(rules));
        put("daemon-config.cbor", logos::sdk::cbor::encode(c));
    }
};

// own-changes, the shell's facts and the kept contracts, as they lie in the folder.
void theRulesOnDisk() {
    const auto lineFor = [](const std::string& instance, const std::string& contract) {
        return "policy add-rule --kind=deny --subject-instance=" + instance + " --action=discover --contract=" + contract;
    };
    OnDisk d;
    d.reader.emplace();
    d.renew(Package{});
    assert(!fs::exists(d.dir / "own-changes") && d.told().lasting == logos::ownrules::State::Lasting{} && d.told().taken == 0u);
    assert(fs::exists(logos::ownrules::contractFile(d.dir, standin::Reader::root(7))));

    // Given with logosctl, before an update that brings another contract: the line has the name that the contract had then,
    // so it is for the new one, and the former root stays denied.
    d.byHand("deny", "intents", 7);
    d.byHand("allow", "local_store", 7);
    auto r = d.renew(Package{.build = 2, .contract = 8});
    assert(r.refused.empty());
    assert(d.text("own-changes").find("\n" + lineFor("intents", "intents_module") + "\n") != std::string::npos);
    EQ(d.denies("discover"), std::string("intents_g2@07 intents_g2@08 "));
    EQ(d.told().taken, 1u);
    EQ(d.told().gone, 1u);
    EQ(std::count_if(r.said.begin(), r.said.end(), [](const std::string& s) { return s.find("own-changes") != std::string::npos; }), 2);
    r = d.renew(Package{.build = 2, .contract = 8});
    assert(r.said.empty() && d.told().taken == 0u && d.told().gone == 0u);
    EQ(d.denies("discover"), std::string("intents_g2@07 intents_g2@08 "));

    // A rule for an app that is gone: told when it becomes so, and not again.
    d.reader->calls.clear();
    const auto apps = logos::ownrules::encodeApps({{"chat", "1", std::string(96u, 'a'), false, {"chat_ui"}, {{"chat_ui", standin::Reader::root(9)}}}});
    d.put("known-apps.cbor", apps);
    d.put("known-contracts/" + standin::Reader::root(9) + ".lcnbd", Bytes{1});
    const std::string mine = "policy add-rule --kind=deny --subject-module=chat_ui --action=call --contract=chat_ui\n";
    d.put("own-changes", Bytes(mine.begin(), mine.end()));
    r = d.renew(Package{.build = 2, .contract = 8});
    assert(r.refused.empty() && r.said.size() == 1u && r.said[0].find("chat is not installed") != std::string::npos);
    EQ(d.told().lasting.apps.at("chat").stay, 1u);
    assert(d.told().denied == (std::map<std::string, std::set<std::string>>{{"chat_ui", {standin::Reader::root(9)}}}));
    r = d.renew(Package{.build = 3, .contract = 8});
    assert(r.refused.empty() && r.said.size() == 1u && r.said[0].find("Updated to") == 0u);
    EQ(d.told().lasting.apps.at("chat").stay, 1u);

    // What the reader notes about a new line is said once.
    const std::string byName = "policy add-rule --kind=deny --subject-instance=m-1-1 --action=call --contract=intents_module\n";
    d.put("own-changes", Bytes(byName.begin(), byName.end()));
    r = d.renew(Package{.build = 3, .contract = 8});
    assert(r.refused.empty() && r.said.size() == 1u && r.said[0].find("own-changes, line 1: the name m-1-1 is for this installation alone:\n  policy") == 0u);
    assert(d.renew(Package{.build = 3, .contract = 8}).said.empty() && d.told().controlled.empty());
    const std::string control = "policy add-rule --kind=allow --subject-instance=logosctl --scope=runtime-control --action=x --target-module=intents_module\n";
    d.put("own-changes", Bytes(control.begin(), control.end()));
    assert(d.renew(Package{.build = 3, .contract = 8}).refused.empty() && d.told().controlled == (std::map<std::string, bool>{{"intents_module", true}}));
    d.put("own-changes", Bytes(byName.begin(), byName.end()));
    assert(d.renew(Package{.build = 3, .contract = 8}).refused.empty());

    // Without a reader the file is not read, and that is said. A rule that somebody gave the session goes on as it stands.
    d.byHand("deny", "shell_g3", 8);
    d.reader.reset();
    r = d.renew(Package{.build = 4, .contract = 8});
    assert(r.refused.empty() && std::any_of(r.said.begin(), r.said.end(), [](const std::string& s) { return s.find("own-changes is not read") == 0u; }));
    EQ(d.denies("discover"), std::string("shell_g4@08 "));

    // The file changes while the start looks at it: the start asks again.
    OnDisk c;
    c.reader.emplace();
    c.renew(Package{});
    c.byHand("deny", "intents", 7);
    const Bytes held = c.get("daemon-config.cbor");
    c.reader->beforeAdd = [&c] { c.put("own-changes", Bytes{'#', '\n'}); };
    r = c.renew(Package{});
    assert(r.busy && c.text("own-changes") == "#\n" && c.get("daemon-config.cbor") == held);
    c.reader->beforeAdd = [] {};
    assert(c.renew(Package{}).refused.empty() && c.text("own-changes").find(lineFor("intents", "intents_module")) != std::string::npos);
}

// The shell takes the facts that it finds for this start's, so those of an earlier start are never beside other rules.
void factsThatCannotBeWritten() {
    const std::string facts = "own-changes-state.cbor", note = "own-changes, line 1: the name m-1-1 is for this installation alone";
    const auto has = [](const std::vector<std::string>& said, const std::string& words) {
        return std::count_if(said.begin(), said.end(), [&words](const std::string& s) { return s.find(words) == 0u; });
    };
    const auto prepared = [](OnDisk& d) {
        d.reader.emplace();
        d.renew(Package{});
        const std::string line = "policy add-rule --kind=deny --subject-instance=m-1-1 --action=call --contract=intents_module\n";
        d.put("own-changes", Bytes(line.begin(), line.end()));
    };
    OnDisk d;
    prepared(d);
    d.full = facts;
    auto r = d.renew(Package{.build = 2});
    assert(r.refused.empty() && !fs::exists(d.dir / facts));
    // What the start has to say of the rules is said all the same.
    assert(has(r.said, note) == 1 && has(r.said, "cannot write " + (d.dir / facts).string()) == 1);
    // The next one has nothing to set, and does not go on without them. What it has to say of a new line is said
    // nevertheless: the mark has that line by then, so no later start says it. The line gives the same rule in other words.
    const std::string again = "policy add-rule --kind=deny --action=call --subject-instance=m-1-1 --contract=intents_module\n";
    d.put("own-changes", Bytes(again.begin(), again.end()));
    const Bytes set = d.get("daemon-config.cbor");
    r = d.renew(Package{.build = 2});
    assert(r.refused == "cannot write " + (d.dir / facts).string() && has(r.said, note) == 1 && d.get("daemon-config.cbor") == set);
    d.full.clear();
    r = d.renew(Package{.build = 2});
    assert(r.refused.empty() && has(r.said, note) == 0 && fs::exists(d.dir / facts));

    // Nor does a start go on that cannot take the former ones away: nothing was set, and nothing is said of the rules.
    OnDisk k;
    prepared(k);
    const Bytes held = k.get("daemon-config.cbor"), mark = k.get("basecamp-mark.cbor");
    fs::remove(k.dir / facts);
    fs::create_directories(k.dir / facts / "in-the-way");
    r = k.renew(Package{.build = 2});
    assert(r.refused.find("cannot remove " + (k.dir / facts).string()) == 0u && !r.busy && r.said.empty());
    assert(k.get("daemon-config.cbor") == held && k.get("basecamp-mark.cbor") == mark && !fs::exists(k.dir / "basecamp-mark-next.cbor"));
    // What is in the way goes a moment later, as a scanner on Windows does.
    std::thread scanner([&k, &facts] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        fs::remove(k.dir / facts / "in-the-way");
    });
    r = k.renew(Package{.build = 2});
    scanner.join();
    assert(r.refused.empty() && k.told().denied.empty());
}

// A session with the app chat. `listed` writes the shell's list of the apps anew: the versions in their order, the last one
// is installed.
struct HasChat : OnDisk {
    const std::string old = standin::Reader::root(8);
    void listed(const std::vector<std::string>& roots) {
        std::vector<logos::ownrules::SeenApp> apps;
        for (std::size_t n = 1; n <= roots.size(); ++n)
            apps.push_back({"chat", std::to_string(n), std::string(96u, 'a'), n == roots.size(), {"chat_ui"}, {{"chat_ui", roots[n - 1u]}}});
        put("known-apps.cbor", logos::ownrules::encodeApps(apps));
    }
    // The first version, with the contract that a rule is for, and one that calls its own chat2, by this key. That one can say
    // that it is the first version too.
    void renamedSince(char key, const std::string& other, const char* version = "2") {
        const auto app = [](const char* version, char by, bool there, const char* name, const std::string& root) {
            return logos::ownrules::SeenApp{"chat", version, std::string(96u, by), there, {name}, {{name, root}}};
        };
        put("known-apps.cbor", logos::ownrules::encodeApps({app("1", 'a', false, "chat_ui", old), app(version, key, true, "chat2", other)}));
        put("known-contracts/" + other + ".lcnbd", Bytes{1});
        installed(version);
        shown.replace(shown.find("chat_ui"), 7u, "chat2");
    }
    // The second version with the name that the first one had, and another module.
    void withBoth(const std::string& other) {
        const auto app = [this](const char* version, bool there, std::vector<std::string> modules) {
            return logos::ownrules::SeenApp{"chat", version, std::string(96u, 'a'), there, std::move(modules), {{"chat_ui", old}}};
        };
        put("known-apps.cbor", logos::ownrules::encodeApps({app("1", false, {"chat_ui"}), app("2", true, {"chat_ui", "chat2"})}));
        put("known-contracts/" + other + ".lcnbd", Bytes{1});
        installed("2");
    }
    // The person's rule: a line of the file, or with logosctl where nothing reads that.
    void rule(const std::string& line) {
        if (reader) return put("own-changes", Bytes(line.begin(), line.end()));
        Value c = *logos::sdk::cbor::decode(get("daemon-config.cbor"));
        without = get("daemon-config.cbor");
        std::vector<std::string> words;
        std::stringstream in(line);
        for (std::string w; in >> w;) words.push_back(w == "--contract=intents_module" ? "--contract=" + standin::Reader::root(7) : w);
        std::string why;
        auto& rules = c.find_mut("policy")->find_mut("rules")->items();
        rules.push_back(*standin::Reader{}.gives(words, &why));
        rules = DaemonConfigBuilder::sortCanonicalSet(std::move(rules));
        put("daemon-config.cbor", logos::sdk::cbor::encode(c));
    }
    void noRule() {
        if (reader) return put("own-changes", Bytes{'#', '\n'});
        // As logosctl leaves it: the rules that Basecamp's own package wrote.
        Value c = *logos::sdk::cbor::decode(get("daemon-config.cbor"));
        const Value before = *logos::sdk::cbor::decode(without);
        std::erase_if(c.find_mut("policy")->find_mut("rules")->items(), [&before](const Value& rule) {
            const auto& all = before.find("policy")->find("rules")->items();
            return rule.find("kind")->text_view() == "deny" && std::none_of(all.begin(), all.end(), [&rule](const Value& r) { return r == rule; });
        });
        put("daemon-config.cbor", logos::sdk::cbor::encode(c));
    }
    Bytes without;
    void installed(const std::string& version) {
        shown = R"({"result":{"instances":[{"instance":"m-1-7","module":"chat_ui","package":{"package":"chat","version":")" + version +
                R"("},"providers":[],"permission_settings":null,"configuration":null}]}})";
    }
    static std::ptrdiff_t notCovered(const RenewSession::Outcome& r) {
        return std::count_if(r.said.begin(), r.said.end(), [](const std::string& s) { return s.find("chat does not open") == 0u; });
    }
};

// Its contract is denied to the shell.
struct WithChat : HasChat {
    const std::string unread = standin::Reader::root(9);
    WithChat() {
        reader.emplace();
        renew(Package{});
        listed({old});
        put("known-contracts/" + old + ".lcnbd", Bytes{1});
        installed("1");
        rule("deny");
        const auto r = renew(Package{});
        assert(r.refused.empty() && notCovered(r) == 0 && told().denied.at("chat_ui") == std::set<std::string>{old} && told().follow);
    }
    void rule(const std::string& kind) {
        const std::string line = "policy add-rule --kind=" + kind + " --subject-instance=shell --action=call --contract=chat_ui\n";
        put("own-changes", Bytes(line.begin(), line.end()));
    }
};

// An app that was there before, with a version of its contract that nobody can read.
void anAppThatNoRuleCovers() {
    // The list was lost and made anew: it has the new version alone, so the name in the line is one that the reader does
    // not know. The app is told nevertheless, at each start.
    WithChat d;
    d.listed({d.unread});
    for (int n = 0; n < 2; ++n) {
        const auto r = d.renew(Package{});
        assert(r.refused.empty() && WithChat::notCovered(r) == 1 && d.told().denied.at("chat_ui") == std::set<std::string>{d.old});
    }
}

// Windows, until the reader is there: nobody makes a rule for another version of the contract. The app stays closed over
// every start while the rule is there, also where the contract's description can be read.
void aDenyForAnotherVersion() {
    using Roots = std::set<std::string>;
    const std::string next = standin::Reader::root(9);
    HasChat d;
    d.renew(Package{});
    d.listed({d.old});
    d.put("known-contracts/" + d.old + ".lcnbd", Bytes{1});
    d.installed("1");
    d.byHand("deny", "shell", 8);
    auto r = d.renew(Package{});
    assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.at("chat_ui") == Roots{d.old} && !d.told().follow);

    d.listed({d.old, next});
    d.put("known-contracts/" + next + ".lcnbd", Bytes{1});
    d.installed("2");
    for (std::uint8_t build = 1; build < 4u; ++build)
        for (int again = 0; again < 2; ++again) {
            r = d.renew(Package{.build = build});
            assert(r.refused.empty() && HasChat::notCovered(r) == 1 && d.told().denied.at("chat_ui") == Roots{d.old});
            EQ(d.denies("discover"), "shell" + (build == 1u ? "" : "_g" + std::to_string(build)) + "@08 ");
            assert(std::any_of(r.said.begin(), r.said.end(), [&next](const std::string& s) { return s.find("(--contract=" + next + ")") != std::string::npos; }));
        }
    // The two ways that the words name. Given again for this version: it opens, with both rules.
    const Bytes one = d.get("daemon-config.cbor");
    d.byHand("deny", "shell_g3", 9);
    r = d.renew(Package{.build = 3});
    assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.at("chat_ui") == Roots({d.old, next}));
    EQ(d.denies("discover"), std::string("shell_g3@08 shell_g3@09 "));
    // Taken out.
    Value c = *logos::sdk::cbor::decode(one);
    std::erase_if(c.find_mut("policy")->find_mut("rules")->items(), [](const Value& rule) {
        const Value* actions = rule.find("scopes") ? rule.find("scopes")->items().front().find("actions") : nullptr;
        return rule.find("kind")->text_view() == "deny" && actions && actions->items().front().text_view() == "discover";
    });
    d.put("daemon-config.cbor", logos::sdk::cbor::encode(c));
    r = d.renew(Package{.build = 3});
    assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.empty() && d.denies("discover").empty());
}

// The new version calls its contract something else. No rule is for that name, so without a word it would open.
void aDenyForAnotherName() {
    const std::string next = standin::Reader::root(9);
    const auto says = [](const RenewSession::Outcome& r, const std::string& what) {
        return std::any_of(r.said.begin(), r.said.end(), [&what](const std::string& s) { return s.find(what) != std::string::npos; });
    };
    for (const bool withReader : {true, false}) {
        HasChat d;
        if (withReader) d.reader.emplace();
        d.renew(Package{});
        d.listed({d.old});
        d.put("known-contracts/" + d.old + ".lcnbd", Bytes{1});
        d.installed("1");
        const auto line = [](const std::string& contract) {
            const std::string text = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=" + contract + "\n";
            return Bytes(text.begin(), text.end());
        };
        if (withReader) d.put("own-changes", line("chat_ui"));
        else d.byHand("deny", "shell", 8);
        auto r = d.renew(Package{});
        assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().rules.count("chat_ui") == 1u);

        d.renamedSince('a', next);
        for (std::uint8_t build = 1; build < 4u; ++build)
            for (int again = 0; again < 2; ++again) {
                r = d.renew(Package{.build = build});
                assert(r.refused.empty() && HasChat::notCovered(r) == 1 && d.told().denied.count("chat_ui") == 1u && d.told().denied.count("chat2") == 0u);
                assert(says(r, "your rules for the contract chat_ui are") && says(r, "none of that name, but these: chat2."));
                assert(says(r, withReader ? "The first of them:\n  policy add-rule --kind=deny" : "The first of them:\n  {\"kind\":\"deny\""));
                assert(says(r, "\nSuch a rule is for the contract or module that it names"));
                EQ(d.told().rules.at("chat_ui").substr(0, 6), std::string(withReader ? "policy" : "{\"kind"));
            }
        // Another publisher's app of that package.
        d.renamedSince('b', next);
        assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 0);
        // It came again under the version text of the former one.
        d.renamedSince('a', next, "1");
        assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 1);
        // The very contract under another name: the rule has its root and goes on, by the former name and by the new one.
        d.renamedSince('a', d.old);
        r = d.renew(Package{.build = 3});
        assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.at("chat_ui").count(d.old) == 1u);
        if (withReader) {
            d.put("own-changes", line("chat2"));
            r = d.renew(Package{.build = 3});
            assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.at("chat2").count(d.old) == 1u);
            d.put("own-changes", line("chat_ui"));
        }
        d.renamedSince('a', next);
        assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 1);
        // The former version left the list. Basecamp starts and says that the rule has no app.
        const Bytes list = d.get("known-apps.cbor");
        auto apps = *logos::ownrules::decodeApps(list);
        apps.erase(apps.begin());
        d.put("known-apps.cbor", logos::ownrules::encodeApps(apps));
        r = d.renew(Package{.build = 3});
        const auto facts = d.told();
        assert(r.refused.empty() && HasChat::notCovered(r) == 0);
        if (withReader) assert(facts.lasting.asBefore == 1u && says(r, "What it gave last still holds: policy add-rule"));
        else assert(facts.lasting.unmatched == 1u && says(r, "forbids something about the contract " + d.old));
        d.put("known-apps.cbor", list);
        assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 1);
        // The line is changed, and it holds for the new name.
        if (!withReader) continue;
        d.put("own-changes", line("chat2"));
        r = d.renew(Package{.build = 3});
        assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.at("chat2") == std::set<std::string>{next});
        d.put("own-changes", Bytes{'#', '\n'});
        r = d.renew(Package{.build = 3});
        assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().denied.empty() && d.told().rules.empty());
    }
    // What is too long for the facts is in the log all the same.
    HasChat d;
    d.reader.emplace();
    d.renew(Package{});
    d.listed({d.old});
    d.put("known-contracts/" + d.old + ".lcnbd", Bytes{1});
    d.installed("1");
    const std::string tooLong = "policy add-rule --kind=deny --subject-instance=shell --action=" + std::string(logos::ownrules::kLongestRule, 'x') + " --contract=chat_ui\n";
    d.put("own-changes", Bytes(tooLong.begin(), tooLong.end()));
    assert(d.renew(Package{}).refused.empty());
    d.renamedSince('a', next);
    const auto r = d.renew(Package{});
    assert(HasChat::notCovered(r) == 1 && d.told().rules.empty() && d.told().denied.count("chat_ui") == 1u && says(r, "xxx --contract=chat_ui"));
}

// The same where a rule names the module: who asks, who is asked, and what is started or controlled. A deny has no other place.
void aDenyThatNamesAModule() {
    const std::string next = standin::Reader::root(9);
    const auto says = [](const RenewSession::Outcome& r, const std::string& what) {
        return std::count_if(r.said.begin(), r.said.end(), [&what](const std::string& s) { return s.find(what) != std::string::npos; });
    };
    struct Row {
        std::string rule, forAll;   // the line, and the one for every module of the app. None is for what the app provides
    };
    const std::vector<Row> rows{
        {"--subject-module=chat_ui --action=call --contract=intents_module", "--subject-package=chat --action=call --contract=intents_module"},
        {"--subject-instance=shell --action=call --contract=intents_module --provider-module=chat_ui", ""},
        {"--subject-instance=shell --scope=module-execution --action=start --target-module=chat_ui",
         "--subject-instance=shell --scope=module-execution --action=start --target-package=chat"},
        {"--subject-instance=shell --scope=runtime-control --method=stop_module --target-module=chat_ui", ""},
    };
    // What gives the app something, or somebody something over it, takes that away when the name is gone. It holds nothing back.
    const std::vector<std::string> allows{
        "--kind=allow --subject-module=chat_ui --action=call --contract=intents_module",
        "--kind=allow --subject-instance=shell --scope=module-execution --action=start --target-module=chat_ui",
        "--kind=issue --subject-instance=shell --action=call --contract=intents_module --recipient-module=chat_ui",
    };
    const std::string start = "policy add-rule ";
    for (const bool withReader : {true, false}) {
        const auto prepared = [&](HasChat& d, const std::string& rule) {
            if (withReader) d.reader.emplace();
            d.renew(Package{});
            d.listed({d.old});
            d.put("known-contracts/" + d.old + ".lcnbd", Bytes{1});
            d.installed("1");
            d.rule(rule);
            const auto r = d.renew(Package{});
            assert(r.refused.empty() && HasChat::notCovered(r) == 0);
        };
        for (const Row& row : rows) {
            HasChat d;
            prepared(d, start + "--kind=deny " + row.rule);
            assert(d.told().modules.size() == 1u && d.told().modules[0].module == "chat_ui" && d.told().lasting.unmatched == 0u);
            d.renamedSince('a', next);
            for (std::uint8_t build = 1; build < 4u; ++build)
                for (int again = 0; again < 2; ++again) {
                    const auto r = d.renew(Package{.build = build});
                    assert(r.refused.empty() && HasChat::notCovered(r) == 1 && d.told().modules.size() == 1u);
                    assert(says(r, "your rules for the module chat_ui are") == 1 && says(r, "none of that name, but these: chat2.") == 1);
                    assert(says(r, withReader ? "The first of them:\n  " + start + "--kind=deny " + row.rule : "The first of them:\n  {\"kind\":\"deny\"") == 1);
                    const bool line = withReader && !row.forAll.empty();
                    assert(says(r, "every module of the app, whatever it is called") == (line ? 1 : 0) && says(r, "Such a rule is for the") == (line ? 0 : 1));
                    assert(!line || says(r, "too:\n  " + start + "--kind=deny " + row.forAll) == 1);
                }
            // A version that has the former name again, and one more.
            d.withBoth(next);
            assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 0);
            d.renamedSince('b', next);   // another publisher's
            assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 0);
            d.renamedSince('a', next);
            assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 1);
            // Changed to the line for the package, and taken out.
            if (withReader && !row.forAll.empty()) {
                d.rule(start + "--kind=deny " + row.forAll);
                const auto r = d.renew(Package{.build = 3});
                assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().modules.empty());
                d.rule(start + "--kind=deny " + row.rule);
                assert(HasChat::notCovered(d.renew(Package{.build = 3})) == 1);
            }
            d.noRule();
            const auto r = d.renew(Package{.build = 3});
            assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().modules.empty());
        }
        for (const std::string& allow : allows) {
            if (!withReader) break;   // without one no rule that allows something goes on
            HasChat d;
            prepared(d, start + allow);
            d.renamedSince('a', next);
            const auto r = d.renew(Package{});
            assert(r.refused.empty() && HasChat::notCovered(r) == 0 && d.told().modules.empty());
        }
        // A module of Basecamp's own is no app's.
        HasChat own;
        prepared(own, start + "--kind=deny --subject-module=intents_module --scope=runtime-control --method=stop_module --target-module=intents_module");
        assert(own.told().modules.empty() && own.told().lasting.unmatched == 0u);
    }
    // Nobody knows which app had the module: without a reader the start says so, as for a contract.
    HasChat d;
    d.renew(Package{});
    d.listed({next});
    d.installed("1");
    d.rule(start + "--kind=deny --subject-module=talk --action=call --contract=intents_module");
    const auto r = d.renew(Package{});
    assert(r.refused.empty() && d.told().lasting.unmatched == 1u && says(r, "forbids something about the module talk, which Logos Basecamp finds in none") == 1);
    d.put("known-apps.cbor", Bytes{1});
    const auto unread = d.renew(Package{});
    assert(unread.refused.find("The list of this session's apps is not used") == 0u && unread.refused.find("(module talk)") != std::string::npos);
    fs::remove(d.dir / "known-apps.cbor");
    // Without the facts the shell would open such an app, so the start needs them.
    d.full = "own-changes-state.cbor";
    EQ(d.renew(Package{.build = 2}).refused, "cannot write " + (d.dir / d.full).string() +
                                                 ". Without it an app that one of your own rules forbids could open (module talk)");
}

// The same, where the list of the apps does not have the version that the rule is for. Then nobody can tell which app it is,
// and the person hears of it at each start. Where the list is there and cannot be used, the session does not start.
void aDenyThatMatchesNoApp() {
    const auto told = [](const RenewSession::Outcome& r, const std::string& what) {
        return std::count_if(r.said.begin(), r.said.end(), [&what](const std::string& s) { return s.find(what) != std::string::npos; });
    };
    HasChat d;
    d.renew(Package{});
    d.listed({d.old});
    d.installed("1");
    d.byHand("deny", "shell", 8);
    auto r = d.renew(Package{});
    const std::string theRule = "forbids something about the contract " + d.old;
    assert(r.refused.empty() && told(r, theRule) == 0 && d.told().lasting.unmatched == 0u);

    d.listed({standin::Reader::root(9)});
    for (int again = 0; again < 2; ++again) {
        r = d.renew(Package{});
        assert(r.refused.empty() && told(r, theRule + ", which Logos Basecamp finds in none of the apps") == 1 &&
               told(r, "not in the list stays closed:\n  {\"kind\":\"deny\"") == 1);
        assert(d.told().lasting.unmatched == 1u && d.told().denied.empty());
    }
    fs::remove(d.dir / "known-apps.cbor");
    r = d.renew(Package{});
    assert(r.refused.empty() && told(r, "the list of this session's apps is not there") == 1 && d.told().lasting.unmatched == 1u);

    const std::vector<std::pair<std::function<void()>, std::string>> faults = {
        {[&d] { d.put("known-apps.cbor", Bytes{1}); }, "has another form"},
        {[&d] { d.put("known-apps.cbor", Bytes(logos::ownrules::kMostListBytes + 1u)); }, "large"},
#if !defined(_WIN32)
        {[&d] {
             d.listed({d.old});
             fs::permissions(d.dir / "known-apps.cbor", fs::perms::others_write, fs::perm_options::add);
         },
         "changed by others"},
#endif
    };
    for (const auto& [make, words] : faults) {
        make();
        const Bytes config = d.get("daemon-config.cbor"), mark = d.get("basecamp-mark.cbor"), facts = d.get("own-changes-state.cbor");
        r = d.renew(Package{.build = 2});
        assert(!r.busy && r.refused.find("known-apps.cbor") != std::string::npos && r.refused.find(words) != std::string::npos);
        assert(r.refused.find("(contract " + d.old + ")") != std::string::npos && r.refused.find("with logosctl") != std::string::npos);
        assert(d.get("daemon-config.cbor") == config && d.get("basecamp-mark.cbor") == mark && d.get("own-changes-state.cbor") == facts);
    }
    // As the message says: without the list it starts.
    fs::remove(d.dir / "known-apps.cbor");
    assert(d.renew(Package{.build = 2}).refused.empty());

    // With a reader too: a line that has the contract by its root. One that has the name follows, so it always has a match.
    HasChat e;
    e.reader.emplace();
    e.renew(Package{});
    const auto write = [&e](const std::string& contract) {
        const std::string line = "policy add-rule --kind=deny --subject-instance=shell --action=call --contract=" + contract + "\n";
        e.put("own-changes", Bytes(line.begin(), line.end()));
    };
    write(e.old);
    r = e.renew(Package{});
    assert(r.refused.empty() && told(r, theRule) == 1 && e.told().lasting.unmatched == 1u);
    e.listed({e.old});
    e.installed("1");
    r = e.renew(Package{});
    assert(r.refused.empty() && told(r, theRule) == 0 && e.told().lasting.unmatched == 0u);
    assert(e.told().denied == (std::map<std::string, std::set<std::string>>{{"chat_ui", {e.old}}}));
    write("intents_module");
    for (const std::uint8_t contract : {7, 8}) {   // also when Basecamp's own contract has another version since
        r = e.renew(Package{.build = contract, .contract = contract});
        assert(r.refused.empty() && told(r, "forbids something about the contract") == 0 && e.told().lasting.unmatched == 0u);
    }

    // Without such a rule the list is made anew by the shell, and nobody waits: also where one is for a part of Basecamp's.
    HasChat other;
    other.renew(Package{});
    other.byHand("deny", "shell", 7);
    other.put("known-apps.cbor", Bytes{1});
    r = other.renew(Package{});
    assert(r.refused.empty() && told(r, "forbids something about the contract") == 0 && other.told().lasting.unmatched == 0u);
}

// Without the facts an app opens that was installed before, whatever version it has by now. So where a rule forbids
// something about an app's contract, no start goes on without them. It does not matter what the launcher knows of the apps.
void aDenyNeedsTheFacts() {
    const std::string facts = "own-changes-state.cbor";
    const std::vector<std::function<void(WithChat&)>> states = {
        [](WithChat&) {},
        [](WithChat& d) { d.listed({d.unread}); },
        [](WithChat& d) { fs::remove(d.dir / "known-apps.cbor"); },   // the shell makes it anew in this run
        [](WithChat& d) { d.installed("2"); },                        // updated after the shell's last look
        [](WithChat& d) { d.shown = R"({"result":{"instances":[]}})"; },   // installed, and never set up
        [](WithChat& d) {   // both, so the launcher knows of no app at all
            fs::remove(d.dir / "known-apps.cbor");
            d.shown = R"({"result":{"instances":[]}})";
        },
    };
    for (const auto& state : states) {
        WithChat d;
        state(d);
        d.full = facts;
        auto r = d.renew(Package{.build = 2});
        assert(!r.busy && !fs::exists(d.dir / facts));
        EQ(r.refused, "cannot write " + (d.dir / facts).string() + ". Without it an app that one of your own rules forbids could open (contract chat_ui)");
        // It says all that it has to say, since no later start does.
        assert(std::any_of(r.said.begin(), r.said.end(), [](const std::string& s) { return s.find("Updated to") == 0u; }));
        // Nor do the next ones go on, as long as that is so. The one that can write them sets nothing more.
        const Bytes set = d.get("daemon-config.cbor");
        EQ(d.renew(Package{.build = 2}).refused, "cannot write " + (d.dir / facts).string());
        d.full.clear();
        r = d.renew(Package{.build = 2});
        assert(r.refused.empty() && d.get("daemon-config.cbor") == set && d.told().denied.at("chat_ui") == std::set<std::string>{d.old});
    }
    // Nothing is forbidden, or only something about a part of Basecamp's: the shell holds nothing by the facts.
    for (const bool allowed : {true, false}) {
        WithChat d;
        if (allowed) d.rule("allow");
        else fs::remove(d.dir / "own-changes");
        d.full = facts;
        const auto r = d.renew(Package{.build = 2});
        assert(r.refused.empty() && !fs::exists(d.dir / facts));
        assert(std::count(r.said.begin(), r.said.end(), "cannot write " + (d.dir / facts).string()) == 1);
    }
}

// Wherever a start ends: no logosd runs without the deny, it is written down once, and the shell's facts are those of the
// rules that run.
void anEndAmongTheRules() {
    const Package two{.build = 2, .contract = 8};
    const auto prepared = [](OnDisk& d) {
        d.reader.emplace();
        d.renew(Package{});
        d.byHand("deny", "intents", 7);
        d.step = 0;
        return d.get("daemon-config.cbor");
    };
    int steps = 0;
    {
        OnDisk d;
        prepared(d);
        assert(d.renew(two).refused.empty());
        steps = d.step;
    }
    assert(steps > 5);
    for (int end = 0; end < steps; ++end) {
        OnDisk d;
        const Bytes held = prepared(d);
        d.end = end;
        try {
            d.renew(two);
            assert(false);
        } catch (const OnDisk::End&) {
        }
        d.end = -1;
        assert(!d.denies("discover").empty());   // in the old configuration or in the new one
        assert(!fs::exists(d.dir / "own-changes-state.cbor") || d.get("daemon-config.cbor") == held);   // no facts beside other rules
        assert(d.renew(two).refused.empty());
        EQ(d.denies("discover"), std::string("intents_g2@07 intents_g2@08 "));
        const std::string file = d.text("own-changes"), line = "--kind=deny --subject-instance=intents --action=discover";
        assert(file.find(line) != std::string::npos && file.find(line) == file.rfind(line));
        assert(d.told().lasting == logos::ownrules::State::Lasting{} && !fs::exists(d.dir / "basecamp-one-rule.cbor"));
    }
}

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
    assert(steps == 4);   // the mark beside, the configuration for logosctl, logosctl, what the shell is told of the rules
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
        assert(set == (end >= 2));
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
    const char* const why = "NOT_READY: the transfer source is hosted and its restart lock is missing";
    // A version that never came up itself does not help, and is not named: also not at the next try.
    for (int i = 0; i < 2; ++i) {
        const std::string said = d.session().goBack(why);
        assert(said.find("did not finish") != std::string::npos && said.find("once more") == std::string::npos);
        assert(d.get("daemon-config.cbor") == renewed);
        assert(d.renew(three).refused.empty());
    }
    d.session().goBack("");
    d.session().answered();
    assert(d.renew(three).refused.empty());
    assert(d.session().goBack(why).find("(2) once more") != std::string::npos);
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
    aBuiltInThatIsNowStarted();
    threePackagesInARow();
    onlyWhatChangedIsRenewed();
    anUpdateThatDidNotFinish();
    aRenamingThatIsOwed();
    whenTheDirectoriesDoNotFit();
    aBuiltInThatIsMissingForAWhile();
    whatIsThePersonsStays();
    whatAPersonSetOnABuiltIn();
    whatNoLongerFits();
    whatAnInstanceWasMadeWith();
    whenTheSettingsCannotBeRead();
    namesInAValue();
    aValueThatNoStartTakes();
    thePersonsOwnRules();
    rulesThatSomebodyGaveTheSession();
    theRulesOfASessionWithoutAMark();
    aRuleThatIsKeptByItsRoot();
    aRuleThatLogosdRefuses();
    anAppWhoseContractNobodyCanRead();
    withoutAReader();
    theProvidersOfFormerInstances();
    whatTheReaderSays();
    aSessionWithoutAMark();
    whatIsRefused();
    theWayBack();
    whosePackageItIs();
    theMark();
    theListOfStates();
    anEndAfterEachStep();
    theWayBackOnDisk();
    theRulesOnDisk();
    factsThatCannotBeWritten();
    anAppThatNoRuleCovers();
    aDenyForAnotherVersion();
    aDenyForAnotherName();
    aDenyThatNamesAModule();
    aDenyThatMatchesNoApp();
    aDenyNeedsTheFacts();
    anEndAmongTheRules();
    aSessionInUse();
    std::cout << "tst_session_renewal: ALL PASSED\n";
}
