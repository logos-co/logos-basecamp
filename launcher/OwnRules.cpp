#include "OwnRules.h"

#include "Json.h"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace logos::launcher {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

std::string textOf(const Value* v) {
    return v && v->is(Kind::Text) ? std::string(v->text_view()) : std::string();
}
const std::vector<Value>& itemsOf(const Value* v) {
    static const std::vector<Value> none;
    return v && v->is(Kind::Array) ? v->items() : none;
}
void set(Value& map, std::string_view key, Value value) {
    if (Value* there = map.find_mut(key)) *there = std::move(value);
    else map.entries().push_back(Entry{Value::text(key), std::move(value)});
}
bool has(const std::vector<std::string>& all, const std::string& one) {
    return std::find(all.begin(), all.end(), one) != all.end();
}

// How the app that a line is for stands now.
enum class State {
    There,
    Gone,
    Another,   // the name has another package or key
    Several,   // the name has had several, and nothing says which one the line is for
    Unknown,   // it is not known who signed it
};
struct Meant {
    State state = State::Gone;
    AppOrigin origin;             // the one that the line is for; none with Several
    std::optional<AppOrigin> now;   // who has the name
};

// Before the name of one, in `boundTo`.
constexpr std::string_view kContract = "contract ", kPackage = "package ";

bool hasName(const KnownApp& a, const std::string& name) {
    if (name.rfind(kContract, 0) == 0) return a.contracts.count(name.substr(kContract.size())) != 0u;
    if (name.rfind(kPackage, 0) == 0) return a.origin.package == name.substr(kPackage.size());
    return has(a.modules, name);
}

// `name`: a module, or a contract or package after its word. A line is for the app that it was first bound to. A new one
// is only bound by itself while its name has had one app: else an allow would pass to another publisher's app by an edit
// of the line, by a second line of the same words, or by a lost mark.
Meant meantBy(const std::string& name, const std::vector<KnownApp>& apps, const OwnRecord* record) {
    std::vector<AppOrigin> had;
    Meant m;
    for (const KnownApp& a : apps) {
        if (!hasName(a, name)) continue;
        if (std::find(had.begin(), had.end(), a.origin) == had.end()) had.push_back(a.origin);
        if (a.there) m.now = a.origin;
    }
    if (record && record->boundTo.count(name) != 0u) m.origin = record->boundTo.at(name);
    else if (had.size() == 1u) m.origin = had.front();
    else {
        m.state = State::Several;
        return m;
    }
    if (!m.now) m.state = m.origin.signer.empty() ? State::Unknown : State::Gone;
    else if (*m.now == m.origin) m.state = m.origin.signer.empty() ? State::Unknown : State::There;
    else m.state = m.now->signer.empty() && m.now->package == m.origin.package ? State::Unknown : State::Another;
    return m;
}

// The selectors of a rule, each with whether it takes a package and a signer beside the module (G295: the targets of
// Runtime Control do not).
std::vector<std::pair<Value*, bool>> selectorsOf(Value& rule) {
    std::vector<std::pair<Value*, bool>> all;
    const auto add = [&all](Value* v, bool bindable) {
        if (v && v->is(Kind::Map)) all.emplace_back(v, bindable);
    };
    for (const char* key : {"subject", "targets", "grants", "audit"}) add(rule.find_mut(key), true);
    if (Value* scopes = rule.find_mut("scopes"); scopes && scopes->is(Kind::Array))
        for (Value& scope : scopes->items()) {
            add(scope.find_mut("providers"), true);
            add(scope.find_mut("targets"), textOf(scope.find("kind")) != "runtime-control");
        }
    return all;
}

// `rule` for the apps that it is meant for, one rule for each: in one rule for two, the module of one would match beside
// the package and key of the other. Nothing where that cannot be said.
void bind(Value rule, const std::vector<KnownApp>& apps, const std::function<Meant(const std::string&)>& meant,
          std::vector<Value>& out) {
    const auto isApps = [&apps](const Value& module) {
        return std::any_of(apps.begin(), apps.end(), [&](const KnownApp& a) { return has(a.modules, textOf(&module)); });
    };
    const std::size_t count = selectorsOf(rule).size();
    for (std::size_t i = 0; i < count; ++i) {
        const auto [selector, bindable] = selectorsOf(rule)[i];
        const std::vector<Value> modules = itemsOf(selector->find("modules"));
        const std::vector<Value> packages = itemsOf(selector->find("packages"));
        // The line says itself which one.
        if (selector->find("signers") || (!packages.empty() && (modules.empty() || !bindable))) continue;
        if (!packages.empty()) {
            // Anybody can give a package this name, and logosd does not count it beside a module's (G1461). So the key is added
            // where only one is known. One rule for each package, for the same reason as below.
            if (packages.size() > 1u) {
                for (const Value& p : packages) {
                    set(*selector, "packages", Value::array({p}));
                    bind(rule, apps, meant, out);
                }
                return;
            }
            const Bytes signer = fromHex(meant(std::string(kPackage) + textOf(&packages.front())).origin.signer).value_or(Bytes{});
            if (!signer.empty()) set(*selector, "signers", Value::array({Value::bytes(signer)}));
            continue;
        }
        if (std::none_of(modules.begin(), modules.end(), isApps)) continue;
        if (modules.size() > 1u) {
            std::vector<Value> builtIn;
            for (const Value& m : modules) {
                if (!isApps(m)) {
                    builtIn.push_back(m);
                    continue;
                }
                set(*selector, "modules", Value::array({m}));
                bind(rule, apps, meant, out);
            }
            if (!builtIn.empty()) {
                set(*selector, "modules", Value::array(std::move(builtIn)));
                bind(rule, apps, meant, out);
            }
            return;
        }
        const Meant m = meant(textOf(&modules.front()));
        if (!bindable) {
            if (m.state != State::There) return;
            continue;
        }
        const Bytes signer = fromHex(m.origin.signer).value_or(Bytes{});
        if (signer.empty() || m.origin.package.empty()) return;
        set(*selector, "packages", Value::array({Value::text(m.origin.package)}));
        set(*selector, "signers", Value::array({Value::bytes(signer)}));
    }
    out.push_back(std::move(rule));
}

const char* howItIs(State state) {
    switch (state) {
        case State::There: break;
        case State::Gone: return " is not installed. The rule waits until the same app, from the same publisher, is installed again: ";
        case State::Another:
            return " is installed, but signed with another key or from another package than when you allowed this. That is so after "
                   "its publisher changed the key, and also if the app comes from somebody else. The rule waits: ";
        case State::Several:
            return " has come from more than one publisher or with more than one key, and the rule does not say which one is meant. "
                   "It waits: ";
        case State::Unknown: return " is there, but it is not known who signed it. So the rule is not given to it: ";
    }
    return "";
}

// The roots of the contracts that these rules are about, in hex.
std::set<std::string> rootsOf(const std::vector<Bytes>& rules) {
    std::set<std::string> out;
    for (const Bytes& bytes : rules) {
        const auto rule = logos::sdk::cbor::decode(bytes);
        for (const Value& scope : itemsOf(rule ? rule->find("scopes") : nullptr)) {
            const Value* contract = scope.find("contract");
            const Value* root = contract && contract->is(Kind::Map) ? contract->find("schema_root") : nullptr;
            if (root && root->is(Kind::Bytes)) out.insert(toHex({root->data().begin(), root->data().end()}));
        }
    }
    return out;
}

// Whether one of these rules is for this package by its name alone, whoever signed it.
bool isForAnyKey(const std::vector<Bytes>& rules, const std::string& package) {
    for (const Bytes& bytes : rules) {
        auto rule = logos::sdk::cbor::decode(bytes);
        if (!rule) continue;
        for (const auto& [selector, bindable] : selectorsOf(*rule)) {
            const std::vector<Value> packages = itemsOf(selector->find("packages"));
            if (bindable && !selector->find("signers") && packages.size() == 1u && textOf(&packages.front()) == package) return true;
        }
    }
    return false;
}

// One word for each app that the line names.
void tell(const OwnLine& line, const std::string& at, const std::vector<KnownApp>& apps,
          const std::function<Meant(const std::string&)>& meant, const std::vector<Bytes>& gives, OwnRules& out) {
    const auto itself = [&line](const std::string& where) {   // the line says the package or key there itself
        return std::any_of(line.names.begin(), line.names.end(),
                           [&where](const OwnLine::Named& o) { return o.at == where && (!o.package.empty() || !o.signer.empty()); });
    };
    const auto named = [&line](const std::string& where) {
        return std::count_if(line.names.begin(), line.names.end(), [&where](const OwnLine::Named& o) { return o.at == where; });
    };
    std::map<std::string, std::pair<State, std::string>> told;   // by package, else module: how, and the line to copy
    for (const OwnLine::Named& n : line.names) {
        Meant m;
        std::string who, copyAt;
        if (!n.module.empty() || !n.contract.empty()) {
            // By its contract alone a provider is whoever has that interface.
            const std::string where = n.contract.empty() ? n.at : "provider";
            if (itself(where) || (!n.contract.empty() && named(where) > 0)) continue;
            m = meant(n.contract.empty() ? n.module : std::string(kContract) + n.contract);
            if (!n.contract.empty() && m.state == State::Unknown && m.now == std::optional(m.origin)) continue;
            who = !m.origin.package.empty() ? m.origin.package : n.contract.empty() ? n.module : n.contract;
            if (named(n.at) == 1) copyAt = where;
        } else if (!n.package.empty()) {
            std::vector<std::string> signers;
            bool module = false;
            int packages = 0;
            for (const OwnLine::Named& o : line.names) {
                if (o.at != n.at) continue;
                if (!o.signer.empty()) signers.push_back(o.signer);
                module = module || !o.module.empty();
                packages += o.package.empty() ? 0 : 1;
            }
            who = n.package;
            const Meant its = meant(std::string(kPackage) + n.package);
            if (module && signers.empty() && !its.origin.signer.empty()) {   // the launcher added the key
                m = its;
                if (packages == 1) copyAt = n.at;
            } else {
                for (const KnownApp& a : apps)
                    if (a.there && a.origin.package == n.package)
                        m.state = signers.empty() || has(signers, a.origin.signer) ? State::There : State::Another;
                // The rule applies, so this is a note for the log, at the first start with the line, and nothing for the window.
                if (out.given.back().first && line.kind != "deny" && signers.empty() && its.state == State::Several &&
                    isForAnyKey(gives, n.package)) {
                    const bool one = packages == 1 && its.now && !its.now->signer.empty();
                    out.notes.push_back(at + n.package + " has come from more than one publisher or with more than one key, and the rule does "
                                        "not say which one is meant. It holds for each of them: " + line.shown +
                                        (one ? "\nTo have it for the one that is installed alone, replace the line by this one:\n  " + line.shown +
                                                   " --" + n.at + "-signer=" + its.now->signer : ""));
                }
            }
        } else {
            continue;   // a signer alone names nobody's app
        }
        std::string copy;
        if ((m.state == State::Another || m.state == State::Several) && m.now && !copyAt.empty()) {
            copy = line.shown + (n.package.empty() ? " --" + copyAt + "-package=" + m.now->package : "");
            if (!m.now->signer.empty()) copy += " --" + copyAt + "-signer=" + m.now->signer;
        }
        const auto there = told.find(who);
        if (there == told.end() || there->second.first == State::There) told[who] = {m.state, copy};
    }
    if (line.kind == "deny" && line.oneVersion) {
        const auto roots = rootsOf(gives);
        for (const OwnLine::Named& n : line.names)
            for (const KnownApp& a : apps) {
                const auto its = a.contracts.find(n.contract);
                if (!a.there || its == a.contracts.end() || roots.count(its->second) != 0u) continue;
                ++out.news[a.origin.package].former;
                out.said.push_back(at + a.origin.package + " has another version of " + n.contract +
                                   " now. The rule is for the one that you had, and does not follow: " + line.shown);
            }
    }
    for (const auto& [who, how] : told) {
        const auto& [state, copy] = how;
        if (line.kind == "deny") {
            // It holds for whoever has the name, so only an app that is not there is worth a word.
            const bool there = std::any_of(apps.begin(), apps.end(), [&name = who](const KnownApp& a) {
                return a.there && (a.origin.package == name || has(a.modules, name) || a.contracts.count(name) != 0u);
            });
            if (there || state == State::There || state == State::Another) continue;
            ++out.news[who].stay;
            if (line.oneVersion) ++out.news[who].oneVersion;
            out.said.push_back(at + who + " is not installed. The rule stays in force" +
                               (line.oneVersion ? ", for the version that you had: " : ": ") + line.shown);
            continue;
        }
        if (state == State::There) continue;
        OwnRules::News& news = out.news[who];
        ++(state == State::Gone ? news.wait : state == State::Another ? news.another : state == State::Several ? news.several : news.unknown);
        out.said.push_back(at + who + howItIs(state) + line.shown +
                           (copy.empty() ? "" : "\nIf you trust the one that is installed, replace the line by this one:\n  " + copy));
    }
}

}  // namespace

void givePresentNames(Value& rule, const std::map<std::string, std::string>& renamed) {
    for (const auto& [selector, bindable] : selectorsOf(rule)) {
        Value* instances = selector->find_mut("instances");
        if (!instances || !instances->is(Kind::Array)) continue;
        for (Value& i : instances->items())
            if (const auto it = renamed.find(textOf(&i)); it != renamed.end()) i = Value::text(it->second);
        // A policy has every list in the order of its bytes.
        std::sort(instances->items().begin(), instances->items().end(),
                  [](const Value& a, const Value& b) { return logos::sdk::cbor::encode(a) < logos::sdk::cbor::encode(b); });
    }
}

OwnRules ownRules(const OwnRulesInput& in) {
    OwnRules out;
    for (OwnLine line : in.lines) {
        const std::string at = "own-changes, line " + std::to_string(line.number) + ": ";
        const auto known = std::find_if(in.before.begin(), in.before.end(),
                                        [&line](const OwnRecord& r) { return !r.key.empty() && r.key == line.key; });
        const OwnRecord* record = known == in.before.end() ? nullptr : &*known;
        std::map<std::string, Meant> asked;
        const std::function<Meant(const std::string&)> meant = [&](const std::string& name) {
            const auto there = asked.find(name);
            return there != asked.end() ? there->second : asked.emplace(name, meantBy(name, in.apps, record)).first->second;
        };
        // The names that built-ins had when the line was last read are retired.
        std::vector<Bytes> last;
        if (record)
            for (const Bytes& r : record->rules)
                if (auto v = logos::sdk::cbor::decode(r)) {
                    givePresentNames(*v, in.renamed);
                    last.push_back(logos::sdk::cbor::encode(*v));
                    if (line.kind.empty()) line.kind = textOf(v->find("kind"));   // it cannot be read any more
                }

        std::vector<std::string> faults;
        bool form = false;
        for (const OwnLine::Fault& f : line.faults) {
            faults.push_back(f.text);
            form = form || f.kind == "form";
        }
        std::vector<Value> rules;
        if (faults.empty() && line.kept) {
            if (auto rule = logos::sdk::cbor::decode(*line.kept)) {
                givePresentNames(*rule, in.renamed);
                rules.push_back(std::move(*rule));
            }
        } else if (faults.empty()) {
            for (const auto& words : line.commands) {
                std::string why;
                if (auto rule = in.gives(words, &why)) rules.push_back(std::move(*rule));
                else faults.push_back(why);
            }
        }

        OwnRules::Given now{line.number, line.shown, !record && !line.taken, {line.key, {}, {}, false, false}, {}};
        if (record) now.record = *record;
        for (const OwnLine::Named& n : line.names)
            if (!n.contract.empty()) now.contracts.insert(n.contract);
        for (const OwnLine::Fault& f : line.faults)
            if (f.kind == "unknown" && !f.what.empty()) now.contracts.insert(f.what);
        if (!faults.empty()) {
            // One that the launcher wrote is no mistake of the person's, unless somebody made something else of it.
            if (!record && (!line.taken || form)) {
                for (const std::string& f : faults) out.faults.push_back(at + f + "\n  " + line.shown);
                continue;
            }
            ++out.asBefore;
            out.said.push_back(at + faults.front() + ". " + (record ? "What it gave last still holds" : "It does nothing now") + ": " +
                               line.shown);
            if (!record) continue;
            now.asBefore = true;
            now.record.rules = std::move(last);
        } else if (line.kind == "deny") {
            // For whoever has the name, and for every version of a contract that it was ever for: the present one can
            // extend an earlier one, and the app then serves both.
            now.record.rules.clear();
            for (const Value& r : rules) now.record.rules.push_back(logos::sdk::cbor::encode(r));
            now.former = rootsOf(last);
            for (const std::string& root : rootsOf(now.record.rules)) now.former.erase(root);
            for (Bytes& r : last)
                if (std::find(now.record.rules.begin(), now.record.rules.end(), r) == now.record.rules.end())
                    now.record.rules.push_back(std::move(r));
        } else {
            // The name of an app's contract gives the root of whoever has that name. The line is for one of them.
            bool wait = false, asLast = false;
            for (const OwnLine::Named& n : line.names) {
                if (n.contract.empty() || std::any_of(line.names.begin(), line.names.end(), [](const OwnLine::Named& o) {
                        return o.at == "provider" && (!o.package.empty() || !o.signer.empty());
                    }))
                    continue;
                const Meant m = meant(std::string(kContract) + n.contract);
                wait = wait || m.state == State::Several;
                asLast = asLast || m.state == State::Another || (m.state == State::Unknown && m.now && !(*m.now == m.origin));
            }
            if (!asLast || !record) last.clear();
            if (!wait && !asLast) {
                std::vector<Value> bound;
                for (Value& r : rules) bind(std::move(r), in.apps, meant, bound);
                for (const Value& r : bound) last.push_back(logos::sdk::cbor::encode(r));
            }
            now.record.rules = std::move(last);
            for (const auto& [name, m] : asked)
                if (m.state != State::Several && (!m.origin.signer.empty() || name.rfind(kContract, 0) == 0))
                    now.record.boundTo[name] = m.origin;
        }
        if (now.first)
            for (const std::string& note : line.notes) out.notes.push_back(at + note + ":\n  " + line.shown);
        out.given.push_back(std::move(now));
        tell(line, at, in.apps, meant, out.given.back().record.rules, out);
    }
    return out;
}

namespace {

std::vector<Bytes> deniesOf(const OwnRules::Given& g) {
    std::vector<Bytes> denies;
    std::copy_if(g.record.rules.begin(), g.record.rules.end(), std::back_inserter(denies), [](const Bytes& bytes) {
        const auto rule = logos::sdk::cbor::decode(bytes);
        return rule && textOf(rule->find("kind")) == "deny";
    });
    return denies;
}

std::map<std::string, std::string> namesByRoot(const std::vector<KnownApp>& apps) {
    std::map<std::string, std::string> out;
    for (const KnownApp& a : apps)
        for (const auto& [name, root] : a.contracts) out.emplace(root, name);
    return out;
}

}  // namespace

std::vector<UnmatchedDeny> unmatchedDenies(const std::vector<OwnRules::Given>& given, const std::vector<KnownApp>& apps,
                                           const std::map<std::string, std::string>& basecamps, const std::set<std::string>& notApps) {
    std::set<std::string> known, names;
    for (const auto& [name, root] : basecamps) known.insert(root);
    for (const KnownApp& a : apps) {
        names.insert(a.modules.begin(), a.modules.end());
        for (const auto& [name, root] : a.contracts) known.insert(root);
    }
    std::vector<UnmatchedDeny> out;
    for (const OwnRules::Given& g : given) {
        if (g.record.leftOut || !g.contracts.empty()) continue;   // that a name in a line is not known is said there
        for (const std::string& root : rootsOf(deniesOf(g)))
            if (known.count(root) == 0u && g.former.count(root) == 0u) out.push_back({"contract " + root, g.shown});
        std::set<std::string> told;
        for (const ownrules::ModuleDeny& d : deniedModules({g}, notApps))
            if (names.count(d.module) == 0u && told.insert(d.module).second) out.push_back({"module " + d.module, g.shown});
    }
    return out;
}

std::vector<ownrules::ModuleDeny> deniedModules(const std::vector<OwnRules::Given>& given, const std::set<std::string>& notApps) {
    const auto orAny = [](const Value* list, const auto& read) {
        std::vector<std::string> out;
        for (const Value& v : itemsOf(list)) out.push_back(read(v));
        return out.empty() ? std::vector<std::string>{{}} : out;
    };
    std::vector<ownrules::ModuleDeny> out;
    for (const OwnRules::Given& g : given) {
        if (g.record.leftOut) continue;
        for (const Bytes& bytes : deniesOf(g)) {
            auto rule = logos::sdk::cbor::decode(bytes);
            for (const auto& [selector, bindable] : selectorsOf(*rule)) {
                const auto packages = orAny(selector->find("packages"), [](const Value& v) { return textOf(&v); });
                const auto signers = orAny(selector->find("signers"), [](const Value& v) {
                    return v.is(Kind::Bytes) ? toHex({v.data().begin(), v.data().end()}) : std::string();
                });
                for (const Value& m : itemsOf(selector->find("modules")))
                    for (const std::string& package : packages)
                        for (const std::string& signer : signers) {
                            const ownrules::ModuleDeny one{textOf(&m), package, signer, g.shown};
                            if (notApps.count(one.module) != 0u || one.module.rfind("logos_", 0) == 0) continue;   // the prefix is logosd's
                            if (std::none_of(out.begin(), out.end(), [&one](const ownrules::ModuleDeny& d) {
                                    return d.module == one.module && d.package == one.package && d.signer == one.signer;
                                }))
                                out.push_back(one);
                        }
            }
        }
    }
    return out;
}

std::vector<LostModule> lostModules(const std::vector<KnownApp>& apps, const std::vector<ownrules::ModuleDeny>& denied) {
    std::vector<LostModule> out;
    for (const KnownApp& a : apps) {
        if (!a.there) continue;
        std::set<std::string> told;
        for (const KnownApp& other : apps)
            if (other.origin == a.origin)
                if (const auto* d = ownrules::moduleLost(a.origin.package, a.origin.signer, other.modules, a.modules, denied); d && told.insert(d->module).second)
                    out.push_back({a.origin.package, *d, a.modules});
    }
    return out;
}

std::map<std::string, std::set<std::string>> deniedContracts(const std::vector<OwnRules::Given>& given, const std::vector<KnownApp>& apps,
                                                             bool follow) {
    const auto nameOf = namesByRoot(apps);
    std::map<std::string, std::set<std::string>> out;
    for (const OwnRules::Given& g : given) {
        if (g.record.leftOut) continue;
        const std::vector<Bytes> denies = deniesOf(g);
        const auto roots = rootsOf(denies);
        if (!denies.empty())
            for (const std::string& name : g.contracts) out[name].insert(roots.begin(), roots.end());
        for (const std::string& root : roots)
            if (const auto it = nameOf.find(root); it != nameOf.end()) out[it->second].insert(root);
    }
    if (!follow) return out;
    // Also the versions that such a rule leaves alone: one of a kept rule, or a method that a new version does not have.
    // Else their app would never open again.
    for (const KnownApp& a : apps)
        for (const auto& [name, root] : a.contracts)
            if (const auto it = out.find(name); it != out.end() && a.undescribed.count(root) == 0u) it->second.insert(root);
    return out;
}

std::map<std::string, std::string> rulesOfDenied(const std::vector<OwnRules::Given>& given, const std::vector<KnownApp>& apps) {
    const auto nameOf = namesByRoot(apps);
    std::map<std::string, std::string> out;
    for (const OwnRules::Given& g : given) {
        const std::vector<Bytes> denies = deniesOf(g);
        if (g.record.leftOut || denies.empty()) continue;
        for (const std::string& name : g.contracts) out.emplace(name, g.shown);
        for (const std::string& root : rootsOf(denies))
            if (const auto it = nameOf.find(root); it != nameOf.end()) out.emplace(it->second, g.shown);
    }
    return out;
}

std::vector<LostContract> lostContracts(const std::vector<KnownApp>& apps, const std::map<std::string, std::set<std::string>>& denied) {
    std::vector<LostContract> out;
    for (const KnownApp& a : apps) {
        if (!a.there) continue;
        std::set<std::string> lost;
        for (const KnownApp& other : apps)
            if (other.origin == a.origin)
                for (std::string& name : ownrules::namesLost(other.contracts, a.contracts, denied)) lost.insert(std::move(name));
        std::vector<std::string> names;
        for (const auto& [name, root] : a.contracts) names.push_back(name);
        for (const std::string& name : lost) out.push_back({a.origin.package, name, names});
    }
    return out;
}

std::map<std::string, bool> controlledModules(const std::vector<OwnRules::Given>& given) {
    std::map<std::string, bool> out;
    for (const OwnRules::Given& g : given)
        for (const Bytes& bytes : g.record.rules) {
            auto rule = logos::sdk::cbor::decode(bytes);
            if (g.record.leftOut || !rule || textOf(rule->find("kind")) == "deny") continue;
            for (const auto& [selector, bindable] : selectorsOf(*rule))
                if (!bindable)
                    for (const Value& m : itemsOf(selector->find("modules"))) {
                        bool& restartHelps = out.emplace(textOf(&m), true).first->second;
                        restartHelps = restartHelps && !g.asBefore;
                    }
        }
    return out;
}

std::vector<Value> apart(const std::vector<Value>& rules) {
    std::vector<Value> out;
    for (const Value& r : rules) {
        const auto& scopes = itemsOf(r.find("scopes"));
        const bool whole = textOf(r.find("kind")) != "deny" && std::any_of(scopes.begin(), scopes.end(), [](const Value& s) {
                               return textOf(s.find("kind")) == "permission";
                           });
        if (whole || scopes.size() < 2u) {
            out.push_back(r);
            continue;
        }
        for (const Value& s : scopes) {
            out.push_back(r);
            set(out.back(), "scopes", Value::array({s}));
        }
    }
    return out;
}

RulesByHand rulesByHand(const std::vector<Value>& held, const std::vector<Value>& packaged, const std::vector<Bytes>& own) {
    const auto keys = [](const std::vector<Value>& rules) {
        std::set<Bytes> all;
        for (const Value& r : apart(rules)) all.insert(logos::sdk::cbor::encode(r));
        return all;
    };
    const std::set<Bytes> theirs = keys(packaged), there = keys(held);
    std::set<Bytes> known = theirs;
    for (const Bytes& r : own)
        if (const auto v = logos::sdk::cbor::decode(r)) known.merge(keys({*v}));
    RulesByHand out;
    for (const Value& r : apart(held)) {
        if (!known.insert(logos::sdk::cbor::encode(r)).second) continue;
        (textOf(r.find("kind")) == "deny" ? out.denies : out.others).push_back(r);
    }
    for (const Value& r : apart(packaged))
        if (there.count(logos::sdk::cbor::encode(r)) == 0u) out.takenOut.push_back(r);
    return out;
}

Value recordsValue(const std::vector<OwnRecord>& records) {
    std::vector<Value> all;
    for (const OwnRecord& r : records) {
        std::vector<Entry> bound;
        for (const auto& [module, origin] : r.boundTo)
            bound.push_back(Entry{Value::text(module), Value::map({Entry{Value::text("package"), Value::text(origin.package)},
                                                                   Entry{Value::text("signer"), Value::text(origin.signer)}})});
        std::vector<Value> rules;
        for (const Bytes& rule : r.rules) rules.push_back(Value::bytes(rule));
        all.push_back(Value::map({Entry{Value::text("bound_to"), Value::map(std::move(bound))},
                                  Entry{Value::text("key"), Value::text(r.key)},
                                  Entry{Value::text("left_out"), Value::boolean(r.leftOut)},
                                  Entry{Value::text("rules"), Value::array(std::move(rules))},
                                  Entry{Value::text("told"), Value::boolean(r.told)}}));
    }
    return Value::array(std::move(all));
}

std::vector<OwnRecord> recordsFrom(const Value* v) {
    std::vector<OwnRecord> out;
    for (const Value& item : itemsOf(v)) {
        const auto is = [&item](const char* key) {
            const Value* v = item.find(key);
            return v && v->is(Kind::Bool) && v->as_bool();
        };
        OwnRecord r{textOf(item.find("key")), {}, {}, is("left_out"), is("told")};
        if (const Value* bound = item.find("bound_to"); bound && bound->is(Kind::Map))
            for (const Entry& e : bound->entries())
                r.boundTo[textOf(&e.key)] = {textOf(e.value.find("package")), textOf(e.value.find("signer"))};
        for (const Value& rule : itemsOf(item.find("rules")))
            if (rule.is(Kind::Bytes)) r.rules.emplace_back(rule.data().begin(), rule.data().end());
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace logos::launcher
