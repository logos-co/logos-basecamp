#pragma once
// The files and commands of a renewal. What is written, SessionRenewal.h decides.
//
// In the session's folder, beside logosd's own files:
//   basecamp-mark.cbor        what the held configuration was when a package set it
//   basecamp-mark-next.cbor   the same for the one that is being set; it is there only while that goes on
//   basecamp-renewal.lock     held by the one start that renews
//   former-configurations/    replaced configurations that a person had changed
//   own-changes               the person's own access rules; only the person and the reader write it
//   and what OwnRulesFiles.h names

#include "OwnRulesReader.h"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace logos::launcher {

class RenewSession {
public:
    RenewSession(std::filesystem::path session, std::string logosctlPath, SessionFiles files,
                 CommandRunner run = runPosixProcess);
    ~RenewSession();
    RenewSession(const RenewSession&) = delete;
    RenewSession& operator=(const RenewSession&) = delete;

    // One start at a time renews a session and starts its logosd. No program that this one starts inherits it.
    bool lock();
    void unlock();

    // The held configuration's mark; none in a session from before the marks.
    std::optional<SessionMark> mark() const;

    // What the package has for the person's own access rules.
    struct ForOwnRules {
        std::string reader;   // the program; empty: this package has none yet
        std::map<std::string, std::filesystem::path> contracts;   // by the name that a line has: the description
    };
    struct Outcome {
        std::string refused;             // empty: the session is ready for logosd
        bool busy = false;               // refused only because something else uses the session: ask again
        std::vector<std::string> said;   // what a person should know of it, also where it is refused
        std::uint32_t parts = 0;         // built-in parts that go on under a new name
        std::uint32_t leftOut = 0;       // what the person had set and no longer holds; of a rule, own-changes-state.cbor says it
        logos::builtin::InstanceNames names;
    };
    // With the lock, and while no logosd runs. `package.held`, `.mark`, `.contracts` and what it asks logosctl and the
    // reader are filled in here.
    Outcome renew(RenewalInput package, const ForOwnRules& own = {});

    // The start's logosd ended before it answered: puts the configuration before back where that is possible.
    // What to add to the message. `why` is what that logosd said.
    std::string goBack(std::string_view why);
    // It answers: nothing leads back any more.
    void answered();

private:
    std::optional<SessionMark> markOf(const Bytes& held, bool* readable) const;
    std::optional<std::vector<StateEntry>> states(std::string* why);
    std::optional<std::vector<InstanceState>> shown(const std::string& instance, std::string* why);
    // `verb`: "check", or "set" to take its place.
    bool giveConfiguration(const std::string& verb, const Bytes& config, std::string* why);
    // Keeps the descriptions of the package's contracts in the session: a rule may name them when another package runs it.
    bool keepContracts(const ForOwnRules& own, std::map<std::string, std::string>& roots, std::string* why);
    // The facts for the shell. What a person should know of them goes into `said`, by what the facts of the start before say.
    // `listIsThere`: the list of the session's apps.
    Bytes tellOwnRules(const Renewal& plan, bool listIsThere, std::vector<std::string>& said) const;

    std::filesystem::path session_;
    std::string logosctl_;
    SessionFiles files_;
    CommandRunner run_;
    std::intptr_t lock_ = -1;
};

}  // namespace logos::launcher
