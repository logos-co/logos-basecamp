#pragma once
// Stands in for the reader of `own-changes` and for `logosctl policy add-rule`: as much of both as the tests need, in the
// form that the reader's own paper gives. What the real ones do is tested with them.

#include "SessionRenewal.h"

#include <algorithm>
#include <cassert>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace standin {

using namespace logos::launcher;
using logos::builtin::InstanceNames;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

inline std::vector<std::string> split(const std::string& text, char at) {
    std::vector<std::string> out;
    std::stringstream in(text);
    for (std::string part; std::getline(in, part, at);)
        if (!part.empty()) out.push_back(part);
    return out;
}
inline std::string joined(const std::vector<std::string>& all, const std::string& with) {
    std::string out;
    for (const auto& one : all) out += (out.empty() ? "" : with) + one;
    return out;
}

struct Reader {
    std::string file;                                   // own-changes
    std::map<std::string, std::string> builtIns;        // instance by its first name: module
    std::map<std::string, std::vector<std::uint8_t>> contracts;   // by name: every byte of the root; the present version first
    std::vector<KnownApp> apps;
    std::string broken;                                 // the reader itself fails
    int reads = 0, runs = 0;

    static std::string rootIn(const Value& scope) {
        const Value* c = scope.find("contract");
        const Value* bytes = c ? c->find("schema_root") : nullptr;
        std::string out;
        if (bytes)
            for (const std::uint8_t b : bytes->data()) (out += "0123456789abcdef"[b >> 4u]) += "0123456789abcdef"[b & 15u];
        return out;
    }
    bool isAppsContract(const std::string& name) const {
        return std::any_of(apps.begin(), apps.end(), [&](const KnownApp& a) { return a.contracts.count(name) != 0u; });
    }
    bool isApps(const std::string& module) const {
        return std::any_of(apps.begin(), apps.end(), [&](const KnownApp& a) {
            return std::find(a.modules.begin(), a.modules.end(), module) != a.modules.end();
        });
    }
    static std::string root(std::uint8_t b) {
        std::string out;
        for (int i = 0; i < 32; ++i) (out += "0123456789abcdef"[b >> 4u]) += "0123456789abcdef"[b & 15u];
        return out;
    }
    static Bytes fromHex(const std::string& hex) {
        Bytes out;
        for (std::size_t i = 0; i + 1u < hex.size(); i += 2u) out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
        return out;
    }
    std::string nameOf(const std::string& hex) const {
        for (const auto& [name, versions] : contracts)
            for (const std::uint8_t b : versions)
                if (root(b) == hex) return name;
        return {};
    }
    static std::string option(const std::vector<std::string>& words, const std::string& name) {
        for (const auto& w : words)
            if (w.rfind("--" + name + "=", 0) == 0) return w.substr(name.size() + 3u);
        return {};
    }

    OwnLine read(const std::string& text, std::uint64_t number, bool taken, const InstanceNames& names) const {
        OwnLine l;
        l.number = number;
        l.taken = taken;
        l.shown = text;
        auto words = split(text, ' ');
        if (words.size() == 2u && words[0] == "kept-rule") {
            l.key = "k:" + text;
            const auto rule = logos::sdk::cbor::decode(fromHex(words[1]));
            if (!rule || !rule->is(Kind::Map) || !rule->find("kind") || rule->find("kind")->text_view() != "deny") {
                l.faults.push_back({"form", "", "that is no rule that forbids something"});
                return l;
            }
            l.kind = "deny";
            l.kept = fromHex(words[1]);
            const std::string name = nameOf(rootIn(rule->find("scopes")->items().front()));
            if (isAppsContract(name)) l.names.push_back({"contract", {}, {}, {}, name});
            return l;
        }
        if (words.size() < 2u || words[0] != "policy" || words[1] != "add-rule") {
            l.shown = "…";
            l.faults.push_back({"form", "", "this file takes policy add-rule, nothing else"});
            return l;
        }
        l.key = "k:" + joined(words, " ");
        l.kind = option(words, "kind").empty() ? "allow" : option(words, "kind");
        const auto unknown = [&l](const std::string& what, const std::string& kind) {
            l.faults.push_back({"unknown", what, "there is no " + kind + " " + what});
        };
        std::vector<std::string> versions;
        std::size_t contractAt = 0;
        for (std::size_t i = 2; i < words.size(); ++i) {
            const auto eq = words[i].find('=');
            const std::string name = words[i].substr(2, eq - 2u), value = words[i].substr(eq + 1u);
            const std::string at = name.substr(0, name.find('-')), what = name.substr(name.find('-') + 1u);
            if (what == "module") {
                for (const auto& m : split(value, ',')) {
                    if (isApps(m)) l.names.push_back({at, m, {}, {}, {}});
                    else if (std::none_of(builtIns.begin(), builtIns.end(), [&m](const auto& b) { return b.second == m; }))
                        unknown(m, "module");
                }
            } else if (what == "package") {
                l.names.push_back({at, {}, value, {}, {}});
                if (std::none_of(apps.begin(), apps.end(), [&](const auto& a) { return a.origin.package == value; }))
                    unknown(value, "package");
            } else if (what == "signer") {
                l.names.push_back({at, {}, {}, value, {}});
            } else if (what == "instance") {
                const std::string first = value.substr(0, value.find("_g"));
                if (value.rfind("m-", 0) == 0) l.faults.push_back({"instance", value, "write the module's name, not " + value});
                else if (builtIns.count(first) == 0u && value != "logosctl") unknown(value, "instance");
                else words[i] = words[i].substr(0, eq + 1u) + (value == "logosctl" ? value : names.present(first));
            } else if (name == "contract") {
                if (isAppsContract(value)) l.names.push_back({"contract", {}, {}, {}, value});
                versions = value.size() == 64u && l.kind == "deny" ? std::vector<std::string>{value} : std::vector<std::string>{};
                if (const auto it = contracts.find(value); it != contracts.end())
                    for (const std::uint8_t b : it->second) versions.push_back(root(b));
                if (versions.empty()) unknown(value, "contract");
                else words[i] = "--contract=" + versions[0], contractAt = i;
            }
        }
        if (!l.faults.empty()) return l;
        l.commands.push_back(words);
        for (std::size_t v = 1; v < versions.size() && l.kind == "deny"; ++v) {   // a deny is for every version
            words[contractAt] = "--contract=" + versions[v];
            l.commands.push_back(words);
        }
        return l;
    }
    std::vector<OwnLine> read(const std::string& text, const InstanceNames& names) const {
        std::vector<OwnLine> out;
        std::stringstream in(text);
        bool taken = false;
        std::uint64_t number = 0;
        for (std::string line; std::getline(in, line);) {
            ++number;
            if (line.empty()) taken = false;
            else if (line[0] == '#') taken = taken || line.rfind("# taken over by ", 0) == 0;
            else out.push_back(read(line, number, taken, names));
        }
        return out;
    }

    static Value selector(const std::vector<std::string>& words, const std::string& at) {
        std::vector<Entry> all;
        for (const char* what : {"instance", "module", "package", "signer"}) {
            std::vector<Value> values;
            for (const auto& v : split(option(words, at + "-" + what), ','))
                values.push_back(std::string(what) == "signer" ? Value::bytes(Bytes(48u, static_cast<std::uint8_t>(std::stoi(v.substr(0, 2), nullptr, 16))))
                                                               : Value::text(v));
            if (!values.empty()) all.push_back(Entry{Value::text(std::string(what) + "s"), Value::array(std::move(values))});
        }
        return Value::map(std::move(all));
    }
    std::optional<Value> gives(const std::vector<std::string>& words, std::string* why) {
        ++runs;
        if (!option(words, "refuse").empty()) {
            *why = "logosctl does not take it";
            return std::nullopt;
        }
        const std::string kind = option(words, "kind"), scope = option(words, "scope"), action = option(words, "action");
        std::vector<Entry> s{Entry{Value::text("kind"), Value::text(scope.empty() ? "provider-access" : scope)}};
        if (!action.empty()) s.push_back(Entry{Value::text("actions"), Value::array({Value::text(action)})});
        if (scope.empty()) s.push_back(Entry{Value::text("contract"), Value::map({Entry{Value::text("schema_root"), Value::bytes(fromHex(option(words, "contract")))}})});
        else if (!option(words, "method").empty()) s.push_back(Entry{Value::text("methods"), Value::array({Value::text(option(words, "method"))})});
        if (const Value v = selector(words, "provider"); !v.entries().empty()) s.push_back(Entry{Value::text("providers"), v});
        if (const Value v = selector(words, "target"); !v.entries().empty()) s.push_back(Entry{Value::text("targets"), v});
        const auto rule = logos::sdk::cbor::decode(logos::sdk::cbor::encode(
            Value::map({Entry{Value::text("kind"), Value::text(kind.empty() ? "allow" : kind)},
                        Entry{Value::text("scopes"), Value::array({Value::map(std::move(s))})},
                        Entry{Value::text("subject"), selector(words, "subject")}})));
        assert(rule);   // in the order that a policy has its keys
        return *rule;
    }
    // From a rule to a line: what the tests write by hand.
    RenewalInput::OwnReader::Written written(const Value& rule, const InstanceNames& names) const {
        std::vector<std::string> words{"policy", "add-rule", "--kind=" + std::string(rule.find("kind")->text_view())};
        const auto selected = [&words](const Value* v, const std::string& at) {
            if (!v || !v->is(Kind::Map)) return;
            for (const Entry& e : v->entries()) {
                std::vector<std::string> all;
                for (const Value& one : e.value.items()) all.emplace_back(one.is(Kind::Text) ? one.text_view() : "?");
                const std::string what(e.key.text_view());
                words.push_back("--" + at + "-" + what.substr(0, what.size() - 1u) + "=" + joined(all, ","));
            }
        };
        const auto& scopes = rule.find("scopes") ? rule.find("scopes")->items() : std::vector<Value>{};
        if (scopes.size() != 1u) return {{}, {}, std::to_string(scopes.size()) + " scopes"};
        selected(rule.find("subject"), "subject");
        const Value& s = scopes.front();
        if (s.find("kind")->text_view() != "provider-access") words.push_back("--scope=" + std::string(s.find("kind")->text_view()));
        if (const Value* a = s.find("actions")) words.push_back("--action=" + std::string(a->items().front().text_view()));
        if (const Value* m = s.find("methods")) words.push_back("--method=" + std::string(m->items().front().text_view()));
        if (const std::string root = rootIn(s); !root.empty()) {
            const std::string name = nameOf(root);
            if (name.empty() && words[2] != "--kind=deny") return {{}, {}, "the contract " + root + ", which nothing here has"};
            words.push_back("--contract=" + (name.empty() ? root : name));
        }
        selected(s.find("providers"), "provider");
        selected(s.find("targets"), "target");
        const OwnLine l = read(joined(words, " "), 1, false, names);
        return l.faults.empty() ? RenewalInput::OwnReader::Written{l.shown, l.commands, {}}
                                : RenewalInput::OwnReader::Written{{}, {}, l.faults.front().text};
    }

    static std::string text(const std::vector<OwnBlock>& blocks) {
        std::string out;
        for (const OwnBlock& b : blocks) {
            out += "\n";
            for (const auto& c : b.comment) out += "# " + c + "\n";
            for (const auto& l : b.lines) out += l + "\n";
        }
        return out;
    }
    RenewalInput::OwnReader reader() {
        RenewalInput::OwnReader r;
        r.lines = [this](const InstanceNames& names, const std::vector<OwnBlock>& add, std::string* why) -> std::optional<std::vector<OwnLine>> {
            ++reads;
            *why = broken;
            return broken.empty() ? std::optional(read(file + text(add), names)) : std::nullopt;
        };
        r.written = [this](const InstanceNames& names, const std::vector<Value>& rules, std::string*) {
            std::vector<RenewalInput::OwnReader::Written> all;
            for (const Value& rule : rules) all.push_back(written(rule, names));
            return std::optional(all);
        };
        r.gives = [this](const std::vector<std::string>& words, std::string* why) { return gives(words, why); };
        r.apps = [this](std::string*) { return std::optional(apps); };
        return r;
    }
};

}  // namespace standin
