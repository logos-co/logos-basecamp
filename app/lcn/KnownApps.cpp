#include "KnownApps.h"

#include <logos/sdk/cbor.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

namespace logos::ownrules {

namespace fs = std::filesystem;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

constexpr std::size_t kMostRecord = 16u << 20u;   // of one file of the Package Manager's, and of a description

std::string textOf(const Value* v) { return v && v->is(Kind::Text) ? std::string(v->text_view()) : std::string(); }
const std::vector<Value>& itemsOf(const Value* v) {
    static const std::vector<Value> none;
    return v && v->is(Kind::Array) ? v->items() : none;
}
std::string hexOf(const Value* v, std::size_t size) {
    std::string out;
    if (!v || !v->is(Kind::Bytes) || v->data().size() != size) return out;
    for (const std::uint8_t b : v->data()) (out += "0123456789abcdef"[b >> 4u]) += "0123456789abcdef"[b & 15u];
    return out;
}

// The Package Manager's files are its own, below a folder of this account alone.
std::optional<Bytes> read(const fs::path& p, std::string& why) {
    std::error_code ec;
    const auto status = fs::symlink_status(p, ec);
    std::ifstream in;
    if (status.type() == fs::file_type::regular && fs::file_size(p, ec) <= kMostRecord && !ec) in.open(p, std::ios::binary);
    if (!in.is_open()) {
        why = p.string() + (status.type() == fs::file_type::not_found ? " is not there" : " cannot be read");
        return std::nullopt;
    }
    return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
std::optional<Value> readMap(const fs::path& p, std::string& why) {
    const auto bytes = read(p, why);
    if (!bytes) return std::nullopt;
    auto v = logos::sdk::cbor::decode(*bytes);
    if (v && v->is(Kind::Map)) return std::move(*v);
    why = p.string() + " has another form than this Logos Basecamp knows";
    return std::nullopt;
}

bool isThere(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}
fs::path indexOf(const fs::path& pmState) { return pmState / "install" / "index"; }

std::int64_t millisecondsOf(fs::file_time_type t) {
    using std::chrono::milliseconds;
    const auto ago = fs::file_time_type::clock::now() - t;   // the two clocks count from different days
    return std::chrono::duration_cast<milliseconds>((std::chrono::system_clock::now() - std::chrono::duration_cast<milliseconds>(ago)).time_since_epoch()).count();
}

// `rid` is a folder of its own, and `local` a path below it.
bool isRid(const std::string& rid) {
    return rid.size() == 32u && rid.find_first_not_of("0123456789abcdef") == std::string::npos;
}
bool staysBelow(const fs::path& local) {
    return !local.empty() && local.is_relative() && !local.has_root_name() &&
           std::none_of(local.begin(), local.end(), [](const fs::path& part) { return part == ".."; });
}

// For the log. The names are the app's own choice, so each is one word on one line, and there are not too many.
std::string inOneLine(const std::vector<std::string>& names) {
    constexpr std::size_t kMost = 8u;
    std::string out;
    for (std::size_t i = 0; i < std::min(names.size(), kMost); ++i) out += (i ? ", " : "") + names[i];
    std::replace_if(out.begin(), out.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20u || c == 0x7f; }, '?');
    return names.size() > kMost ? out + " and " + std::to_string(names.size() - kMost) + " more" : out;
}

// A version has a module or a contract that no other one of the list had and no rule names, and a rule of the person's is for another
// one of that app.
// The app opens: a rule is for the name in it. So nothing forbids the new one anything, and this says so.
std::vector<std::string> newBesideARule(const std::vector<SeenApp>& listed, const SeenApp& now, const State& facts) {
    std::vector<std::string> out, modules, contracts;
    std::set<std::string> hadModules, hadContracts;
    bool another = false;
    for (const SeenApp& a : listed) {
        if (a.package != now.package || a.signer != now.signer) continue;
        if (a.isEntryOf(now)) continue;
        another = true;
        hadModules.insert(a.modules.begin(), a.modules.end());
        for (const auto& [name, root] : a.contracts) hadContracts.insert(name);
    }
    if (!another) return out;
    const auto isNamed = [&](const std::string& module) { return moduleLost(now.package, now.signer, {module}, {}, facts.modules) != nullptr; };
    for (const std::string& name : now.modules)
        if (hadModules.count(name) == 0u && !isNamed(name)) modules.push_back(name);
    for (const auto& [name, root] : now.contracts)
        if (hadContracts.count(name) == 0u && facts.denied.count(name) == 0u) contracts.push_back(name);
    const auto say = [&out, &now](const std::string& what, const std::vector<std::string>& names, const std::string& of, const std::string& rule,
                                  const std::string& lasting) {
        out.push_back(inOneLine({now.package}) + " " + inOneLine({now.version}) + " has something new, the " + what + " " + inOneLine(names) +
                      ". One of your rules is for its " + what + " " + inOneLine({of}) + " and for no other" + (rule.empty() ? "" : ": " + rule) +
                      (lasting.empty() ? std::string("\n") + kForTheNamedOne
                                       : "\n" + wordsForThePackage(lasting, now.package) + " " + lasting));
    };
    if (!modules.empty())
        for (const ModuleDeny& d : facts.modules)
            if (hadModules.count(d.module) != 0u && moduleLost(now.package, now.signer, now.modules, {}, {d})) {
                say("module", modules, d.module, d.rule, forThePackage(d.rule, d.module, now.package));
                break;
            }
    if (!contracts.empty())
        for (const auto& [name, root] : now.contracts)
            if (hadContracts.count(name) != 0u && facts.denied.count(name) != 0u) {
                const auto rule = facts.rules.find(name);
                say("contract", contracts, name, rule == facts.rules.end() ? std::string() : rule->second, {});
                break;
            }
    return out;
}

}  // namespace

std::optional<std::uint64_t> installedSequence(const fs::path& pmState, std::string& why) {
    std::error_code ec;
    if (fs::symlink_status(indexOf(pmState), ec).type() == fs::file_type::not_found) return 0u;
    const auto index = readMap(indexOf(pmState), why);
    if (!index) return std::nullopt;
    const Value* sequence = index->find("sequence");
    if (sequence && sequence->is(Kind::Uint)) return sequence->arg();
    why = indexOf(pmState).string() + " has another form than this Logos Basecamp knows";
    return std::nullopt;
}

std::optional<std::vector<Installed>> readInstalled(const fs::path& pmState, std::string& why) {
    std::error_code ec;
    if (fs::symlink_status(indexOf(pmState), ec).type() == fs::file_type::not_found) return std::vector<Installed>{};
    const auto index = readMap(indexOf(pmState), why);
    if (!index) return std::nullopt;
    const auto unknown = [&why](const fs::path& p) {
        why = p.string() + " has another form than this Logos Basecamp knows";
        return std::nullopt;
    };
    const Value* records = index->find("records");
    if (!records || !records->is(Kind::Array)) return unknown(indexOf(pmState));

    std::vector<Installed> out;
    for (const Value& entry : records->items()) {
        const std::string rid = textOf(entry.find("rid"));
        const Value* generation = entry.find("generation");
        if (!isRid(rid) || !generation || !generation->is(Kind::Uint)) return unknown(indexOf(pmState));
        const fs::path folder = pmState / "install" / "r" / rid;
        const fs::path file = folder / "m" / ("record." + std::to_string(generation->arg()));
        const auto outer = readMap(file, why);
        if (!outer) return std::nullopt;
        const Value* bytes = outer->find("record");
        std::optional<Value> record;
        if (bytes && bytes->is(Kind::Bytes))
            if (auto v = logos::sdk::cbor::decode(bytes->data())) record = std::move(*v);
        if (!record || !record->is(Kind::Map)) return unknown(file);
        const Value *identity = record->find("identity"), *signer = record->find("signer");
        Installed one;
        one.app.installed = true;
        one.app.package = textOf(identity ? identity->find("package") : nullptr);
        one.app.version = textOf(identity ? identity->find("version") : nullptr);
        one.app.signer = hexOf(signer ? signer->find("public_key") : nullptr, 48u);
        if (one.app.package.empty() || one.app.version.empty()) return unknown(file);
        for (const Value& m : itemsOf(record->find("modules"))) {
            const std::string name = textOf(m.find("module"));
            if (name.empty()) return unknown(file);
            one.app.modules.push_back(name);
            const Value* contract = m.find("primary_contract");
            if (!contract) continue;
            const std::string root = hexOf(contract->find("schema_root"), 32u);
            if (root.empty()) return unknown(file);
            one.app.contracts[name] = root;
        }
        // The descriptions that the package has, by what each says it is of. The reader of the rules checks that.
        for (const Value& a : itemsOf(record->find("artifacts"))) {
            const fs::path local = textOf(a.find("local_path"));
            if (local.extension() != ".lcnbd" || !staysBelow(local)) continue;
            std::string ignored;
            const auto description = read(folder / "a" / local, ignored);
            const auto root = description ? primaryRoot(*description) : std::nullopt;
            if (root) one.descriptions.emplace(*root, folder / "a" / local);
        }
        const auto written = fs::last_write_time(folder / "m" / "manifest.cbor", ec);
        one.atMs = ec ? INT64_MAX : millisecondsOf(written);
        out.push_back(std::move(one));
    }
    return out;
}

std::vector<SeenApp> withInstalled(std::vector<SeenApp> known, const std::vector<Installed>& now, const std::set<std::string>& keep,
                                   const std::vector<ModuleDeny>& denied) {
    std::vector<SeenApp> before = known;
    for (SeenApp& a : known) a.installed = false;
    for (const Installed& one : now) {
        if (!one.app.fitsTheList()) continue;
        // The version is what the app's record says, as its names are. With other names it is another entry, and the former one
        // stays: else a package that comes again under the same version would take the names away that a rule is for.
        const auto same = [&one](const SeenApp& a) { return a.isEntryOf(one.app); };
        const auto there = std::find_if(known.begin(), known.end(), same);
        const auto was = std::find_if(before.begin(), before.end(), same);
        if (there != known.end() && was != before.end() && was->installed) {
            *there = one.app;
            continue;
        }
        if (there != known.end()) known.erase(there);
        known.push_back(one.app);
    }
    const auto mayGo = [&keep, &denied](const SeenApp& a) {
        return !a.installed && !moduleLost(a.package, a.signer, a.modules, {}, denied) &&
               std::none_of(a.contracts.begin(), a.contracts.end(), [&keep](const auto& c) { return keep.count(c.second) != 0u; });
    };
    std::size_t size = encodeApps(known).size();
    std::erase_if(known, [&](const SeenApp& a) {   // the oldest first
        if (size <= kMostListBytes || !mayGo(a)) return false;
        size -= encodeApps({a}).size() - encodeApps({}).size();
        return true;
    });
    return known;
}

KnownApps::KnownApps(fs::path session, fs::path pmState, std::int64_t runSinceMs, Write write, Log log)
    : m_session(std::move(session)), m_pmState(std::move(pmState)), m_runSinceMs(runSinceMs), m_kept(isThere(m_session / kMark)),
      m_write(std::move(write)), m_log(std::move(log)) {
    if (!m_kept) return;
    Bytes bytes;
    std::string why;
    const Found found = readPrivate(m_session / kState, bytes, why);
    if (found == Found::Yes) m_facts = decodeState(bytes);
    if (m_facts) return;
    m_unfit = found != Found::No;
    if (found == Found::No) why = (m_session / kState).string() + " is not there";
    if (found == Found::Yes) why = (m_session / kState).string() + " has another form than this Logos Basecamp knows";
    m_log(why + (m_unfit ? ". No app opens before the next start of Logos Basecamp"
                         : ". An app that is installed now opens after the next start of Logos Basecamp"));
}

KnownApps::Grown KnownApps::look() {
    if (!m_kept) return {};
    std::lock_guard<std::mutex> lock(m_mu);
    lookLocked();
    Grown out = m_grown;
    m_grown.news.clear();
    return out;
}

void KnownApps::lookLocked() {
    const auto fault = [this](std::string why) {
        if (why != m_fault && !why.empty()) m_log(why);
        m_fault = std::move(why);
    };
    std::string why;
    const auto sequence = installedSequence(m_pmState, why);
    m_readable = sequence.has_value();
    if (!sequence) {
        m_sequence.reset();
        return fault("The apps of this session cannot be listed: " + why);
    }
    if (m_sequence == sequence) return;
    auto now = readInstalled(m_pmState, why);
    // The Package Manager may have changed them meanwhile: then the next look is a whole one again.
    if (!now || installedSequence(m_pmState, why) != sequence) {
        m_sequence.reset();
        m_readable = false;
        return fault(now ? std::string() : "The apps of this session cannot be listed: " + why);
    }
    m_installed = std::move(*now);

    Bytes bytes;
    std::vector<SeenApp> known;
    const fs::path file = m_session / kKnownApps;
    const Found found = readPrivate(file, bytes, why, kMostListBytes);
    if (found == Found::Yes) {
        if (auto all = decodeApps(bytes)) m_listed = known = std::move(*all);
        else m_log(file.string() + " has another form than this Logos Basecamp knows. It is made anew");
    } else if (found == Found::Unfit) {
        m_log(why + ". The list of the apps of this session is made anew");
    }
    std::string unwritten;
    for (const Installed& one : m_installed)
        for (const auto& [name, root] : one.app.contracts) {
            const auto description = one.descriptions.find(root);
            if (description == one.descriptions.end() || isThere(contractFile(m_session, root))) continue;
            const auto content = read(description->second, why);
            if (!content || !m_write(contractFile(m_session, root), *content)) unwritten = contractFile(m_session, root).string();
        }
    std::string unlisted;
    for (const Installed& one : m_installed)
        if (!one.app.fitsTheList()) unlisted += (unlisted.empty() ? "" : ", ") + one.app.package.substr(0, kLongestPackage);
    if (!unlisted.empty()) unlisted = "The list of apps does not take an app with so many modules or with such names: " + unlisted;
    std::set<std::string> keep;
    if (m_facts)
        for (const auto& [name, roots] : m_facts->denied) keep.insert(roots.begin(), roots.end());
    std::vector<std::string> lines, news;
    m_grown.now.clear();
    if (m_facts)
        for (const Installed& one : m_installed) {
            if (!one.app.fitsTheList()) continue;
            auto its = newBesideARule(known, one.app, *m_facts);
            if (its.empty()) continue;
            m_grown.now.push_back(one.app.package);
            std::copy_if(std::make_move_iterator(its.begin()), std::make_move_iterator(its.end()), std::back_inserter(lines),
                         [this](const std::string& line) { return m_loggedGrown.count(line) == 0u; });
            if (std::none_of(known.begin(), known.end(), [&one](const SeenApp& a) { return a.isEntryOf(one.app); })) news.push_back(one.app.package);
        }
    auto next = withInstalled(std::move(known), m_installed, keep, m_facts ? m_facts->modules : std::vector<ModuleDeny>{});
    const Bytes list = encodeApps(next);
    // Nobody could read it. The one that is there stays, and what it lacks is not listed.
    if (list.size() > kMostListBytes) unlisted = "The list of apps is full, so it does not take a new one: " + file.string();
    else if ((found == Found::Yes && list == bytes) || m_write(file, list)) {
        m_listed = std::move(next);
        for (const std::string& line : lines)
            if (m_loggedGrown.insert(line).second) m_log(line);
        m_grown.news.insert(m_grown.news.end(), news.begin(), news.end());
    } else unwritten = file.string();
    // Not written: the next look tries again.
    if (unwritten.empty()) m_sequence = sequence;
    else m_sequence.reset();
    fault(!unwritten.empty() ? "cannot write " + unwritten
          : !unlisted.empty() ? unlisted + ". Such an app does not open while one of your own rules is for a contract that no app of the list has"
                              : std::string());
}

KnownApps::Answer KnownApps::held(const std::string& package, const std::string& version, const std::string& module) {
    std::lock_guard<std::mutex> lock(m_mu);
    // No rule is about an app.
    if (!m_kept || (m_facts && m_facts->denied.empty() && m_facts->modules.empty() && m_facts->lasting.unmatched == 0u)) return {};
    lookLocked();
    Answer out;
    std::string found;
    for (const Installed& one : m_installed) {
        const bool meant = package.empty() ? std::find(one.app.modules.begin(), one.app.modules.end(), module) != one.app.modules.end()
                                           : one.app.package == package && one.app.version == version;
        if (!meant) continue;
        found = one.app.package;
        const bool inThisRun = one.atMs >= m_runSinceMs;
        if (!m_facts) {
            if (inThisRun || m_unfit) return {Held::Facts, one.app.package};
            continue;
        }
        // Where each rule was matched, the names below say all.
        const bool isListed = m_facts->lasting.unmatched == 0u ||
                              std::any_of(m_listed.begin(), m_listed.end(), [&one](const SeenApp& a) { return a.isEntryOf(one.app); });
        if (!isListed) out = {Held::Unlisted, one.app.package};
        // No start helps here, so it comes before what a start can cure.
        for (const SeenApp& a : m_listed) {
            if (a.package != one.app.package || a.signer != one.app.signer) continue;
            if (const auto lost = namesLost(a.contracts, one.app.contracts, m_facts->denied); !lost.empty()) {
                const auto rule = m_facts->rules.find(lost.front());
                out = {Held::Renamed, one.app.package, lost.front(), rule == m_facts->rules.end() ? std::string() : rule->second};
                for (const auto& [name, root] : one.app.contracts) out.names.push_back(name);
                return out;
            }
            if (const ModuleDeny* d = moduleLost(a.package, a.signer, a.modules, one.app.modules, m_facts->modules))
                return {Held::Renamed, one.app.package, d->module, d->rule, one.app.modules, true, forThePackage(d->rule, d->module, one.app.package)};
        }
        for (const auto& [name, root] : one.app.contracts) {
            const auto covered = m_facts->denied.find(name);
            if (covered == m_facts->denied.end() || covered->second.count(root) != 0u) continue;
            if (!m_facts->follow) return {Held::Version, one.app.package};
            if (inThisRun) return {Held::Rule, one.app.package};
            out = {Held::Contract, one.app.package};
        }
    }
    if (m_readable || out.held != Held::No || (!found.empty() && !package.empty())) return out;
    // What is installed is not known now. Under this module another version can have come since, or another app.
    const std::string app = !found.empty() ? found : !package.empty() ? package : module;
    if (m_facts && m_facts->denied.count(module) != 0u) return {Held::List, app};
    // Asked for by its package it can have any contract. By the module alone the name has to do: a contract that came back under
    // another name is seen when the records can be read again.
    return !m_facts || !package.empty() ? Answer{Held::Facts, app} : out;
}

std::optional<State> KnownApps::facts() const { return m_facts; }

}  // namespace logos::ownrules
