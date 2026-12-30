#include "SessionRenewal.h"

#include "Json.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace logos::launcher {

using logos::builtin::InstanceNames;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

constexpr std::string_view kMarkFormat = "logos-basecamp.session-mark.v1";

std::string textOf(const Value* v) {
    return v && v->is(Kind::Text) ? std::string(v->text_view()) : std::string();
}
Bytes bytesOf(const Value* v) {
    return v && v->is(Kind::Bytes) ? Bytes(v->data().begin(), v->data().end()) : Bytes();
}
const std::vector<Value>& itemsOf(const Value* v) {
    static const std::vector<Value> none;
    return v && v->is(Kind::Array) ? v->items() : none;
}
void erase(Value& map, std::string_view key) {
    std::erase_if(map.entries(), [key](const Entry& e) { return e.key.is(Kind::Text) && e.key.text_view() == key; });
}
void set(Value& map, std::string_view key, Value value) {
    if (Value* there = map.find_mut(key)) *there = std::move(value);
    else map.entries().push_back(Entry{Value::text(key), std::move(value)});
}

Value namesValue(const InstanceNames& names) {
    std::vector<Value> all;
    for (const auto& n : names.all()) {
        std::vector<Value> former;
        for (const auto& f : n.former) {
            std::vector<Value> providers;
            for (const auto& p : f.providers)
                providers.push_back(Value::map({Entry{Value::text("contract"), Value::bytes(std::span(p.contract))},
                                                Entry{Value::text("provider"), Value::text(p.id)}}));
            former.push_back(Value::map({Entry{Value::text("instance"), Value::text(f.instance)},
                                         Entry{Value::text("providers"), Value::array(std::move(providers))}}));
        }
        all.push_back(Value::map({Entry{Value::text("first"), Value::text(n.first)},
                                  Entry{Value::text("former"), Value::array(std::move(former))},
                                  Entry{Value::text("present"), Value::text(n.present)}}));
    }
    return Value::array(std::move(all));
}

std::optional<InstanceNames> namesFrom(const Value* v) {
    if (!v || !v->is(Kind::Array)) return std::nullopt;
    std::vector<InstanceNames::Named> all;
    for (const Value& item : v->items()) {
        InstanceNames::Named n{textOf(item.find("first")), textOf(item.find("present")), {}};
        if (n.first.empty()) return std::nullopt;
        for (const Value& f : itemsOf(item.find("former"))) {
            InstanceNames::Former former{textOf(f.find("instance")), {}};
            if (former.instance.empty()) return std::nullopt;
            for (const Value& p : itemsOf(f.find("providers"))) {
                const Bytes contract = bytesOf(p.find("contract"));
                InstanceNames::Provider provider{{}, textOf(p.find("provider"))};
                if (contract.size() != provider.contract.size() || provider.id.empty()) return std::nullopt;
                std::copy(contract.begin(), contract.end(), provider.contract.begin());
                former.providers.push_back(std::move(provider));
            }
            n.former.push_back(std::move(former));
        }
        all.push_back(std::move(n));
    }
    return InstanceNames(std::move(all));
}

const Value* moduleOf(const Value& config, std::string_view instance) {
    for (const Value& m : itemsOf(config.find("modules")))
        if (textOf(m.find("instance")) == instance) return &m;
    return nullptr;
}

Value* moduleIn(Value& config, std::string_view instance) {
    Value* modules = config.find_mut("modules");
    if (modules)
        for (Value& m : modules->items())
            if (textOf(m.find("instance")) == instance) return &m;
    return nullptr;
}

// What a person can set on a built-in, one by one: the keys of its configuration, or its permissions.
using Settings = std::map<std::string, Bytes>;

Settings keysOf(const Bytes& configuration) {
    Settings out;
    const auto v = logos::sdk::cbor::decode(configuration);
    if (v && v->is(Kind::Map))
        for (const Entry& e : v->entries()) out[textOf(&e.key)] = logos::sdk::cbor::encode(e.value);
    return out;
}
Settings configurationIn(const Value& config, std::string_view instance) {
    const Value* m = moduleOf(config, instance);
    return m ? keysOf(bytesOf(m->find("provisioned_configuration"))) : Settings{};
}
// With logosd's own rule for a module that the file does not name (its `permissionsOf`).
Settings permissionsIn(const Value& config, std::string_view instance) {
    const Value* m = moduleOf(config, instance);
    if (!m) return {};
    const Value *permissions = config.find("permissions"), *ofModule = nullptr, *own = nullptr;
    for (const Value& e : itemsOf(permissions ? permissions->find("initial") : nullptr)) {
        if (textOf(e.find("module")) != textOf(m->find("module"))) continue;
        if (!e.find("instance")) ofModule = &e;
        else if (textOf(e.find("instance")) == instance) own = &e;
    }
    Settings out;
    if (const Value* entry = own ? own : ofModule) {
        for (const Value& p : itemsOf(entry->find("permissions"))) out[textOf(p.find("permission"))] = bytesOf(p.find("constraints"));
    } else {
        const Value* implementation = m->find("implementation");
        if (!implementation || textOf(implementation->find("placement")) != "sandbox") out["logos-core-nim.host-ambient"] = {0xA0u};
    }
    return out;
}

void addDifference(std::vector<PersonsSetting>& out, const std::string& builtIn, bool permission, const Settings& now,
                   const Settings& package) {
    for (const auto& [name, value] : now)
        if (const auto it = package.find(name); it == package.end() || it->second != value)
            out.push_back({builtIn, permission, name, value});
    for (const auto& [name, value] : package)
        if (now.count(name) == 0u) out.push_back({builtIn, permission, name, std::nullopt});
}

// The keys of the built-ins' configurations that take an instance (intents_config, app_ui_config and pm_ui_config).
bool takesInstance(std::string_view key) {
    return key == "presenter" || key == "confirm_requesters" || key == "requesters" || key == "intents" ||
           key == "package_manager" || key == "provider";
}

// A value names the built-ins as they were called when it was set. The same text under any other key is no name.
void renameBuiltIns(Value& v, const std::map<std::string, std::string>& now, bool instance) {
    if (instance && v.is(Kind::Text))
        if (const auto it = now.find(std::string(v.text_view())); it != now.end()) v = Value::text(it->second);
    for (Value& item : v.items()) renameBuiltIns(item, now, instance);
    for (Entry& e : v.entries()) renameBuiltIns(e.value, now, e.key.is(Kind::Text) && takesInstance(e.key.text_view()));
}

// False: this package has nothing that it could be set on.
bool apply(Value& config, const InstanceNames& names, const PersonsSetting& s) {
    const std::string instance = names.present(s.builtIn);
    Value* m = moduleIn(config, instance);
    if (!m || (!s.permission && !m->find("configuration"))) return false;
    Settings all = s.permission ? permissionsIn(config, instance) : configurationIn(config, instance);
    const Settings before = all;
    if (s.value) all[s.name] = *s.value;
    else all.erase(s.name);
    if (!s.permission && s.value) {
        std::map<std::string, std::string> now;
        for (const auto& n : names.all())
            for (const auto& f : n.former)
                if (!n.present.empty()) now[f.instance] = n.present;
        auto value = logos::sdk::cbor::decode(*s.value);
        if (!value) return false;
        renameBuiltIns(*value, now, takesInstance(s.name));
        all[s.name] = logos::sdk::cbor::encode(*value);
    }
    if (all == before) return true;
    if (!s.permission) {
        std::vector<Entry> entries;
        for (const auto& [key, value] : all) entries.push_back(Entry{Value::text(key), *logos::sdk::cbor::decode(value)});
        set(*m, "provisioned_configuration", Value::bytes(logos::sdk::cbor::encode(Value::map(std::move(entries)))));
        return true;
    }
    std::vector<Value> list;
    for (const auto& [permission, constraints] : all)
        list.push_back(Value::map({Entry{Value::text("constraints"), Value::bytes(constraints)},
                                   Entry{Value::text("permission"), Value::text(permission)}}));
    Value entry = Value::map({Entry{Value::text("instance"), Value::text(instance)},
                              Entry{Value::text("module"), Value::text(textOf(m->find("module")))},
                              Entry{Value::text("permissions"), Value::array(std::move(list))}});
    if (!config.find("permissions")) set(config, "permissions", Value::map({}));
    Value& permissions = *config.find_mut("permissions");
    if (!permissions.find("initial")) set(permissions, "initial", Value::array({}));
    std::vector<Value>& initial = permissions.find_mut("initial")->items();
    std::erase_if(initial, [&instance](const Value& e) { return textOf(e.find("instance")) == instance; });
    initial.push_back(std::move(entry));
    return true;
}

// What the Runtime keeps of a declaration and compares: all of it but where the file lies, what it is provisioned with
// and the reasons that go with permissions (the core's `factBytes`).
Bytes factsOf(const Value& entry) {
    Value facts = entry;
    erase(facts, "provisioned_configuration");
    if (Value* implementation = facts.find_mut("implementation"))
        if (Value* artifact = implementation->find_mut("artifact")) erase(*artifact, "local_path");
    if (Value* permissions = facts.find_mut("requested_permissions"))
        for (Value& p : permissions->items()) erase(p, "reason");
    return logos::sdk::cbor::encode(facts);
}

// The successor of `present`: `intents`, `intents_g2`, `intents_g3`. A name that was used once never returns.
std::string nextName(const std::string& first, const std::string& present, const std::set<std::string>& used) {
    std::uint64_t n = 2u;
    if (const std::string stem = first + "_g"; present.compare(0, stem.size(), stem) == 0) {
        std::uint64_t held = 0u;
        for (const char c : present.substr(stem.size())) held = c >= '0' && c <= '9' && held < 1000000u ? held * 10u + (c - '0') : 0u;
        n = held + 1u;
    }
    while (used.count(first + "_g" + std::to_string(n)) != 0u) ++n;
    return first + "_g" + std::to_string(n);
}

// An instance that a person's own setting names, by the name that it has now.
void renameInstances(Value& v, const std::map<std::string, std::string>& now) {
    for (Value& item : v.items()) renameInstances(item, now);
    for (Entry& e : v.entries()) {
        const std::string_view key = e.key.is(Kind::Text) ? e.key.text_view() : std::string_view();
        if (e.value.is(Kind::Text) && (key == "instance" || key == "prerequisite" || key == "dependent")) {
            if (const auto it = now.find(std::string(e.value.text_view())); it != now.end()) e.value = Value::text(it->second);
        } else {
            renameInstances(e.value, now);
        }
    }
}

// Every key that a package wrote before there were marks. In a session of that time these are the package's.
const Value& packagesOwn() {
    const auto keys = [](std::initializer_list<const char*> names) {
        std::vector<Entry> entries;
        for (const char* name : names) entries.push_back(Entry{Value::text(name), Value::boolean(true)});
        return Value::map(std::move(entries));
    };
    static const Value own = [&keys] {
        Value v = keys({"format", "host_channels", "host_groups", "host_program_assignments", "modules", "resource_folders"});
        set(v, "cli", keys({"artifact", "socket_dir"}));
        set(v, "ctl", keys({"socket_dir"}));
        set(v, "orchestration", keys({"start"}));
        set(v, "package_manager", keys({"allow_runtime_pins", "artifact", "catalog", "readers", "state", "storage"}));
        set(v, "permissions", keys({"initial", "profile"}));
        set(v, "policy", keys({"kind", "rules", "source"}));
        set(v, "runtime", keys({"host_programs", "module_host", "module_host_env", "require_host_assignment",
                                "runtime_instance_id"}));
        return v;
    }();
    return own;
}

// What the held configuration has and no package wrote is the person's, and stays: remote nodes, restart rules,
// deadlines, limits. `base` is what the package before wrote.
void carryPersons(Value& package, const Value& held, const Value& base, const std::map<std::string, std::string>& now) {
    static const Value nothing = Value::map({});
    if (!package.is(Kind::Map) || !held.is(Kind::Map)) return;
    for (const Entry& h : held.entries()) {
        const std::string_view key = h.key.text_view();
        const Value* was = base.find(key);
        if (Value* here = package.find_mut(key)) {
            carryPersons(*here, h.value, was ? *was : nothing, now);
        } else if (!was) {
            Value own = h.value;
            renameInstances(own, now);
            package.entries().push_back(Entry{h.key, std::move(own)});
        }
    }
}

Value settingsValue(const Settings& all) {
    std::vector<Entry> entries;
    for (const auto& [name, value] : all) entries.push_back(Entry{Value::text(name), Value::bytes(value)});
    return Value::map(std::move(entries));
}
Settings settingsFrom(const Value& v) {
    Settings out;
    for (const Entry& e : v.entries()) out[textOf(&e.key)] = bytesOf(&e.value);
    return out;
}

const std::vector<Value>& rulesOf(const Value& config) {
    const Value* policy = config.find("policy");
    return itemsOf(policy ? policy->find("rules") : nullptr);
}

// The rule itself, for the log: all of it, and no line.
std::string inWords(const Value& rule) { return toJson(rule); }

// What a line can name in this configuration, which a package wrote.
OwnNames namesIn(const Value& config, const InstanceNames& names, const std::map<std::string, std::string>& contracts) {
    OwnNames out;
    out.contracts = contracts;
    for (const Value& m : itemsOf(config.find("modules"))) {
        const std::string instance = textOf(m.find("instance"));
        out.builtIns.push_back({names.first(instance), textOf(m.find("module")), instance});
    }
    if (config.find("package_manager")) out.builtIns.push_back({"package_manager", "logos_package_manager", "package_manager"});
    return out;
}

// Fills `out` with what the person's own rules give, and with what becomes of a rule that somebody gave the session in
// another way. `now` and `before`: what a line can name in this package's configuration, and in the one that is held. A
// refusal, or nothing.
std::string findOwnRules(const RenewalInput& in, const Value& held, const std::vector<Value>& packaged, const InstanceNames& names,
                         const OwnNames& now, const OwnNames& before, Renewal& out) {
    std::string why;
    const auto unreadable = [&why] { return "Your own rules cannot be read: " + why + "\nNothing was changed."; };
    out.own = {};
    out.addToOwn.clear();
    out.taken.clear();
    out.gone.clear();
    out.backAgain.clear();
    out.byName.clear();
    out.apps.clear();
    out.rulesByHand = 0;
    // Every name that a built-in ever had: a rule in the file, in the mark or in a kept line may have any of them.
    std::map<std::string, std::string> renamed;
    for (const auto& n : names.all()) {
        if (n.present.empty()) continue;
        if (n.first != n.present) renamed[n.first] = n.present;
        for (const auto& f : n.former) renamed[f.instance] = n.present;
    }
    if (in.mark)   // also one that was given and that no logosd ever ran with
        for (const auto& n : in.mark->names.all())
            if (!n.present.empty() && names.present(n.first) != n.present) renamed[n.present] = names.present(n.first);

    RulesByHand byHand;
    if (!in.own || !in.mark || in.mark->held != in.held) {
        std::vector<Bytes> gaveLast;
        if (in.mark)
            for (const OwnRecord& r : in.mark->own) gaveLast.insert(gaveLast.end(), r.rules.begin(), r.rules.end());
        byHand = rulesByHand(rulesOf(held), packaged, gaveLast);
        if (!in.mark) byHand.takenOut.clear();   // an older package may never have had them
        else out.rulesByHand = byHand.others.size();   // without a mark they may be an older package's
    }
    if (!in.own) {
        for (Value& r : byHand.denies) {
            givePresentNames(r, renamed);
            out.own.given.push_back({0, inWords(r), false, {{}, {}, {logos::sdk::cbor::encode(r)}, false, false}, {}});
        }
        for (const Value& r : byHand.others) out.gone.push_back(inWords(r));
        for (const Value& r : byHand.takenOut) out.backAgain.push_back(inWords(r));
        if (!out.own.given.empty() && in.apps) {
            auto apps = in.apps(now, &why);
            if (!apps) return unreadable();
            out.apps = std::move(*apps);
        }
        return {};
    }

    std::map<std::vector<std::string>, std::optional<Value>> given;   // logosctl is asked once for the same words
    const auto gives = [&](const std::vector<std::string>& words, std::string* reason) {
        if (const auto it = given.find(words); it != given.end() && it->second) return it->second;
        return given[words] = in.own->gives(words, reason);
    };
    auto lines = in.own->lines(now, {}, &why);
    if (!lines) return unreadable();
    // What a line that was taken over forbade in the held configuration: it goes on with what the line gives now.
    std::map<std::string, std::vector<Bytes>> forbade;
    if (!byHand.denies.empty() || !byHand.others.empty() || !byHand.takenOut.empty()) {
        // What a person took out comes back. To keep it away, the same as a deny.
        const std::size_t denies = byHand.denies.size(), others = byHand.others.size();
        std::vector<Value> all = std::move(byHand.denies);
        all.insert(all.end(), byHand.others.begin(), byHand.others.end());
        for (Value r : byHand.takenOut) {
            if (textOf(r.find("kind")) == "allow") {
                set(r, "kind", Value::text("deny"));
                erase(r, "commitment");
            }
            all.push_back(std::move(r));
        }
        const auto written = in.own->written(before, all, &why);
        if (!written || written->size() != all.size()) return unreadable();
        const auto shown = [&](std::size_t i) {
            return (*written)[i].text.empty() ? "a rule that no line can say (" + (*written)[i].why + "): " + inWords(all[i]) : (*written)[i].text;
        };
        for (std::size_t i = denies; i < denies + others; ++i) out.gone.push_back(shown(i));
        for (std::size_t i = denies + others; i < all.size(); ++i) out.backAgain.push_back(shown(i));

        // One that the file says already is not written again: an earlier start may have ended before the configuration
        // was set.
        std::set<Bytes> have;
        for (const OwnLine& l : *lines) {
            if (l.kept)
                if (auto kept = logos::sdk::cbor::decode(*l.kept)) {
                    givePresentNames(*kept, renamed);
                    have.insert(logos::sdk::cbor::encode(*kept));
                }
            if (l.kind == "deny" && denies > 0u)
                for (const auto& words : l.commands)
                    if (const auto r = gives(words, &why)) have.insert(logos::sdk::cbor::encode(*r));
        }
        OwnBlock plain{{"taken over by Logos Basecamp, " + in.now + ": set by hand in this session's configuration"}, {}};
        std::vector<OwnBlock> whole;
        for (std::size_t i = 0; i < denies; ++i) {
            Value rule = all[i];
            givePresentNames(rule, renamed);
            if (have.count(logos::sdk::cbor::encode(rule)) != 0u) continue;
            // Tried: the line has to give exactly this rule. Else the rule itself is kept.
            const auto& w = (*written)[i];
            const auto says = !w.text.empty() && w.commands.size() == 1u ? gives(w.commands.front(), &why) : std::nullopt;
            if (says && logos::sdk::cbor::encode(*says) == logos::sdk::cbor::encode(all[i])) {
                forbade[w.text].push_back(logos::sdk::cbor::encode(rule));
                // In the file already, with another version of its contract by now.
                if (std::none_of(lines->begin(), lines->end(), [&w](const OwnLine& l) { return l.shown == w.text; })) plain.lines.push_back(w.text);
            } else
                whole.push_back({{plain.comment.front(), "the rule itself, since no option of logosctl says it: " + inWords(rule)},
                                 {"kept-rule " + toHex(logos::sdk::cbor::encode(rule))}});
        }
        if (!plain.lines.empty()) out.addToOwn.push_back(std::move(plain));
        out.addToOwn.insert(out.addToOwn.end(), whole.begin(), whole.end());
        for (const OwnBlock& b : out.addToOwn) out.taken.insert(out.taken.end(), b.lines.begin(), b.lines.end());
        if (!out.taken.empty()) {
            const std::size_t had = lines->size();
            lines = in.own->lines(now, out.addToOwn, &why);
            if (!lines) return unreadable();
            why = "the lines that Logos Basecamp adds are not read as they were written";
            if (lines->size() != had + out.taken.size()) return unreadable();
        }
    }

    OwnRulesInput own;
    own.lines = std::move(*lines);
    std::set<std::uint64_t> oneVersion;
    for (const OwnLine& l : own.lines)
        if (l.oneVersion) oneVersion.insert(l.number);
    // Also for a line in which the reader finds no app's name: it can have a contract by its root alone, or a name that nothing
    // here knows any more, and the app may be there, with a contract that nobody can read.
    if (!own.lines.empty()) {
        auto apps = in.apps ? in.apps(now, &why) : std::vector<KnownApp>{};
        if (!apps) return unreadable();
        own.apps = std::move(*apps);
    }
    if (in.mark) own.before = in.mark->own;
    for (const OwnLine& l : own.lines) {
        const auto it = forbade.find(l.shown);
        if (it == forbade.end() || l.key.empty()) continue;
        const auto known = std::find_if(own.before.begin(), own.before.end(), [&l](const OwnRecord& x) { return x.key == l.key; });
        OwnRecord& record = known != own.before.end() ? *known : own.before.emplace_back(OwnRecord{l.key, {}, {}, false, false});
        record.rules.insert(record.rules.end(), it->second.begin(), it->second.end());
        forbade.erase(it);
    }
    own.renamed = std::move(renamed);
    own.gives = gives;
    out.own = ownRules(own);
    if (!out.own.faults.empty()) {
        std::string text = out.own.faults.size() == 1u ? "A line of your own rules cannot be used:" : "Lines of your own rules cannot be used:";
        for (const std::string& f : out.own.faults) text += "\n" + f;
        return text + "\nCorrect it, or put # before the line to start without it. Nothing was changed.";
    }
    out.apps = std::move(own.apps);

    // A rule that is kept by its root holds for one version of a contract. Where names can say it now, the person gets
    // that line, once.
    for (OwnRules::Given& g : out.own.given) {
        if (g.record.told || g.record.rules.size() != 1u || !oneVersion.count(g.number)) continue;
        const auto rule = logos::sdk::cbor::decode(g.record.rules.front());
        const auto written = rule ? in.own->written(now, {*rule}, &why) : std::nullopt;
        if (!written || written->size() != 1u || written->front().text.empty() || written->front().oneVersion) continue;
        g.record.told = true;
        out.byName.push_back("own-changes, line " + std::to_string(g.number) + " can be said with names now, and then it follows an update "
                             "of the app. Replace it by:\n  " + written->front().text);
    }
    return {};
}

}  // namespace

const std::vector<std::string> kPublishedConsentRoots = {"eb0d586ad29d538834a27098bfd0fb2a45f784e5ed83e242597376daf4010c8c"};

std::string describe(const PersonsSetting& s) {
    return std::string(s.permission ? "the permission " : "the setting ") + s.name + " of " + s.builtIn;
}

Bytes encodeMark(const SessionMark& m) {
    Value v = Value::map({
        Entry{Value::text("answered"), Value::boolean(m.answered)},
        Entry{Value::text("format"), Value::text(kMarkFormat)},
        Entry{Value::text("held"), Value::bytes(m.held)},
        Entry{Value::text("link_root"), Value::text(m.linkRoot)},
        Entry{Value::text("names"), namesValue(m.names)},
        Entry{Value::text("package_manager_root"), Value::text(m.packageManagerRoot)},
        Entry{Value::text("packaged"), Value::bytes(m.packaged)},
        Entry{Value::text("stored_forms"), Value::uint(m.storedForms)},
        Entry{Value::text("version"), Value::text(m.version)},
    });
    if (m.before) {
        set(v, "before", Value::map({Entry{Value::text("held"), Value::bytes(m.before->held)},
                                     Entry{Value::text("mark"), Value::bytes(m.before->mark)}}));
    }
    if (!m.leftOut.empty()) {
        std::vector<Value> all;
        for (const PersonsSetting& s : m.leftOut) {
            all.push_back(Value::map({Entry{Value::text("built_in"), Value::text(s.builtIn)},
                                      Entry{Value::text("name"), Value::text(s.name)},
                                      Entry{Value::text("permission"), Value::boolean(s.permission)},
                                      Entry{Value::text("value"), Value::bytes(s.value.value_or(Bytes{}))}}));
        }
        set(v, "left_out", Value::array(std::move(all)));
    }
    if (!m.made.empty()) set(v, "made", settingsValue(m.made));
    if (!m.contracts.empty()) {
        std::vector<Entry> all;
        for (const auto& [name, root] : m.contracts) all.push_back(Entry{Value::text(name), Value::text(root)});
        set(v, "contracts", Value::map(std::move(all)));
    }
    if (!m.own.empty()) set(v, "own_rules", recordsValue(m.own));
    return logos::sdk::cbor::encode(v);
}

std::optional<SessionMark> decodeMark(std::span<const std::uint8_t> bytes) {
    const auto v = logos::sdk::cbor::decode(bytes);
    if (!v || !v->is(Kind::Map)) return std::nullopt;
    const Value* forms = v->find("stored_forms");
    if (!forms || !forms->is(Kind::Uint)) return std::nullopt;
    SessionMark m;
    m.version = textOf(v->find("version"));
    m.storedForms = forms->arg();
    // A later package may write its mark in another way. What it is called and its number stay readable.
    if (textOf(v->find("format")) != kMarkFormat) return m.storedForms > kStoredForms ? std::optional(m) : std::nullopt;
    m.linkRoot = textOf(v->find("link_root"));
    m.packageManagerRoot = textOf(v->find("package_manager_root"));
    m.held = bytesOf(v->find("held"));
    m.packaged = bytesOf(v->find("packaged"));
    if (const Value* answered = v->find("answered")) m.answered = answered->is(Kind::Bool) && answered->as_bool();
    auto names = namesFrom(v->find("names"));
    if (!names || m.held.empty() || m.packaged.empty()) return std::nullopt;
    m.names = std::move(*names);
    if (const Value* before = v->find("before")) {
        m.before = SessionMark::Before{bytesOf(before->find("held")), bytesOf(before->find("mark"))};
        if (m.before->held.empty()) return std::nullopt;
    }
    for (const Value& s : itemsOf(v->find("left_out"))) {
        const Value* permission = s.find("permission");
        m.leftOut.push_back({textOf(s.find("built_in")), permission && permission->is(Kind::Bool) && permission->as_bool(),
                             textOf(s.find("name")), std::nullopt});
        if (Bytes value = bytesOf(s.find("value")); !value.empty()) m.leftOut.back().value = std::move(value);
    }
    if (const Value* made = v->find("made")) m.made = settingsFrom(*made);
    m.own = recordsFrom(v->find("own_rules"));
    if (const Value* contracts = v->find("contracts"); contracts && contracts->is(Kind::Map))
        for (const Entry& e : contracts->entries()) m.contracts[textOf(&e.key)] = textOf(&e.value);
    return m;
}

std::optional<std::vector<StateEntry>> parseStateList(std::string_view json) {
    const auto v = Json(json).whole();
    // `logosctl --json` puts what it answers under `result`.
    const Value* result = v ? v->find("result") : nullptr;
    const Value* entries = result ? result->find("entries") : v ? v->find("entries") : nullptr;
    if (!entries || !entries->is(Kind::Array)) return std::nullopt;
    std::vector<StateEntry> out;
    std::map<std::string, std::size_t> given;   // by the instance that a move gave it to: the entry it was before
    std::set<std::string> live;
    for (const Value& e : entries->items()) {
        const Value* present = e.find("present");
        const Value* origin = e.find("origin");
        StateEntry s;
        s.assignment = textOf(e.find("name"));
        s.instance = textOf(e.find("instance"));
        if (s.assignment.empty() || !present || !present->is(Kind::Bool) || !origin || !origin->is(Kind::Text))
            return std::nullopt;
        s.present = present->as_bool();
        s.taken = !origin->text_view().empty();
        const std::string to = textOf(e.find("moved"));
        constexpr std::string_view kTo = "to ", kMove = ", move";
        if (to.starts_with(kTo) && to.ends_with(kMove)) given[to.substr(kTo.size(), to.size() - kTo.size() - kMove.size())] = out.size();
        if (textOf(e.find("holder")) == "live") live.insert(s.assignment);
        out.push_back(std::move(s));
    }
    for (StateEntry& s : out) {
        const auto at = given.find(s.instance);
        if (!s.taken || at == given.end()) continue;
        StateEntry& before = out[at->second];
        s.from = before.assignment;
        if (s.present || live.count(s.assignment) == 0u || !before.present) continue;
        before.present = false;   // the renaming that logosd owes
        s.present = true;
    }
    return out;
}

std::optional<std::vector<InstanceState>> parseStateShow(std::string_view json) {
    const auto v = Json(json).whole();
    const Value* result = v ? v->find("result") : nullptr;
    const Value* instances = result ? result->find("instances") : nullptr;
    if (!instances || !instances->is(Kind::Array)) return std::nullopt;
    std::vector<InstanceState> out;
    for (const Value& i : instances->items()) {
        InstanceState s;
        s.instance = textOf(i.find("instance"));
        const Value *providers = i.find("providers"), *permissions = i.find("permission_settings"),
                    *configuration = i.find("configuration");
        if (s.instance.empty() || !providers || !permissions || !configuration) return std::nullopt;
        s.module = textOf(i.find("module"));
        if (const Value* package = i.find("package"); package && package->is(Kind::Map)) {
            s.package = textOf(package->find("package"));
            s.version = textOf(package->find("version"));
        }
        for (const Value& p : itemsOf(providers)) {
            std::vector<std::string> contracts{textOf(p.find("primary"))};
            for (const char* more : {"implements", "extends"})
                for (const Value& root : itemsOf(p.find(more))) contracts.push_back(textOf(&root));
            for (const std::string& hex : contracts) {
                InstanceNames::Provider provider{{}, textOf(p.find("provider"))};
                const auto root = fromHex(hex);
                if (hex.empty()) continue;   // a module of interfaces only has no primary one
                if (!root || root->size() != provider.contract.size() || provider.id.empty()) return std::nullopt;
                std::copy(root->begin(), root->end(), provider.contract.begin());
                s.providers.push_back(std::move(provider));
            }
        }
        if (permissions->is(Kind::Map)) {
            const Value *revision = permissions->find("revision"), *all = permissions->find("permissions");
            if (!revision || !all || !all->is(Kind::Array)) return std::nullopt;
            s.permissionsChanged = !(*revision == Value::uint(1u));
            s.permissions.emplace();
            for (const Value& p : all->items()) {
                const auto constraints = fromHex(textOf(p.find("constraints")));
                if (!constraints || textOf(p.find("permission")).empty()) return std::nullopt;
                (*s.permissions)[textOf(p.find("permission"))] = *constraints;
            }
        }
        if (configuration->is(Kind::Map)) {
            const std::string selected = textOf(configuration->find("selected"));
            const Value *last = configuration->find("last_provisioned"), *provided = i.find("provided");
            if (selected.empty() || !last || !provided) return std::nullopt;
            s.unusable = selected == "ineligible";
            const std::string status = textOf(provided->find("status")), given = textOf(provided->find("value_root"));
            if (provided->is(Kind::Map) && (status.empty() || (status == "accepted") == given.empty())) return std::nullopt;
            s.refused = status == "refused" || status == "other-declaration";
            if (selected == "staged" || selected == "current") {
                const Value* record = configuration->find(selected);
                const Value* value = record ? record->find("value") : nullptr;
                if (!value || textOf(record->find("value_root")).empty()) return std::nullopt;
                // Where the session's configuration has another value than the one that it gave last, no logosd has run
                // with it. So nobody has changed anything since it was written, and it says what the person set. One that
                // no start takes says nothing of the kind, and is no value to compare with either.
                s.configurationChanged = textOf(record->find("provenance")) == "runtime-control-update" &&
                                         textOf(record->find("value_root")) != textOf(last) &&
                                         (s.refused || given == textOf(last));
                if (!textOf(value).empty()) {
                    s.value = fromHex(textOf(value));
                    if (!s.value) return std::nullopt;
                }
            }
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::string messageOf(std::string_view said) {
    const auto v = Json(said).whole();
    const std::string message = v ? textOf(v->find("message")) : std::string();
    return message.empty() ? std::string(said) : message;
}

bool anotherPackages(const SessionMark& mark, const DaemonConfigSpec& package, const std::string& version) {
    const auto held = logos::sdk::cbor::decode(mark.packaged);
    if (mark.version != version || !held) return true;
    DaemonConfigSpec spec = package;
    useNames(spec, mark.names);
    const Value wanted = DaemonConfigBuilder::build(spec);
    return itemsOf(wanted.find("modules")).size() != itemsOf(held->find("modules")).size() ||
           std::any_of(itemsOf(wanted.find("modules")).begin(), itemsOf(wanted.find("modules")).end(), [&held](const Value& m) {
               const Value* there = moduleOf(*held, textOf(m.find("instance")));
               return !there || factsOf(*there) != factsOf(m);
           });
}

bool canGoBack(const SessionMark& mark, const std::vector<StateEntry>& states) {
    if (!mark.before) return false;
    const auto held = logos::sdk::cbor::decode(mark.held);
    if (!held) return false;
    for (const Value& t : itemsOf(held->find("state_transfers"))) {
        // Also one that the configuration before had: none is written that was applied.
        const std::string to = textOf(t.find("to"));
        if (std::any_of(states.begin(), states.end(),
                        [&to](const StateEntry& s) { return s.assignment == to && s.taken; }))
            return false;
    }
    return true;
}

Renewal planRenewal(const RenewalInput& in) {
    Renewal out;
    const auto refuse = [](std::string why) {
        Renewal r;
        r.refused = std::move(why);
        return r;
    };
    if (in.mark && in.mark->storedForms > kStoredForms) {
        return refuse("This session was last used by a newer Logos Basecamp (" + in.mark->version +
                      "), and what it keeps cannot be read by this one (" + in.version +
                      "). Start the newer one. Nothing was changed.");
    }
    const auto held = logos::sdk::cbor::decode(in.held);
    const Value* runtime = held && held->is(Kind::Map) ? held->find("runtime") : nullptr;
    const std::string runtimeId = runtime ? textOf(runtime->find("runtime_instance_id")) : std::string();
    if (runtimeId.empty()) return refuse("The session's configuration cannot be read. Nothing was changed.");
    // logosd takes other bytes of the Package Manager itself, but not another contract.
    if (in.mark && !in.mark->packageManagerRoot.empty() && !in.packageManagerRoot.empty() &&
        in.mark->packageManagerRoot != in.packageManagerRoot) {
        return refuse("This Logos Basecamp (" + in.version + ") has another Package Manager than " + in.mark->version +
                      ", which this session was last used with, and logosd cannot replace it yet. Nothing was changed.");
    }

    Value base = packagesOwn();
    if (in.mark) {
        const auto packaged = logos::sdk::cbor::decode(in.mark->packaged);
        if (!packaged) return refuse("The session's mark cannot be read. Nothing was changed.");
        base = *packaged;
    }

    const auto configFor = [&](const InstanceNames& names) {
        DaemonConfigSpec spec = *in.package;
        spec.runtimeInstanceId = runtimeId;
        useNames(spec, names);
        return DaemonConfigBuilder::build(spec);
    };
    std::vector<InstanceNames::Named> names = in.mark ? in.mark->names.all() : std::vector<InstanceNames::Named>{};
    const auto namedBy = [&names](const std::string& first) {
        return std::find_if(names.begin(), names.end(), [&first](const auto& n) { return n.first == first; });
    };

    // The built-ins of this package, by the names that they had first.
    const Value first = configFor({});
    std::set<std::string> builtIns;
    for (const Value& m : itemsOf(first.find("modules"))) {
        const std::string name = textOf(m.find("instance"));
        builtIns.insert(name);
        if (namedBy(name) == names.end()) names.push_back({name, name, {}});
    }
    for (const std::string& name : in.startFresh)
        if (builtIns.count(name) == 0u) return refuse("Logos Basecamp has no built-in part called " + name + ".");
    std::set<std::string> known;
    if (in.mark)
        for (const auto& n : in.mark->names.all()) known.insert(n.first);
    std::map<std::string, std::string> heldAs;   // the held file's name of each built-in that it has
    for (const auto& n : names)
        if (!n.present.empty() && moduleOf(*held, n.present)) heldAs[n.first] = n.present;
    // One that this package does not have any more is a former instance altogether.
    for (auto& n : names) {
        if (builtIns.count(n.first) != 0u || n.present.empty()) continue;
        n.former.push_back({n.present, {}});
        n.present.clear();
    }

    std::vector<Value> transfers = itemsOf(held->find("state_transfers"));
    std::optional<std::vector<StateEntry>> states;
    std::string why;
    const auto readStates = [&] {
        if (!states && in.states) states = in.states(&why);
        return states.has_value();
    };
    const auto stateOf = [&states](const std::string& assignment) -> const StateEntry* {
        for (const StateEntry& s : *states)
            if (s.assignment == assignment) return &s;
        return nullptr;
    };
    const auto unreadable = [&] {
        return refuse("The session's stored states cannot be read: " + why + ". Nothing was changed.");
    };

    // A state that there was, and that is under none of its names: never an empty part instead of it.
    const auto nowhere = [&refuse](const std::string& name, const std::string& one, const std::string& other) {
        return refuse("The stored state of " + name + " is " +
                      (other.empty() ? "not under " + one + " any more" : "neither under " + one + " nor under " + other) +
                      ". Nothing was changed. To let " + name + " begin without its former state, start with --start-fresh " + name + ".");
    };

    std::set<std::string> used;
    for (const Value& m : itemsOf(held->find("modules"))) used.insert(textOf(m.find("instance")));
    for (const auto& n : names)
        for (const auto& f : n.former) used.insert(f.instance);

    std::map<std::string, std::string> renamed;
    for (auto& n : names) {
        if (builtIns.count(n.first) == 0u) continue;
        const Value* wanted = moduleOf(first, n.first);
        const std::string was = n.present.empty() && !n.former.empty() ? n.former.back().instance : n.present;
        const Value* there = n.present.empty() ? nullptr : moduleOf(*held, was);
        if (there && textOf(there->find("module")) != textOf(wanted->find("module"))) {
            return refuse("In this session " + was + " is " + textOf(there->find("module")) + ", which is no part of Logos Basecamp. " +
                          "Nothing was changed.");
        }
        if (!there && known.count(n.first) == 0u) continue;   // new with this package
        if (there) {
            // The same name in both, to compare what else they say.
            std::vector<InstanceNames::Named> one{{n.first, was, {}}};
            const Value asHeld = configFor(InstanceNames(std::move(one)));
            if (factsOf(*there) == factsOf(*moduleOf(asHeld, was))) continue;
        }
        if (!readStates()) return unreadable();
        for (const StateEntry& s : *states) {
            used.insert(s.assignment);
            used.insert(s.instance);
        }

        // An update that did not finish: the transfer to this instance is in the file still.
        const auto pending = std::find_if(transfers.begin(), transfers.end(),
                                          [&was](const Value& t) { return textOf(t.find("to")) == was; });
        const StateEntry* own = stateOf(was);
        if (pending != transfers.end()) {
            if (!own || !own->taken) continue;   // not applied: the entry stands, and this package's facts go to that name
            transfers.erase(pending);
        }
        const std::string next = nextName(n.first, was, used);
        used.insert(next);
        // A built-in that a package between did not have: its state may lie under any of its names.
        std::string source = was;
        if (n.present.empty()) {
            for (const auto& f : n.former)
                if (const StateEntry* s = stateOf(f.instance); s && s->present) source = f.instance;
            own = stateOf(source);
        }
        const bool fresh = in.startFresh.count(n.first) != 0u;
        // Also when the person removed it (`logosctl state purge`): core keeps no record of that, so it looks like one that is lost.
        if (own && own->taken && !own->present && !fresh) return nowhere(n.first, source, own->from);
        if (own && own->present && !fresh) {
            transfers.push_back(Value::map({Entry{Value::text("from"), Value::text(source)},
                                            Entry{Value::text("mode"), Value::text("move")},
                                            Entry{Value::text("to"), Value::text(next)}}));
        }
        if (!n.present.empty()) n.former.push_back({was, {}});
        n.present = next;
        renamed[was] = next;
        out.renewed.push_back(n.first);
    }

    // What the held file says of the built-ins beside what the package before alone wanted is the person's.
    const Value& packagedBefore = in.mark ? base : *held;   // nothing was carried into a file from before the marks
    std::vector<PersonsSetting> settings;
    for (const auto& [builtIn, instance] : heldAs) {
        addDifference(settings, builtIn, false, configurationIn(*held, instance), configurationIn(packagedBefore, instance));
        addDifference(settings, builtIn, true, permissionsIn(*held, instance), permissionsIn(packagedBefore, instance));
    }

    // The person's own rules, once for the names that the built-ins have.
    std::optional<std::vector<InstanceNames::Named>> ownFor;
    const auto readOwn = [&]() -> std::string {
        const auto same = [](const InstanceNames::Named& a, const InstanceNames::Named& b) {
            return a.first == b.first && a.present == b.present;
        };
        if (ownFor && std::equal(ownFor->begin(), ownFor->end(), names.begin(), names.end(), same)) return {};
        std::vector<Value> packaged = rulesOf(in.mark ? base : first);
        if (!in.mark)
            for (const std::string& root : kPublishedConsentRoots) {
                std::array<std::uint8_t, 32> bytes{};
                const Bytes given = fromHex(root).value_or(Bytes{});
                std::copy_n(given.begin(), std::min(given.size(), bytes.size()), bytes.begin());
                packaged.push_back(DaemonConfigBuilder::consentGuard(in.package->shell.instance, bytes));
            }
        const InstanceNames now(names), before = in.mark ? in.mark->names : InstanceNames{};
        const std::string failed = findOwnRules(in, *held, packaged, now, namesIn(configFor(now), now, in.contracts),
                                                namesIn(in.mark ? base : first, before, in.mark ? in.mark->contracts : in.contracts), out);
        ownFor = names;
        return failed;
    };
    if (const std::string failed = readOwn(); !failed.empty()) return refuse(failed);

    // The rules of the person's lines, but for those that logosd's check refused.
    const auto rulesGiven = [&out] {
        std::vector<Value> rules;
        for (const OwnRules::Given& g : out.own.given)
            for (const Bytes& bytes : g.record.leftOut ? std::vector<Bytes>{} : g.record.rules)
                if (auto r = logos::sdk::cbor::decode(bytes)) rules.push_back(std::move(*r));
        return rules;
    };
    const auto finish = [&](const std::vector<PersonsSetting>& persons, const std::vector<Value>& ownOnes) {
        Value config = configFor(InstanceNames(names));
        out.mark.packaged = logos::sdk::cbor::encode(config);
        Value own = *held;
        erase(own, "state_transfers");
        if (Value* permissions = own.find_mut("permissions")) erase(*permissions, "initial");
        // The one thing that both write: a person may point the Package Manager at another catalog.
        std::optional<Value> catalog;
        if (in.mark) {
            const auto catalogOf = [](const Value& c) {
                const Value* pm = c.find("package_manager");
                return pm ? pm->find("catalog") : nullptr;
            };
            const Value *theirs = catalogOf(*held), *before = catalogOf(base), *now = catalogOf(config);
            if (theirs && before && now && !(*theirs == *before) && *before == *now) catalog = *theirs;
        }
        carryPersons(config, own, base, renamed);
        if (catalog) set(*config.find_mut("package_manager"), "catalog", std::move(*catalog));
        if (!transfers.empty()) set(config, "state_transfers", Value::array(transfers));
        for (const PersonsSetting& s : persons) (void)apply(config, InstanceNames(names), s);
        if (!ownOnes.empty()) {
            std::map<Bytes, Value> all;   // in the policy's own order, each once
            for (const std::vector<Value>* rules : {&rulesOf(config), &ownOnes})
                for (const Value& r : *rules) all.emplace(logos::sdk::cbor::encode(r), r);
            std::vector<Value> rules;
            for (auto& [bytes, rule] : all) rules.push_back(std::move(rule));
            set(*config.find_mut("policy"), "rules", Value::array(std::move(rules)));
        }
        return logos::sdk::cbor::encode(config);
    };

    out.mark.version = in.version;
    out.mark.linkRoot = in.linkRoot;
    out.mark.packageManagerRoot = in.packageManagerRoot;
    out.mark.names = InstanceNames(names);
    out.mark.contracts = in.contracts;
    const auto keepRecords = [&] {
        if (!in.own && in.mark) out.mark.own = in.mark->own;
        for (const OwnRules::Given& g : out.own.given) {
            if (in.own && !g.record.key.empty()) out.mark.own.push_back(g.record);
            if (g.record.leftOut) out.refusedOwn.push_back(g.shown);
        }
        out.follow = in.own.has_value();
        out.denied = deniedContracts(out.own.given, out.apps, out.follow);
        std::set<std::string> notApps{"lcn_call", "basecamp_view"};
        for (const Value& m : itemsOf(first.find("modules"))) notApps.insert(textOf(m.find("module")));
        out.deniedModules = deniedModules(out.own.given, notApps);
        out.unmatched = unmatchedDenies(out.own.given, out.apps, in.contracts, notApps);
        for (const KnownApp& a : out.apps)
            for (const auto& [name, root] : a.contracts)
                if (const auto it = out.denied.find(name); a.there && it != out.denied.end() && it->second.count(root) == 0u)
                    out.uncovered.push_back(
                        a.origin.package + " does not open: " +
                        (out.follow ? "what its version of the contract " + name + " says cannot be read, so your rules for " + name + " do not cover it"
                                    : "your rules for the contract " + name + " are for another version of it. Take them out with logosctl, "
                                      "or give them again for this version (--contract=" + root + "), and restart Logos Basecamp"));
        out.ruleFor = rulesOfDenied(out.own.given, out.apps);
        const auto lost = [&out](const std::string& package, const std::string& what, const std::vector<std::string>& names, const std::string& rule) {
            std::string has;
            for (const std::string& name : names) has += (has.empty() ? "" : ", ") + name;
            return package + " does not open: your rules for the " + what + " are for one that another version of it had. "
                   "This version has none of that name, but " + (has.empty() ? "no other either" : "these: " + has) +
                   ". Nobody can tell whether it is one of them now. " +
                   (out.follow ? "Change the rules in own-changes or put # before them" : "Take them out with logosctl") +
                   ", and restart Logos Basecamp. The first of them:\n  " + rule;
        };
        const std::string named = std::string("\n") + ownrules::kForTheNamedOne;
        for (const LostContract& l : lostContracts(out.apps, out.denied))
            out.uncovered.push_back(lost(l.package, "contract " + l.name, l.names, out.ruleFor[l.name]) + named);
        for (const LostModule& l : lostModules(out.apps, out.deniedModules)) {
            const std::string lasting = ownrules::forThePackage(l.deny.rule, l.deny.module, l.package);
            out.uncovered.push_back(lost(l.package, "module " + l.deny.module, l.names, l.deny.rule) +
                                    (lasting.empty() ? named : "\n" + ownrules::wordsForThePackage(lasting, l.package) + "\n  " + lasting));
        }
    };
    out.mark.held = finish(settings, rulesGiven());
    out.write = out.mark.held != in.held;
    if (!out.write) {
        keepRecords();
        if (in.mark) {
            out.mark.before = in.mark->before;
            out.mark.answered = in.mark->answered && in.mark->held == in.held;
            out.mark.leftOut = in.mark->leftOut;
            out.mark.made = in.mark->made;
        }
        return out;
    }

    // What an earlier update still has to move, now that the file is written again.
    if (!transfers.empty()) {
        if (!readStates()) return unreadable();
        std::vector<Value> open;
        for (Value& t : transfers) {
            const std::string from = textOf(t.find("from")), to = textOf(t.find("to"));
            const StateEntry *source = stateOf(from), *target = stateOf(to);
            if (target && target->taken) continue;   // applied
            const auto of = std::find_if(names.begin(), names.end(), [&to](const auto& n) { return n.present == to; });
            if (of == names.end()) continue;   // for a built-in that this package does not have: its state stays where it is
            if (!source || !source->present) {
                const std::string& name = of->first;
                if (in.startFresh.count(name) != 0u) continue;
                return nowhere(name, from, to);
            }
            if (target && target->present) {
                // A directory that belongs to nobody lies there: it is left alone, and the next name taken.
                const std::string next = nextName(of->first, to, used);
                used.insert(next);
                for (auto& [was, now] : renamed)
                    if (now == to) now = next;
                of->present = next;
                set(t, "to", Value::text(next));
            }
            open.push_back(t);
        }
        transfers = std::move(open);
    }

    if (const std::string failed = readOwn(); !failed.empty()) return refuse(failed);

    // What the person set since. A moved instance's settings go in logosd's next start, so they are read before.
    const auto unread = [&](const std::string& what) {
        return refuse("The settings of " + what + " cannot be read: " + why + ". Nothing was changed.");
    };
    const auto shown = in.shown ? in.shown("", &why) : std::nullopt;
    if (!shown) return unread("the session's built-in parts");
    const auto shownOf = [&shown](const std::string& instance) -> const InstanceState* {
        for (const InstanceState& s : *shown)
            if (s.instance == instance) return &s;
        return nullptr;
    };
    for (auto& n : names)
        for (auto& f : n.former)
            if (const InstanceState* s = shownOf(f.instance); s && f.providers.empty()) f.providers = s->providers;
    out.mark.names = InstanceNames(names);
    const Value wanted = configFor(out.mark.names);
    settings.clear();
    for (const auto& [builtIn, instance] : heldAs) {
        const InstanceState* s = shownOf(instance);
        Settings configuration = configurationIn(*held, instance), permissions = permissionsIn(*held, instance);
        const Settings packaged = permissionsIn(packagedBefore, instance);
        Settings made = packaged;
        const Settings given = configurationIn(packagedBefore, instance);
        std::vector<PersonsSetting> underRefused;
        if (s) {   // else no logosd has made it, and what the held file says stands
            if (s->unusable) {
                why = "its configuration is under another declaration";
                return unread(instance);
            }
            // A launcher's file that no logosd has answered with has all that the person had set, also where no start
            // takes it.
            if (s->configurationChanged && !(s->refused && in.mark && !in.mark->answered)) {
                const auto named = in.shown(instance, &why);
                if (!named || named->size() != 1u || !named->front().value) return unread(instance);
                const Settings stored = keysOf(*named->front().value);
                if (s->refused && !in.mark) {
                    // Nothing says what a package gave, so all of it counts as the person's. What the older package gave
                    // is then never replaced by a later one's.
                    addDifference(underRefused, builtIn, false, stored, Settings{});
                } else {
                    // The store has the newest, but for what somebody changed in the launcher's file since.
                    std::vector<PersonsSetting> byHand;
                    if (s->refused)
                        if (const auto written = logos::sdk::cbor::decode(in.mark->held))
                            addDifference(byHand, builtIn, false, configuration, configurationIn(*written, instance));
                    configuration = stored;
                    for (const PersonsSetting& h : byHand) {
                        if (h.value) configuration[h.name] = *h.value;
                        else configuration.erase(h.name);
                    }
                }
            }
            if (in.mark && in.mark->made.count(instance) != 0u) {
                const auto v = logos::sdk::cbor::decode(in.mark->made.at(instance));
                made = v ? settingsFrom(*v) : Settings{};
            }
            if (moduleOf(wanted, instance) && made != permissionsIn(wanted, instance))
                out.mark.made[instance] = logos::sdk::cbor::encode(settingsValue(made));
        }
        const bool changed = s && s->permissions && s->permissionsChanged;
        addDifference(settings, builtIn, false, configuration, given);
        for (const PersonsSetting& u : underRefused)
            if (std::none_of(settings.begin(), settings.end(), [&u](const PersonsSetting& x) {
                    return x.builtIn == u.builtIn && x.permission == u.permission && x.name == u.name;
                }))
                settings.push_back(u);
        addDifference(settings, builtIn, true, changed ? *s->permissions : permissions, changed ? made : packaged);
        // What an earlier package did not take, this one may. A permission was denied for that reason alone, unless the
        // person has decided on this built-in's permissions since.
        if (!in.mark) continue;
        for (const PersonsSetting& l : in.mark->leftOut) {
            if (l.builtIn != builtIn || (l.permission && changed)) continue;
            const auto same = std::find_if(settings.begin(), settings.end(), [&l](const PersonsSetting& x) {
                return x.builtIn == l.builtIn && x.permission == l.permission && x.name == l.name;
            });
            if (same == settings.end()) settings.push_back(l);
            else if (l.permission && !same->value) *same = l;
        }
    }
    if (in.mark)
        for (const PersonsSetting& l : in.mark->leftOut)
            if (heldAs.count(l.builtIn) == 0u) settings.push_back(l);
    // Always in the same order, so that the next start makes the same file.
    std::sort(settings.begin(), settings.end(), [](const PersonsSetting& a, const PersonsSetting& b) {
        return std::tie(a.builtIn, a.permission, a.name) < std::tie(b.builtIn, b.permission, b.name);
    });

    // A rule of the person's that logosd's own check refuses: it is left out alone if it was in the session before, or has
    // applied. The next package may take it.
    std::vector<Value> own;
    const auto fits = [&](const std::vector<PersonsSetting>& persons) { return !in.fits || in.fits(finish(persons, own), &why); };
    for (OwnRules::Given& g : out.own.given) g.record.leftOut = false;
    own = rulesGiven();
    if (!own.empty() && !fits({})) {
        std::vector<Value> all;
        std::swap(all, own);
        // If the package's own configuration does not fit either, it is not for these rules, and they stay in it.
        const bool forThese = fits({});
        if (!forThese) own = std::move(all);
        for (OwnRules::Given& g : out.own.given) {
            if (!forThese) break;
            const std::vector<Value> before = own;
            for (const Bytes& bytes : g.record.rules)
                if (auto rule = logos::sdk::cbor::decode(bytes)) own.push_back(std::move(*rule));
            if (fits({})) continue;
            if (g.first) {
                return refuse("logosd does not take a line of your own rules:\nown-changes, line " + std::to_string(g.number) + ": " + why +
                              "\n  " + g.shown + "\nCorrect it, or put # before the line to start without it. Nothing was changed.");
            }
            own = before;
            g.record.leftOut = true;
        }
    }
    keepRecords();

        std::erase_if(settings, [&](const PersonsSetting& s) {
        Value config = wanted;
        if (apply(config, out.mark.names, s)) return false;
        out.mark.leftOut.push_back(s);
        return true;
    });
    // If the package's own configuration does not fit either, it is not for what the person set: logosd says why.
    if (!settings.empty() && !fits(settings) && fits({})) {
        std::vector<PersonsSetting> taken;
        for (const PersonsSetting& s : settings) {
            taken.push_back(s);
            if (fits(taken)) continue;
            taken.pop_back();
            out.mark.leftOut.push_back(s);
            // The package's own may allow more than the person did, so it does not take that place.
            if (s.permission) taken.push_back({s.builtIn, true, s.name, std::nullopt});
        }
        settings = std::move(taken);
    }
    for (const PersonsSetting& s : settings)
        if (std::none_of(out.mark.leftOut.begin(), out.mark.leftOut.end(), [&s](const PersonsSetting& l) {
                return l.builtIn == s.builtIn && l.permission == s.permission && l.name == s.name;
            }))
            out.kept.push_back(s);
    for (const PersonsSetting& l : out.mark.leftOut)
        if (builtIns.count(l.builtIn) != 0u) out.leftOut.push_back(l);   // one that is not there needs no word
    out.mark.held = finish(settings, own);
    out.write = out.mark.held != in.held;
    if (!out.write) return out;

    // Back to the configuration that a logosd last ran with, if the held one never came so far and moved nothing.
    out.mark.before = SessionMark::Before{in.held, in.mark ? encodeMark([&] {
                                              SessionMark m = *in.mark;
                                              m.before.reset();
                                              return m;
                                          }())
                                                           : Bytes()};
    if (in.mark && in.mark->before && readStates() && canGoBack(*in.mark, *states)) out.mark.before = in.mark->before;

    out.keepReplaced = !in.mark || in.mark->held != in.held;
    return out;
}

}  // namespace logos::launcher
