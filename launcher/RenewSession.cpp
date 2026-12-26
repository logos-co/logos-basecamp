#include "RenewSession.h"

#include <ctime>
#include <fstream>
#include <iterator>
#include <system_error>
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
constexpr const char* kMark = "basecamp-mark.cbor";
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

std::string saidBy(const ProcessResult& r) {
    std::string s = r.stdErr.empty() ? r.stdOut : r.stdErr;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s.empty() ? "exit status " + std::to_string(r.exitCode) : messageOf(s);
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

RenewSession::Outcome RenewSession::renew(RenewalInput in) {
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
    in.shown = [this](const std::string& instance, std::string* why) { return shown(instance, why); };
    in.fits = [this](const Bytes& config) {
        std::string why;
        return giveConfiguration("check", config, &why);
    };

    const Renewal plan = planRenewal(in);
    if (!plan.refused.empty()) return refuse(plan.refused);
    out.names = plan.mark.names;
    const Bytes mark = encodeMark(plan.mark);
    if (!plan.write) {
        if (read(session_ / kMark) != mark && !files_.write(session_ / kMark, mark))
            return refuse("cannot write " + (session_ / kMark).string());
        return out;
    }

    std::string kept;
    if (plan.keepReplaced) {
        const fs::path folder = session_ / "former-configurations";
        fs::path file = folder / (now() + ".cbor");
        for (int n = 2; fs::exists(file); ++n) file = folder / (now() + "-" + std::to_string(n) + ".cbor");
        if (!files_.folder(folder) || !files_.write(file, *held)) return refuse("cannot write " + file.string());
        kept = file.string();
    }
    std::string why;
    if (!files_.write(session_ / kNextMark, mark)) return refuse("cannot write " + (session_ / kNextMark).string());
    if (!giveConfiguration("set", plan.mark.held, &why)) {
        drop(session_ / kNextMark);
        if (!kept.empty()) drop(kept);
        return refuse("logosd does not take this package's configuration: " + why);
    }
    std::error_code ec;
    fs::rename(session_ / kNextMark, session_ / kMark, ec);   // if it stays beside, the next start moves it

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
    out.leftOut = static_cast<std::uint32_t>(plan.rulesByHand + plan.leftOut.size());
    if (!kept.empty()) out.said.push_back("The configuration that this session had is kept in " + kept);
    if (plan.rulesByHand > 0u)
        out.said.push_back(std::to_string(plan.rulesByHand) + " access rule" + (plan.rulesByHand == 1u ? "" : "s") +
                           " in it that no Logos Basecamp wrote no longer hold" + (plan.rulesByHand == 1u ? "s" : ""));
    return out;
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
