#include "OwnRulesReader.h"

#include "../app/lcn/OwnRulesFiles.h"
#include "Json.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

namespace logos::launcher {

namespace fs = std::filesystem;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

constexpr const char* kCaller = "Logos Basecamp";
constexpr const char* kScratch = "basecamp-one-rule.cbor";
constexpr std::uint64_t kForm = 1u;
constexpr std::size_t kMostContracts = 256u;   // the reader's
constexpr int kWrongCall = 2, kOtherFile = 4;   // exit codes; 3 is a file that cannot be used

std::string textOf(const Value* v) { return v && v->is(Kind::Text) ? std::string(v->text_view()) : std::string(); }
const std::vector<Value>& itemsOf(const Value* v) {
    static const std::vector<Value> none;
    return v && v->is(Kind::Array) ? v->items() : none;
}
Entry field(std::string_view name, Value value) { return Entry{Value::text(name), std::move(value)}; }
Value texts(const std::vector<std::string>& all) {
    std::vector<Value> out;
    for (const std::string& one : all) out.push_back(Value::text(one));
    return Value::array(std::move(out));
}
std::vector<std::string> textsIn(const Value* v) {
    std::vector<std::string> out;
    for (const Value& one : itemsOf(v)) out.push_back(textOf(&one));
    return out;
}

// Whether a line can hold it. The reader refuses a table with any other name.
bool isWord(const std::string& s) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c <= 0x20u || c == 0x7fu || c == ',' || c == ':' || c == '=') return false;
        if (c == 0xc2u && i + 1u < s.size() && static_cast<unsigned char>(s[i + 1u]) < 0xa0u) return false;   // U+0080 to U+009F
    }
    return !s.empty() && s[0] != '-' && s[0] != '@';
}

// `--contract chat_ui_backend:3f0a12bc`: one version, so the line does not follow an update.
bool namesOneVersion(std::string_view line) {
    constexpr std::string_view option = "--contract";
    const auto at = line.find(option);
    if (at == std::string_view::npos || at + option.size() + 1u >= line.size()) return false;
    const auto rest = line.substr(at + option.size() + 1u);
    return rest.substr(0, rest.find(' ')).find(':') != std::string_view::npos;
}

std::optional<Bytes> read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<Value> blocksValue(const std::vector<OwnBlock>& blocks) {
    std::vector<Value> out;
    for (const OwnBlock& b : blocks) out.push_back(Value::map({field("comment", texts(b.comment)), field("lines", texts(b.lines))}));
    return out;
}

}  // namespace

OwnRulesReader::OwnRulesReader(fs::path session, std::string program, std::string logosctl, SessionFiles files, CommandRunner run)
    : session_(std::move(session)), program_(std::move(program)), logosctl_(std::move(logosctl)), files_(std::move(files)), run_(std::move(run)) {}

RenewalInput::OwnReader OwnRulesReader::functions() {
    RenewalInput::OwnReader r;
    r.lines = [this](const OwnNames& names, const std::vector<OwnBlock>& add, std::string* why) { return lines(names, add, why); };
    r.written = [this](const OwnNames& names, const std::vector<Value>& rules, std::string* why) { return written(names, rules, why); };
    r.gives = [this](const std::vector<std::string>& words, std::string* why) { return gives(words, why); };
    return r;
}

bool OwnRulesReader::isDescribed(const std::string& root) const {
    std::error_code ec;
    return unusable_.count(root) == 0u && fs::exists(ownrules::contractFile(session_, root), ec);
}

std::optional<std::vector<KnownApp>> OwnRulesReader::apps(const OwnNames& builtIns, std::string* why) {
    const auto there = instances(why);
    if (!there) return std::nullopt;
    Bytes bytes;
    std::vector<ownrules::SeenApp> seen;
    listFault_.clear();
    const auto found = ownrules::readPrivate(session_ / ownrules::kKnownApps, bytes, listFault_, ownrules::kMostListBytes);
    listIsThere_ = found != ownrules::Found::No;
    if (!listIsThere_) listFault_.clear();
    if (found == ownrules::Found::Yes) {
        if (auto all = ownrules::decodeApps(bytes)) seen = std::move(*all);
        else listFault_ = (session_ / ownrules::kKnownApps).string() + " has another form than this Logos Basecamp knows";
    }

    std::erase_if(seen, [](const ownrules::SeenApp& a) { return !isWord(a.package); });   // no line can be about it
    // A name that is Basecamp's own is never an app's.
    const auto isBuiltIn = [&builtIns](const std::string& module) {
        return std::any_of(builtIns.builtIns.begin(), builtIns.builtIns.end(), [&module](const auto& b) { return b.module == module; });
    };
    std::vector<KnownApp> out;
    for (const ownrules::SeenApp& a : seen) {
        KnownApp app{{a.package, a.signer}, {}, {}, false, {}};
        for (const std::string& m : a.modules)
            if (isWord(m) && !isBuiltIn(m)) app.modules.push_back(m);
        for (const auto& [name, root] : a.contracts)
            if (isWord(name) && !isBuiltIn(name) && builtIns.contracts.count(name) == 0u) app.contracts.emplace(name, root);
        out.push_back(std::move(app));
    }
    for (const InstanceState& i : *there) {
        if (!isWord(i.package) || isBuiltIn(i.module)) continue;
        // The list may have several keys for one version, and several contents. The one that it calls installed is meant, or else
        // the newest, if all are of one key.
        std::vector<std::size_t> fit, installed;
        for (std::size_t a = 0; a < seen.size(); ++a) {
            if (seen[a].package != i.package || seen[a].version != i.version ||
                std::find(seen[a].modules.begin(), seen[a].modules.end(), i.module) == seen[a].modules.end())
                continue;
            fit.push_back(a);
            if (seen[a].installed) installed.push_back(a);
        }
        if (installed.size() == 1u) out[installed.front()].there = true;
        else if (!fit.empty() && std::all_of(fit.begin(), fit.end(), [&](std::size_t a) { return seen[a].signer == seen[fit.front()].signer; }))
            out[fit.back()].there = true;
        else if (isWord(i.module)) out.push_back({{i.package, {}}, {i.module}, {}, true, {}});   // nobody says who signed it
    }
    std::set<std::string> inTable;
    for (const NamedContract& c : contracts(builtIns, out)) inTable.insert(c.root);
    for (KnownApp& a : out)
        for (const auto& [name, root] : a.contracts)
            if (inTable.count(root) == 0u) a.undescribed.insert(root);
    return out;
}

std::vector<NamedContract> OwnRulesReader::contracts(const OwnNames& names, const std::vector<KnownApp>& apps) const {
    std::vector<NamedContract> out;
    std::set<std::string> roots;
    const auto usable = [&](const std::string& root) { return roots.count(root) == 0u && isDescribed(root); };
    for (const auto& [name, root] : names.contracts) {
        if (!isWord(name) || !usable(root)) continue;
        roots.insert(root);
        out.push_back({name, {}, root});
    }
    // Of an app's contract each version, the present one first. The list has the newest last.
    std::vector<std::string> order;
    std::map<std::string, std::vector<std::string>> versions;
    for (const bool there : {true, false})
        for (auto a = apps.rbegin(); a != apps.rend(); ++a) {
            if (a->there != there) continue;
            for (const auto& [name, root] : a->contracts) {
                if (!usable(root) || roots.size() >= kMostContracts) continue;
                roots.insert(root);
                if (versions[name].empty()) order.push_back(name);
                versions[name].push_back(root);
            }
        }
    for (const std::string& name : order)
        for (const std::string& root : versions[name])
            out.push_back({name, versions[name].size() == 1u ? std::string() : root.substr(0, 8), root});
    return out;
}

std::optional<Value> OwnRulesReader::ask(const char* call, std::vector<Entry> input, int* code, std::string* why) {
    input.push_back(field("form", Value::uint(kForm)));
    const ProcessResult r = run_({program_, {call}, toJson(Value::map(std::move(input))), false});
    *code = r.exitCode;
    auto answer = Json(r.stdOut).whole();
    if (answer && !(answer->find("form") && *answer->find("form") == Value::uint(kForm))) answer.reset();
    if (r.exitCode == 0 && answer) return answer;
    const std::string error = answer ? textOf(answer->find("error")) : std::string();
    *why = !error.empty() ? error : r.exitCode == 0 ? program_ + " answers in another form than this Logos Basecamp knows"
                                                    : program_ + " failed: " + saidBy(r);
    return std::nullopt;
}

std::optional<Value> OwnRulesReader::askWithTable(const char* call, const OwnNames& names, std::vector<Entry> input, int* code, std::string* why) {
    const auto known = apps(names, why);
    if (!known) return std::nullopt;
    const auto all = instances(why);

    std::vector<Value> builtIns, unlasting, modules;
    for (const OwnNames::BuiltIn& b : names.builtIns)
        builtIns.push_back(Value::map({field("base", Value::text(b.first)), field("module", Value::text(b.module)), field("present", Value::text(b.present))}));
    for (const InstanceState& i : *all)
        if (!i.package.empty() && isWord(i.instance) && isWord(i.module))
            unlasting.push_back(Value::map({field("instance", Value::text(i.instance)), field("module", Value::text(i.module))}));
    std::set<std::string> have;
    for (const KnownApp& a : *known)
        for (const std::string& m : a.modules) {
            if (!isWord(a.origin.package) || !have.insert(m + " " + a.origin.package + " " + a.origin.signer).second) continue;
            const auto signers = a.origin.signer.empty() ? std::vector<std::string>{} : std::vector<std::string>{a.origin.signer};
            modules.push_back(Value::map({field("module", Value::text(m)), field("package", Value::text(a.origin.package)), field("signers", texts(signers))}));
        }
    const auto contractsValue = [this](const std::vector<NamedContract>& its, bool inTable) {
        std::vector<Value> out;
        for (const NamedContract& c : its) {
            std::vector<Entry> e{field("file", Value::text(ownrules::contractFile(session_, c.root).string())), field("interfaces", texts({})),
                                 field("name", Value::text(c.name)), field("root", Value::text(c.root)), field("version", Value::text(c.version))};
            if (inTable) e.push_back(field("names", jsonNull()));
            out.push_back(Value::map(std::move(e)));
        }
        return Value::array(std::move(out));
    };
    const auto once = [&](const std::vector<NamedContract>& its) {
        auto whole = input;
        whole.push_back(field("caller", Value::text(kCaller)));
        whole.push_back(field("table", Value::map({field("contracts", contractsValue(its, true)), field("instances", Value::array(builtIns)),
                                                   field("modules", Value::array(modules)), field("others", texts({})),
                                                   field("unlasting", Value::array(unlasting))})));
        return ask(call, std::move(whole), code, why);
    };
    const auto its = contracts(names, *known);
    auto answer = once(its);
    if (answer || *code != kWrongCall) return answer;
    // One description that this reader does not take, for example one that an older package wrote, takes no other down.
    const std::string first = *why;
    const std::size_t before = unusable_.size();
    for (const NamedContract& c : its) {
        int alone = 0;
        std::string reason;
        if (!ask("contracts", {field("contracts", contractsValue({c}, false))}, &alone, &reason) && alone == kWrongCall) unusable_.insert(c.root);
    }
    *why = first;
    return unusable_.size() == before ? std::nullopt : once(contracts(names, *known));
}

std::optional<std::vector<OwnLine>> OwnRulesReader::lines(const OwnNames& names, const std::vector<OwnBlock>& add, std::string* why) {
    names_ = names;
    digest_.reset();
    const fs::path file = session_ / ownrules::kOwnChanges;
    std::error_code ec;
    if (add.empty() && fs::symlink_status(file, ec).type() == fs::file_type::not_found) return std::vector<OwnLine>{};
    int code = 0;
    const auto answer = askWithTable("read", names, {field("add", add.empty() ? jsonNull() : Value::array(blocksValue(add))),
                                                     field("file", Value::text(file.string())), field("settings", Value::boolean(false))},
                                     &code, why);
    if (!answer) return std::nullopt;
    const Value* all = answer->find("lines");
    if (!all || !all->is(Kind::Array)) {
        *why = program_ + " answers in another form than this Logos Basecamp knows";
        return std::nullopt;
    }
    if (const std::string digest = textOf(answer->find("digest")); !digest.empty()) digest_ = digest;
    const auto known = apps(names, why);
    if (!known) return std::nullopt;
    std::vector<OwnLine> out;
    for (const Value& l : all->items()) {
        OwnLine line;
        if (const Value* n = l.find("number"); n && n->is(Kind::Uint)) line.number = n->arg();
        if (const Value* t = l.find("taken")) line.taken = t->is(Kind::Bool) && t->as_bool();
        line.key = textOf(l.find("key"));
        line.shown = textOf(l.find("shown"));
        line.kind = textOf(l.find("kind"));
        for (const Value& c : itemsOf(l.find("commands"))) line.commands.push_back(textsIn(&c));
        if (const std::string kept = textOf(l.find("kept")); !kept.empty()) line.kept = fromHex(kept);
        const auto fixed = textsIn(l.find("fixed"));
        line.oneVersion = std::find(fixed.begin(), fixed.end(), "contract") != fixed.end() || (!line.kept && namesOneVersion(line.shown));
        for (const Value& n : itemsOf(l.find("names"))) {
            OwnLine::Named named{textOf(n.find("at")), textOf(n.find("module")), textOf(n.find("package")), textOf(n.find("signer")),
                                 textOf(n.find("contract"))};
            // Of the contracts the reader names Basecamp's own as well.
            if (!named.contract.empty() && std::none_of(known->begin(), known->end(), [&named](const KnownApp& a) {
                    return a.contracts.count(named.contract) != 0u;
                }))
                continue;
            line.names.push_back(std::move(named));
        }
        line.notes = textsIn(l.find("notes"));
        for (const Value& f : itemsOf(l.find("faults"))) {
            OwnLine::Fault fault{textOf(f.find("class")), textOf(f.find("what")), textOf(f.find("text"))};
            if (fault.kind == "unknown" && !listFault_.empty()) fault.text += " (and the list of the apps that were here is not used: " + listFault_ + ")";
            line.faults.push_back(std::move(fault));
        }
        // Without commands and without a fault it would hold nothing, and nobody would be told.
        if (line.faults.empty() && line.commands.empty() && !line.kept) line.faults.push_back({"form", {}, "it gives no rule"});
        out.push_back(std::move(line));
    }
    return out;
}

std::optional<std::vector<RenewalInput::OwnReader::Written>> OwnRulesReader::written(const OwnNames& names, const std::vector<Value>& rules,
                                                                                     std::string* why) {
    std::vector<Value> hex;
    for (const Value& r : rules) hex.push_back(Value::bytes(logos::sdk::cbor::encode(r)));   // JSON has them in hex
    int code = 0;
    const auto answer = askWithTable("lines", names, {field("rules", Value::array(std::move(hex)))}, &code, why);
    if (!answer) return std::nullopt;
    std::vector<RenewalInput::OwnReader::Written> out;
    for (const Value& r : itemsOf(answer->find("rules"))) {
        RenewalInput::OwnReader::Written w;
        w.text = textOf(r.find("line"));
        for (const Value& c : itemsOf(r.find("commands"))) w.commands.push_back(textsIn(&c));
        const auto fixed = textsIn(r.find("fixed"));
        w.oneVersion = !fixed.empty() || namesOneVersion(w.text);
        w.why = textOf(r.find("why"));
        out.push_back(std::move(w));
    }
    return out;
}

std::optional<Value> OwnRulesReader::gives(const std::vector<std::string>& words, std::string* why) {
    // The reader only names options of this one command, and the file is this function's.
    if (words.size() < 3u || words[0] != "policy" || words[1] != "add-rule" ||
        std::any_of(words.begin(), words.end(), [](const std::string& w) { return w == "--file" || w.rfind("--file=", 0) == 0; })) {
        *why = "the reader gives a command that is no rule";
        return std::nullopt;
    }
    const fs::path file = session_ / kScratch;
    std::error_code ec;
    std::optional<Value> rule;
    if (noRules_.empty()) {
        fs::remove(file, ec);
        const ProcessResult r = run_({logosctl_, {"policy", "init", "--out", file.string()}, "", false});
        if (r.exitCode != 0) *why = saidBy(r);
        else noRules_ = read(file).value_or(Bytes{});
    }
    if (!noRules_.empty() && !files_.write(file, noRules_)) *why = "cannot write " + file.string();
    else if (!noRules_.empty()) {
        std::vector<std::string> args{"--json"};
        args.insert(args.end(), words.begin(), words.end());
        args.insert(args.end(), {"--file", file.string()});
        const ProcessResult r = run_({logosctl_, args, "", false});
        const auto policy = logos::sdk::cbor::decode(read(file).value_or(Bytes{}));
        const auto& rules = itemsOf(r.exitCode == 0 && policy ? policy->find("rules") : nullptr);
        if (rules.size() == 1u) rule = rules.front();
        else *why = r.exitCode == 0 ? "logosctl made no rule of it" : saidBy(r);
    }
    fs::remove(file, ec);
    return rule;
}

bool OwnRulesReader::add(const std::vector<OwnBlock>& blocks, bool* changed, std::string* why) {
    int code = 0;
    const auto answer = askWithTable(
        "add", names_.value_or(OwnNames{}),
        {field("add", Value::array(blocksValue(blocks))), field("digest", digest_ ? Value::text(*digest_) : jsonNull()),
         field("file", Value::text((session_ / ownrules::kOwnChanges).string())),
         field("head", texts({"Your own access rules. Logos Basecamp reads this file at each start.",
                              "One line is one rule: logosctl's words from policy add-rule on, without --file. A line with # before it does nothing."}))},
        &code, why);
    *changed = code == kOtherFile;
    return answer.has_value();
}

}  // namespace logos::launcher
