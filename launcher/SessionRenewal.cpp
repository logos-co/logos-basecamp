#include "SessionRenewal.h"

#include <algorithm>
#include <map>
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

// JSON as logosctl writes it, read into the same values. Numbers are not needed and read as 0.
class Json {
public:
    explicit Json(std::string_view text) : m_text(text) {}
    std::optional<Value> whole() {
        auto v = value(0);
        skip();
        return v && m_at == m_text.size() ? v : std::nullopt;
    }

private:
    void skip() {
        while (m_at < m_text.size() && std::string_view(" \t\r\n").find(m_text[m_at]) != std::string_view::npos) ++m_at;
    }
    bool take(char c) {
        skip();
        if (m_at >= m_text.size() || m_text[m_at] != c) return false;
        ++m_at;
        return true;
    }
    bool word(std::string_view w) {
        if (m_text.substr(m_at, w.size()) != w) return false;
        m_at += w.size();
        return true;
    }
    std::optional<std::string> string() {
        if (!take('"')) return std::nullopt;
        std::string out;
        while (m_at < m_text.size()) {
            const char c = m_text[m_at++];
            if (c == '"') return out;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (m_at >= m_text.size()) break;
            const char e = m_text[m_at++];
            constexpr std::string_view from = "\"\\/bfnrt", to = "\"\\/\b\f\n\r\t";
            if (const auto i = from.find(e); i != std::string_view::npos) {
                out.push_back(to[i]);
            } else if (e == 'u' && m_at + 4 <= m_text.size()) {
                m_at += 4;
                out.push_back('?');   // no name that is looked for here has one
            } else {
                break;
            }
        }
        return std::nullopt;
    }
    std::optional<Value> value(int depth) {
        skip();
        if (depth > 32 || m_at >= m_text.size()) return std::nullopt;
        const char c = m_text[m_at];
        if (c == '"') {
            auto s = string();
            return s ? std::optional(Value::text(*s)) : std::nullopt;
        }
        if (c == '[') {
            ++m_at;
            std::vector<Value> items;
            if (take(']')) return Value::array({});
            do {
                auto item = value(depth + 1);
                if (!item) return std::nullopt;
                items.push_back(std::move(*item));
            } while (take(','));
            return take(']') ? std::optional(Value::array(std::move(items))) : std::nullopt;
        }
        if (c == '{') {
            ++m_at;
            std::vector<Entry> entries;
            if (take('}')) return Value::map({});
            do {
                auto key = string();
                if (!key || !take(':')) return std::nullopt;
                auto item = value(depth + 1);
                if (!item) return std::nullopt;
                entries.push_back(Entry{Value::text(*key), std::move(*item)});
            } while (take(','));
            return take('}') ? std::optional(Value::map(std::move(entries))) : std::nullopt;
        }
        if (word("true")) return Value::boolean(true);
        if (word("false")) return Value::boolean(false);
        if (word("null")) return Value::text("");
        const std::size_t begin = m_at;
        while (m_at < m_text.size() && std::string_view("+-.eE0123456789").find(m_text[m_at]) != std::string_view::npos)
            ++m_at;
        return m_at > begin ? std::optional(Value::uint(0u)) : std::nullopt;
    }

    std::string_view m_text;
    std::size_t m_at = 0;
};

const Value* moduleOf(const Value& config, std::string_view instance) {
    for (const Value& m : itemsOf(config.find("modules")))
        if (textOf(m.find("instance")) == instance) return &m;
    return nullptr;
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

}  // namespace

Bytes encodeMark(const SessionMark& m) {
    Value v = Value::map({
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
    auto names = namesFrom(v->find("names"));
    if (!names || m.held.empty() || m.packaged.empty()) return std::nullopt;
    m.names = std::move(*names);
    if (const Value* before = v->find("before")) {
        m.before = SessionMark::Before{bytesOf(before->find("held")), bytesOf(before->find("mark"))};
        if (m.before->held.empty()) return std::nullopt;
    }
    return m;
}

std::optional<std::vector<StateEntry>> parseStateList(std::string_view json) {
    const auto v = Json(json).whole();
    // `logosctl --json` puts what it answers under `result`.
    const Value* result = v ? v->find("result") : nullptr;
    const Value* entries = result ? result->find("entries") : v ? v->find("entries") : nullptr;
    if (!entries || !entries->is(Kind::Array)) return std::nullopt;
    std::vector<StateEntry> out;
    for (const Value& e : entries->items()) {
        const Value* present = e.find("present");
        const Value* origin = e.find("origin");
        StateEntry s{textOf(e.find("name")), textOf(e.find("instance")), false, false};
        if (s.assignment.empty() || !present || !present->is(Kind::Bool) || !origin || !origin->is(Kind::Text))
            return std::nullopt;
        s.present = present->as_bool();
        s.taken = !origin->text_view().empty();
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
    const auto before = logos::sdk::cbor::decode(mark.before->held);
    if (!held || !before) return false;
    for (const Value& t : itemsOf(held->find("state_transfers"))) {
        const std::string to = textOf(t.find("to"));
        // One that the configuration before had already is no work of this one.
        const auto& earlier = itemsOf(before->find("state_transfers"));
        if (std::any_of(earlier.begin(), earlier.end(), [&to](const Value& e) { return textOf(e.find("to")) == to; })) continue;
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
        if (own && own->present && in.startFresh.count(n.first) == 0u) {
            transfers.push_back(Value::map({Entry{Value::text("from"), Value::text(source)},
                                            Entry{Value::text("mode"), Value::text("move")},
                                            Entry{Value::text("to"), Value::text(next)}}));
        }
        if (!n.present.empty()) n.former.push_back({was, {}});
        n.present = next;
        renamed[was] = next;
        out.renewed.push_back(n.first);
    }

    const auto finish = [&] {
        Value config = configFor(InstanceNames(names));
        out.mark.packaged = logos::sdk::cbor::encode(config);
        Value own = *held;
        erase(own, "state_transfers");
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
        return logos::sdk::cbor::encode(config);
    };

    out.mark.version = in.version;
    out.mark.linkRoot = in.linkRoot;
    out.mark.packageManagerRoot = in.packageManagerRoot;
    out.mark.names = InstanceNames(names);
    out.mark.held = finish();
    out.write = out.mark.held != in.held;
    if (!out.write) {
        if (in.mark) out.mark.before = in.mark->before;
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
                return refuse("The stored state of " + name + " is neither under " + from + " nor under " + to +
                              ". Nothing was changed. To let " + name + " begin without its former state, start with --start-fresh " +
                              name + ".");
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
        out.mark.names = InstanceNames(names);
        out.mark.held = finish();
        out.write = out.mark.held != in.held;
        if (!out.write) return out;
    }

    // Back to the configuration that a logosd last ran with, if the held one never came so far and moved nothing.
    out.mark.before = SessionMark::Before{in.held, in.mark ? encodeMark([&] {
                                              SessionMark m = *in.mark;
                                              m.before.reset();
                                              return m;
                                          }())
                                                           : Bytes()};
    if (in.mark && in.mark->before && readStates() && canGoBack(*in.mark, *states)) out.mark.before = in.mark->before;

    out.keepReplaced = !in.mark || in.mark->held != in.held;
    if (in.mark) {
        const auto rulesOf = [](const Value& c) -> const std::vector<Value>& {
            const Value* policy = c.find("policy");
            return itemsOf(policy ? policy->find("rules") : nullptr);
        };
        const auto& theirs = rulesOf(base);
        for (const Value& r : rulesOf(*held))
            if (std::find(theirs.begin(), theirs.end(), r) == theirs.end()) ++out.rulesByHand;
    }
    return out;
}

}  // namespace logos::launcher
