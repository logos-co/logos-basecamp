#pragma once
// Stands in for the reader of `own-changes` and for `logosctl policy add-rule`: as much of both as the tests need, in the
// form that the reader's own paper gives. What the real ones do is tested with them.

#include "Json.h"
#include "LinkDelivery.h"
#include "SessionRenewal.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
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
            l.oneVersion = true;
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
                for (const auto& p : split(value, ',')) {
                    l.names.push_back({at, {}, p, {}, {}});
                    if (std::none_of(apps.begin(), apps.end(), [&](const auto& a) { return a.origin.package == p; })) unknown(p, "package");
                }
            } else if (what == "signer") {
                l.names.push_back({at, {}, {}, value, {}});
            } else if (what == "instance") {
                const std::string first = value.substr(0, value.find("_g"));
                if (value.rfind("m-", 0) == 0 && l.kind == "deny") l.notes.push_back("the name " + value + " is for this installation alone");
                else if (value.rfind("m-", 0) == 0) l.faults.push_back({"instance", value, "write the module's name, not " + value});
                else if (builtIns.count(first) == 0u && value != "logosctl") unknown(value, "instance");
                else words[i] = words[i].substr(0, eq + 1u) + (value == "logosctl" ? value : names.present(first));
            } else if (name == "contract") {
                if (isAppsContract(value)) l.names.push_back({"contract", {}, {}, {}, value});
                l.oneVersion = value.size() == 64u;
                if (l.oneVersion && l.kind == "deny") l.notes.push_back("it is for one version of a contract");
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
        std::vector<Entry> all{Entry{Value::text("kind"), Value::text(kind.empty() ? "allow" : kind)},
                               Entry{Value::text("scopes"), Value::array({Value::map(std::move(s))})},
                               Entry{Value::text("subject"), selector(words, "subject")}};
        if (kind == "issue") all.push_back(Entry{Value::text("targets"), selector(words, "recipient")});
        const auto rule = logos::sdk::cbor::decode(logos::sdk::cbor::encode(Value::map(std::move(all))));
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
        if (scopes.size() != 1u) return {{}, {}, false, std::to_string(scopes.size()) + " scopes"};
        selected(rule.find("subject"), "subject");
        const Value& s = scopes.front();
        if (s.find("kind")->text_view() != "provider-access") words.push_back("--scope=" + std::string(s.find("kind")->text_view()));
        if (const Value* a = s.find("actions")) words.push_back("--action=" + std::string(a->items().front().text_view()));
        if (const Value* m = s.find("methods")) words.push_back("--method=" + std::string(m->items().front().text_view()));
        if (const std::string root = rootIn(s); !root.empty()) {
            const std::string name = nameOf(root);
            if (name.empty() && words[2] != "--kind=deny") return {{}, {}, false, "the contract " + root + ", which nothing here has"};
            words.push_back("--contract=" + (name.empty() ? root : name));
        }
        selected(s.find("providers"), "provider");
        selected(s.find("targets"), "target");
        const OwnLine l = read(joined(words, " "), 1, false, names);
        return l.faults.empty() ? RenewalInput::OwnReader::Written{l.shown, l.commands, l.oneVersion, {}}
                                : RenewalInput::OwnReader::Written{{}, {}, false, l.faults.front().text};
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
    static InstanceNames instances(const OwnNames& names) {
        std::vector<InstanceNames::Named> all;
        for (const auto& b : names.builtIns) all.push_back({b.first, b.present, {}});
        return InstanceNames(std::move(all));
    }
    RenewalInput::OwnReader reader() {
        RenewalInput::OwnReader r;
        r.lines = [this](const OwnNames& names, const std::vector<OwnBlock>& add, std::string* why) -> std::optional<std::vector<OwnLine>> {
            ++reads;
            *why = broken;
            return broken.empty() ? std::optional(read(file + text(add), instances(names))) : std::nullopt;
        };
        r.written = [this](const OwnNames& names, const std::vector<Value>& rules, std::string*) {
            std::vector<RenewalInput::OwnReader::Written> all;
            for (const Value& rule : rules) all.push_back(written(rule, instances(names)));
            return std::optional(all);
        };
        r.gives = [this](const std::vector<std::string>& words, std::string* why) { return gives(words, why); };
        return r;
    }
};

// The same as the program `own-rules-reader`, and `logosctl policy` beside it: JSON in, JSON out. It holds the caller to
// the form: every field is there, and no other.
struct Program {
    std::vector<std::string> calls;
    std::set<std::string> unreadable;                 // roots of descriptions that it does not take
    std::string otherForm;                            // the call that is answered in another form
    std::function<void()> beforeAdd = [] {};
    std::vector<OwnBlock> added;
    Value lastTable = Value::map({}), lastInput = Value::map({});

    static const Value& field(const Value& v, const std::string& name) {
        assert(v.find(name));
        return *v.find(name);
    }
    static void only(const Value& v, std::set<std::string> names) {
        for (const Entry& e : v.entries()) assert(names.erase(std::string(e.key.text_view())) == 1u);
        assert(names.empty());
    }
    static std::string text(const Value& v) { return std::string(v.text_view()); }
    static std::vector<std::string> list(const Value& v) {
        std::vector<std::string> out;
        for (const Value& i : v.items()) out.push_back(text(i));
        return out;
    }
    static Value list(const std::vector<std::string>& all) {
        std::vector<Value> out;
        for (const auto& one : all) out.push_back(Value::text(one));
        return Value::array(std::move(out));
    }
    static Value orNull(const std::string& s) { return s.empty() ? jsonNull() : Value::text(s); }
    static std::optional<std::string> file(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return std::nullopt;
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    static std::string digest(const std::string& s) { return "d" + std::to_string(std::hash<std::string>{}(s)); }

    struct Refused {
        int code;
        std::string why;
    };
    void check(const Value& contracts, bool inTable) const {
        for (const Value& c : contracts.items()) {
            only(c, inTable ? std::set<std::string>{"file", "interfaces", "name", "names", "root", "version"}
                            : std::set<std::string>{"file", "interfaces", "name", "root", "version"});
            const std::string root = text(field(c, "root"));
            assert(text(field(c, "file")).find(root) != std::string::npos && file(text(field(c, "file"))));
            if (unreadable.count(root) != 0u) throw Refused{2, "table.contracts[?] cannot be read"};
        }
    }
    static Reader reader(const Value& table, InstanceNames* names) {
        only(table, {"contracts", "instances", "modules", "others", "unlasting"});
        Reader r;
        std::vector<InstanceNames::Named> all;
        for (const Value& i : field(table, "instances").items()) {
            only(i, {"base", "module", "present"});
            r.builtIns[text(field(i, "base"))] = text(field(i, "module"));
            all.push_back({text(field(i, "base")), text(field(i, "present")), {}});
        }
        *names = InstanceNames(std::move(all));
        r.apps.push_back({});   // it names every contract of the table, Basecamp's own as well
        for (const Value& c : field(table, "contracts").items()) {
            r.contracts[text(field(c, "name"))].push_back(Reader::fromHex(text(field(c, "root"))).front());
            r.apps.front().contracts[text(field(c, "name"))] = text(field(c, "root"));
        }
        for (const Value& m : field(table, "modules").items()) {
            only(m, {"module", "package", "signers"});
            r.apps.push_back({{text(field(m, "package")), {}}, {text(field(m, "module"))}, {}, false, {}});
        }
        return r;
    }
    static std::vector<OwnBlock> blocks(const Value& v) {
        std::vector<OwnBlock> out;
        for (const Value& b : v.items()) {
            only(b, {"comment", "lines"});
            out.push_back({list(field(b, "comment")), list(field(b, "lines"))});
        }
        return out;
    }
    static Value said(const OwnLine& l) {
        std::vector<Value> commands, names, faults;
        for (const auto& c : l.commands) commands.push_back(list(c));
        for (const auto& n : l.names)
            names.push_back(Value::map({Entry{Value::text("at"), Value::text(n.at)}, Entry{Value::text("module"), orNull(n.module)},
                                        Entry{Value::text("package"), orNull(n.package)}, Entry{Value::text("signer"), orNull(n.signer)},
                                        Entry{Value::text("contract"), orNull(n.contract)}}));
        for (const auto& f : l.faults)
            faults.push_back(Value::map({Entry{Value::text("class"), Value::text(f.kind)}, Entry{Value::text("what"), orNull(f.what)},
                                         Entry{Value::text("text"), Value::text(f.text)}}));
        return Value::map({Entry{Value::text("number"), Value::uint(l.number)}, Entry{Value::text("taken"), Value::boolean(l.taken)},
                           Entry{Value::text("key"), orNull(l.key)}, Entry{Value::text("shown"), Value::text(l.shown)},
                           Entry{Value::text("kind"), orNull(l.kind)}, Entry{Value::text("commands"), Value::array(std::move(commands))},
                           Entry{Value::text("kept"), l.kept ? Value::bytes(*l.kept) : jsonNull()}, Entry{Value::text("names"), Value::array(std::move(names))},
                           Entry{Value::text("fixed"), l.oneVersion ? list({"contract"}) : list(std::vector<std::string>{})},
                           Entry{Value::text("notes"), list(l.notes)}, Entry{Value::text("faults"), Value::array(std::move(faults))}});
    }
    Value answer(const std::string& call, const Value& in) {
        const Entry form{Value::text("form"), Value::uint(1u)};
        lastInput = in;
        if (call == "contracts") {
            only(in, {"contracts", "form"});
            check(field(in, "contracts"), false);
            return Value::map({form});
        }
        assert(text(field(in, "caller")) == "Logos Basecamp");
        lastTable = field(in, "table");
        check(field(lastTable, "contracts"), true);
        InstanceNames names;
        Reader r = reader(lastTable, &names);
        if (call == "lines") {
            only(in, {"caller", "form", "rules", "table"});
            std::vector<Value> rules;
            for (const Value& rule : field(in, "rules").items()) {
                const auto w = r.written(*logos::sdk::cbor::decode(Reader::fromHex(text(rule))), names);
                std::vector<Value> commands;
                for (const auto& c : w.commands) commands.push_back(list(c));
                rules.push_back(Value::map({Entry{Value::text("line"), orNull(w.text)}, Entry{Value::text("commands"), Value::array(std::move(commands))},
                                            Entry{Value::text("fixed"), w.oneVersion ? list({"contract"}) : list(std::vector<std::string>{})},
                                            Entry{Value::text("why"), orNull(w.why)}}));
            }
            return Value::map({form, Entry{Value::text("rules"), Value::array(std::move(rules))}});
        }
        const std::string path = text(field(in, "file"));
        const auto now = file(path);
        if (call == "read") {
            only(in, {"add", "caller", "file", "form", "settings", "table"});
            assert(!field(in, "settings").as_bool());
            const Value add = field(in, "add");
            std::vector<Value> lines;
            for (const OwnLine& l : r.read(now.value_or("") + (add.is(Kind::Array) ? Reader::text(blocks(add)) : ""), names)) lines.push_back(said(l));
            return Value::map({form, Entry{Value::text("digest"), now ? Value::text(digest(*now)) : jsonNull()},
                               Entry{Value::text("lines"), Value::array(std::move(lines))}});
        }
        assert(call == "add");
        only(in, {"add", "caller", "digest", "file", "form", "head", "table"});
        beforeAdd();
        const std::string known = field(in, "digest").is(Kind::Text) ? text(field(in, "digest")) : "";
        const auto later = file(path);
        if ((later ? digest(*later) : "") != known) throw Refused{4, path + " was changed since it was read"};
        added = blocks(field(in, "add"));
        std::string head;
        for (const auto& h : list(field(in, "head"))) head += "# " + h + "\n";
        std::ofstream(path, std::ios::binary) << later.value_or(head) + Reader::text(added);
        return Value::map({form, Entry{Value::text("digest"), Value::text(digest(*file(path)))}});
    }
    ProcessResult read(const ProcessCommand& c) {
        assert(c.args.size() == 1u);
        calls.push_back(c.args[0]);
        const auto in = Json(c.stdinBytes).whole();
        assert(in && *in->find("form") == Value::uint(1u));
        ProcessResult r;
        try {
            r.stdOut = toJson(answer(c.args[0], *in)) + "\n";
            r.exitCode = 0;
        } catch (const Refused& why) {
            r.stdOut = toJson(Value::map({Entry{Value::text("form"), Value::uint(1u)}, Entry{Value::text("error"), Value::text(why.why)}}));
            r.exitCode = why.code;
        }
        if (otherForm == c.args[0]) r.stdOut.replace(r.stdOut.find("\"form\":1"), 8u, "\"form\":2");
        return r;
    }
    // `policy init --out FILE` and `--json policy add-rule … --file FILE`.
    ProcessResult policy(const ProcessCommand& c) {
        ProcessResult r;
        r.exitCode = 0;
        const bool init = c.args[0] == "policy";
        std::vector<std::string> words(c.args.begin() + (init ? 0 : 1), c.args.end() - 2);
        const auto put = [&c](std::vector<Value> rules) {
            const Bytes b = logos::sdk::cbor::encode(Value::map({Entry{Value::text("rules"), Value::array(std::move(rules))}}));
            std::ofstream(c.args.back(), std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
        };
        if (init) {
            assert(c.args[1] == "init" && c.args[2] == "--out" && !std::filesystem::exists(c.args.back()));
            put({});
            return r;
        }
        assert(c.args[0] == "--json" && c.args[c.args.size() - 2u] == "--file" && file(c.args.back()));
        std::string why;
        const auto rule = Reader{}.gives(words, &why);
        if (rule) put({*rule});
        r.exitCode = rule ? 0 : 1;
        if (!rule) r.stdOut = R"({"status":"error","message":")" + why + "\"}";
        return r;
    }
};

}  // namespace standin
