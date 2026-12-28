#include "RenewSession.h"

#include "../app/lcn/OwnRulesFiles.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace logos::launcher {

namespace fs = std::filesystem;

namespace {

constexpr const char* kHeld = "daemon-config.cbor";
using ownrules::kMark;
constexpr const char* kNextMark = "basecamp-mark-next.cbor";
constexpr const char* kNextConfig = "basecamp-next.cbor";
constexpr const char* kInUse = "holds this session";   // logosd's own words (session.nim, SessionBusy)

std::optional<Bytes> read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void drop(const fs::path& p) {
    std::error_code ec;
    fs::remove(p, ec);
}

// On Windows a file cannot be removed while a program has it open and does not share that. Basecamp closes this one right
// after it has read it, but a virus scanner or an indexer can have it for a moment. Elsewhere another try does no harm.
std::error_code removeWithPatience(const fs::path& p) {
    std::error_code ec;
    for (int more = 40;; --more) {
        fs::remove(p, ec);
        if (!ec || more == 0) return ec;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

std::string now() {
    const std::time_t t = std::time(nullptr);
    char text[32] = "";
    if (const std::tm* utc = std::gmtime(&t)) std::strftime(text, sizeof text, "%Y-%m-%dT%H%M%SZ", utc);
    return text;
}

}  // namespace

RenewSession::RenewSession(fs::path session, std::string logosctlPath, SessionFiles files, CommandRunner run)
    : session_(std::move(session)), logosctl_(std::move(logosctlPath)), files_(std::move(files)), run_(std::move(run)) {}

RenewSession::~RenewSession() { unlock(); }

bool RenewSession::lock() {
    if (lock_ != -1) return true;
    const fs::path p = session_ / "basecamp-renewal.lock";
#if defined(_WIN32)
    const HANDLE h = ::CreateFileW(p.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    lock_ = reinterpret_cast<std::intptr_t>(h);
#else
    const int fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return false;
    }
    lock_ = fd;
#endif
    return true;
}

void RenewSession::unlock() {
    if (lock_ == -1) return;
#if defined(_WIN32)
    ::CloseHandle(reinterpret_cast<HANDLE>(lock_));
#else
    ::close(static_cast<int>(lock_));
#endif
    lock_ = -1;
}

std::optional<SessionMark> RenewSession::mark() const {
    bool readable = true;
    return markOf(read(session_ / kHeld).value_or(Bytes{}), &readable);
}

std::optional<SessionMark> RenewSession::markOf(const Bytes& held, bool* readable) const {
    // A start may end between the setting of a configuration and the mark's own step. The held file decides.
    if (const auto next = read(session_ / kNextMark))
        if (auto m = decodeMark(*next); m && m->held == held) return m;
    const auto bytes = read(session_ / kMark);
    auto m = bytes ? decodeMark(*bytes) : std::nullopt;
    *readable = m.has_value() || !fs::exists(session_ / kMark);
    if (m && m->before && m->before->held == held && m->held != held) {
        const Bytes before = m->before->mark;
        m = decodeMark(before);
        *readable = m.has_value() || before.empty();
    }
    return m;
}

std::optional<std::vector<StateEntry>> RenewSession::states(std::string* why) {
    const ProcessResult r = run_({logosctl_, {"--session-dir", session_.string(), "--json", "state", "list"}, "", false});
    auto all = r.exitCode == 0 ? parseStateList(r.stdOut) : std::nullopt;
    if (!all) *why = r.exitCode == 0 ? "logosctl's list has another form than this Logos Basecamp knows" : saidBy(r);
    return all;
}

std::optional<std::vector<InstanceState>> RenewSession::shown(const std::string& instance, std::string* why) {
    ProcessCommand c{logosctl_, {"--session-dir", session_.string(), "--json", "state", "show"}, "", false};
    if (!instance.empty()) c.args.push_back(instance);
    const ProcessResult r = run_(c);
    auto all = r.exitCode == 0 ? parseStateShow(r.stdOut) : std::nullopt;
    if (!all) *why = r.exitCode == 0 ? "logosctl's answer has another form than this Logos Basecamp knows" : saidBy(r);
    return all;
}

bool RenewSession::giveConfiguration(const std::string& verb, const Bytes& config, std::string* why) {
    const fs::path file = session_ / kNextConfig;
    if (!files_.write(file, config)) {
        *why = "cannot write " + file.string();
        return false;
    }
    // `set` is not to be ended in the middle: the mark has to follow.
    const ProcessResult r =
        run_({logosctl_, {"--session-dir", session_.string(), "daemon", "config", verb, "@" + file.string()}, "", verb == "set"});
    drop(file);
    if (r.exitCode != 0) *why = saidBy(r);
    return r.exitCode == 0;
}

bool RenewSession::keepContracts(const ForOwnRules& own, std::map<std::string, std::string>& roots, std::string* why) {
    if (own.contracts.empty()) return true;
    if (!files_.folder(session_ / ownrules::kContracts)) {
        *why = "cannot make " + (session_ / ownrules::kContracts).string();
        return false;
    }
    for (const auto& [name, file] : own.contracts) {
        const auto description = read(file);
        const auto root = description ? ownrules::primaryRoot(*description) : std::nullopt;
        if (!root) {
            *why = file.string() + " does not describe a contract";
            return false;
        }
        roots[name] = *root;
        const fs::path kept = ownrules::contractFile(session_, *root);
        if (read(kept) == description) continue;   // also one in an older form is written again
        if (!files_.write(kept, *description)) {
            *why = "cannot write " + kept.string();
            return false;
        }
    }
    return true;
}

Bytes RenewSession::tellOwnRules(const Renewal& plan, bool listIsThere, std::vector<std::string>& said) const {
    ownrules::State state;
    state.at = now();
    state.lasting = {plan.own.news, plan.own.asBefore, static_cast<std::uint32_t>(plan.refusedOwn.size()),
                     static_cast<std::uint32_t>(plan.unmatched.size())};
    state.taken = static_cast<std::uint32_t>(plan.taken.size());
    state.gone = static_cast<std::uint32_t>(plan.rulesByHand);
    state.backAgain = static_cast<std::uint32_t>(plan.backAgain.size());
    state.follow = plan.follow;
    state.denied = plan.denied;
    std::size_t most = ownrules::kMostRuleBytes;
    const auto fits = [&most](const std::string& name, const std::string& rule) {
        if (rule.size() > ownrules::kLongestRule || name.size() + rule.size() > most) return false;
        most -= name.size() + rule.size();
        return true;
    };
    for (const auto& [name, rule] : plan.ruleFor)
        if (fits(name, rule)) state.rules.emplace(name, rule);
    state.modules = plan.deniedModules;
    for (ownrules::ModuleDeny& d : state.modules)
        if (!fits(d.module, d.rule)) d.rule.clear();
    state.controlled = controlledModules(plan.own.given);
    Bytes bytes;
    std::string ignored;
    const auto found = ownrules::readPrivate(session_ / ownrules::kState, bytes, ignored);
    const auto before = found == ownrules::Found::Yes ? ownrules::decodeState(bytes) : std::nullopt;

    for (const std::string& line : plan.taken)
        said.push_back("A rule that forbids something was set in this session's configuration by hand. It is in own-changes now and holds:\n  " + line);
    for (const std::string& line : plan.gone)
        said.push_back((plan.rulesByHand > 0u ? "A rule that was set in this session's configuration by hand does not hold any more"
                                              : "A rule of this session's configuration does not hold any more. An older Logos Basecamp wrote it, or somebody by hand") +
                       std::string(". To have it again, put it into own-changes:\n  ") + line);
    for (const std::string& line : plan.backAgain)
        said.push_back("A rule of Logos Basecamp that was taken out of this session's configuration by hand is there again. "
                       "To forbid what it allows, put this into own-changes:\n  " + line);
    said.insert(said.end(), plan.byName.begin(), plan.byName.end());
    said.insert(said.end(), plan.uncovered.begin(), plan.uncovered.end());
    for (const UnmatchedDeny& d : plan.unmatched)
        said.push_back("A rule of yours forbids something about the " + d.what + ", which " +
                       (listIsThere ? "Logos Basecamp finds in none of the apps that it has listed"
                                    : "Logos Basecamp cannot match to an app, since the list of this session's apps is not there (" +
                                          (session_ / ownrules::kKnownApps).string() + ")") +
                       ". For it, only an app that is not in the list stays closed:\n  " + d.shown);
    said.insert(said.end(), plan.own.notes.begin(), plan.own.notes.end());
    const Bytes facts = ownrules::encodeState(state);
    if (before && before->lasting == state.lasting) return facts;   // it was said when it became so
    for (const std::string& line : plan.refusedOwn) said.push_back("logosd does not take this rule, so it does not hold:\n  " + line);
    said.insert(said.end(), plan.own.said.begin(), plan.own.said.end());
    return facts;
}

RenewSession::Outcome RenewSession::renew(RenewalInput in, const ForOwnRules& own) {
    Outcome out;
    const auto refuse = [&out](std::string why) {
        out.busy = why.find(kInUse) != std::string::npos;
        out.refused = std::move(why);
        return out;
    };
    const auto held = read(session_ / kHeld);
    if (!held) return refuse("cannot read " + (session_ / kHeld).string());

    in.held = *held;
    bool readable = true;
    in.mark = markOf(*held, &readable);
    if (!readable) return refuse("cannot read " + (session_ / kMark).string());
    // What an earlier start did not finish: from here on there is this one mark, or none.
    if (in.mark && read(session_ / kMark) != encodeMark(*in.mark) && !files_.write(session_ / kMark, encodeMark(*in.mark)))
        return refuse("cannot write " + (session_ / kMark).string());
    if (!in.mark) drop(session_ / kMark);
    drop(session_ / kNextMark);
    drop(session_ / kNextConfig);
    in.states = [this](std::string* why) { return states(why); };
    std::optional<std::vector<InstanceState>> all;   // no logosd runs, so it stays the same
    in.shown = [this, &all](const std::string& instance, std::string* why) {
        if (!instance.empty()) return shown(instance, why);
        if (!all) all = shown("", why);
        return all;
    };
    in.fits = [this](const Bytes& config, std::string* why) { return giveConfiguration("check", config, why); };

    std::string why;
    if (!keepContracts(own, in.contracts, &why)) return refuse(why);
    OwnRulesReader reader(session_, own.reader, logosctl_, files_, run_);
    reader.instances = [&in](std::string* w) { return in.shown("", w); };
    in.apps = [&reader](const OwnNames& names, std::string* w) { return reader.apps(names, w); };
    if (reader.there()) in.own = reader.functions();
    in.now = now();
    std::error_code ec;
    if (!reader.there() && fs::exists(session_ / ownrules::kOwnChanges, ec))
        out.said.push_back("own-changes is not read: own-rules-reader is not in this package of Logos Basecamp. Its rules do not hold");

    const Renewal plan = planRenewal(in);
    if (!plan.refused.empty()) return refuse(plan.refused);
    // Another version of the app that the rule is for would open, and nobody could say that it is one.
    if (!plan.unmatched.empty() && !reader.listFault().empty()) {
        std::string rules;
        for (const UnmatchedDeny& d : plan.unmatched) rules += "\n  " + d.shown + "\n  (" + d.what + ")";
        return refuse("The list of this session's apps is not used: " + reader.listFault() +
                      ".\nWithout it Logos Basecamp cannot tell which app this rule of yours is for, so that app could open:" + rules +
                      "\nNothing was changed. " + (plan.follow ? "Put # before the line in own-changes" : "Take the rule out with logosctl") +
                      " and start again. Or remove the list: it is made anew from the "
                      "apps that are installed, and the rule holds back none that it cannot find there.");
    }
    // Before the configuration, so that a deny is never in neither of the two.
    if (bool changed = false; !plan.addToOwn.empty() && !reader.add(plan.addToOwn, &changed, &why)) {
        out.busy = changed;
        out.refused = "Your own rules cannot be written: " + why + "\nNothing was changed.";
        return out;
    }
    out.names = plan.mark.names;
    std::vector<std::string> ofTheRules;   // said once the rules are those of this start
    const Bytes mark = encodeMark(plan.mark), facts = tellOwnRules(plan, reader.listIsThere(), ofTheRules);
    const fs::path factsFile = session_ / ownrules::kState;
    if (!plan.write) {
        if (read(session_ / kMark) != mark && !files_.write(session_ / kMark, mark))
            return refuse("cannot write " + (session_ / kMark).string());
        out.said.insert(out.said.end(), ofTheRules.begin(), ofTheRules.end());
        if (!files_.write(factsFile, facts)) return refuse("cannot write " + factsFile.string());
        return out;
    }

    // The shell takes the facts that it finds for this start's. Those of the start before go before the rules change, so
    // that they are never beside others, wherever this start ends.
    if (ec = removeWithPatience(factsFile); ec) return refuse("cannot remove " + factsFile.string() + ": " + ec.message());

    std::string kept;
    if (plan.keepReplaced) {
        const fs::path folder = session_ / "former-configurations";
        fs::path file = folder / (now() + ".cbor");
        for (int n = 2; fs::exists(file); ++n) file = folder / (now() + "-" + std::to_string(n) + ".cbor");
        if (!files_.folder(folder) || !files_.write(file, *held)) return refuse("cannot write " + file.string());
        kept = file.string();
    }
    if (!files_.write(session_ / kNextMark, mark)) return refuse("cannot write " + (session_ / kNextMark).string());
    if (!giveConfiguration("set", plan.mark.held, &why)) {
        drop(session_ / kNextMark);
        if (!kept.empty()) drop(kept);
        return refuse("logosd does not take this package's configuration: " + why);
    }
    fs::rename(session_ / kNextMark, session_ / kMark, ec);   // if it stays beside, the next start moves it
    const bool told = files_.write(factsFile, facts);
    out.said.insert(out.said.end(), ofTheRules.begin(), ofTheRules.end());

    if (!plan.renewed.empty()) {
        std::string line = "Updated to " + in.version + ": " + std::to_string(plan.renewed.size()) + " built-in part" +
                           (plan.renewed.size() == 1u ? " was" : "s were") + " renewed";
        for (std::size_t i = 0; i < plan.renewed.size(); ++i)
            line += (i == 0u ? ": " : ", ") + plan.renewed[i] + " is now " + plan.mark.names.present(plan.renewed[i]);
        out.said.push_back(line);
    }
    out.parts = static_cast<std::uint32_t>(plan.renewed.size());
    const auto listed = [](const std::vector<PersonsSetting>& all) {
        std::string s;
        for (const PersonsSetting& one : all) s += (s.empty() ? "" : ", ") + describe(one);
        return s;
    };
    if (!plan.renewed.empty() && !plan.kept.empty()) out.said.push_back("Kept as it was set: " + listed(plan.kept));
    if (!plan.leftOut.empty())
        out.said.push_back("Left out, since this version does not take what was set: " + listed(plan.leftOut) +
                           ". A setting is the version's own now, and a permission is denied.");
    out.leftOut = static_cast<std::uint32_t>(plan.leftOut.size());
    if (!kept.empty()) out.said.push_back("The configuration that this session had is kept in " + kept);
    if (told) return out;
    // The shell holds back each app that is installed in this run then, and opens one that was installed before. Whether a rule
    // covers that one's contract the facts alone say. What the launcher knows of the apps can be older than what is installed,
    // so it does not decide by that. The next start has nothing to set. It writes them, or stops.
    const std::string unwritten = "cannot write " + factsFile.string();
    std::set<std::string> about;
    for (const auto& [name, roots] : plan.denied) about.insert("contract " + name);
    for (const ownrules::ModuleDeny& d : plan.deniedModules) about.insert("module " + d.module);
    if (about.empty()) {
        out.said.push_back(unwritten);
        return out;
    }
    std::string names;
    for (const std::string& what : about) names += (names.empty() ? "" : ", ") + what;
    return refuse(unwritten + ". Without it an app that one of your own rules forbids could open (" + names + ")");
}

std::string RenewSession::goBack(std::string_view why) {
    const auto m = mark();
    if (!m || !m->before) return {};
    std::string failed;
    const auto all = states(&failed);
    if (!all) return "\nThe session keeps the new configuration, since its stored states cannot be read: " + failed;
    if (!canGoBack(*m, *all))
        return "\nThe session keeps the new configuration, since stored states have moved to it already. Start Logos Basecamp again.";
    if (!giveConfiguration("set", m->before->held, &failed)) return "\nThe former configuration could not be put back: " + failed;
    if (m->before->mark.empty()) drop(session_ / kMark);
    else (void)files_.write(session_ / kMark, m->before->mark);
    // The core's N-1: a state that an update moved cannot move again before what has it now has run once.
    // That helps only where the version before came up itself.
    const auto before = decodeMark(m->before->mark);
    std::string helps;
    if (before && why.find("restart lock is missing") != std::string_view::npos)
        helps = before->answered
                    ? "\nWhat helps: start the version that it was last used with (" + before->version + ") once more, then this one."
                    : "\nThe update before this one did not finish, and this version cannot go on from there. Keep the session's folder.";
    return "\nThe session has its former configuration again. Nothing was lost." + helps;
}

void RenewSession::answered() {
    auto m = mark();
    if (!m || (m->answered && !m->before)) return;
    m->before.reset();
    m->answered = true;
    if (files_.write(session_ / kMark, encodeMark(*m))) drop(session_ / kNextMark);
}

}  // namespace logos::launcher
