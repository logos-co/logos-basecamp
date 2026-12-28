#pragma once
// What the launcher and the shell tell each other about the person's own access rules (`own-changes`), in the session's
// folder:
//   known-apps.cbor         every app that this session has or had, with its publisher's key. The shell writes it.
//   own-changes-state.cbor  what the rules do in this run. The launcher writes it before logosd starts.
//   known-contracts/        descriptions of contracts, each by its root. Both add to it. The root in the name is the check:
//                           who reads one computes it again.
// The first two decide to which key an allow is bound and which app does not start. So they are read as `own-changes` is:
// this account's own file, no link, no rights for others, a bound on the size, and nothing in it that is not known here.
// No Qt: both use it.

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace logos::ownrules {

using Bytes = std::vector<std::uint8_t>;

// Beside them, and only in a session that Basecamp's launcher keeps (launcher/SessionRenewal.h).
inline constexpr const char* kMark = "basecamp-mark.cbor";
inline constexpr const char* kOwnChanges = "own-changes";
inline constexpr const char* kKnownApps = "known-apps.cbor";
inline constexpr const char* kState = "own-changes-state.cbor";
inline constexpr const char* kContracts = "known-contracts";
inline constexpr std::size_t kMostBytes = 1u << 20u;
// The list may be larger. Whoever makes an app decides what stands in it, so what one app can add has a bound too: the names
// are as long as the Package Manager lets them be, and that bound has no number of modules. With both, no app can make
// the list unreadable. A new form of it has to read this one: where it cannot be read, a start can end (RenewSession.h).
inline constexpr std::size_t kMostListBytes = 4u << 20u, kMostModules = 256u, kLongestModule = 64u, kLongestPackage = 128u;

// One app by one package, version and key, with these modules and contracts: a package that comes again under the same version text
// and has others is another entry. An app stays in the list when it is gone.
struct SeenApp {
    std::string package, version;
    std::string signer;       // the publisher's key in hex; empty: nobody verified it
    bool installed = false;   // when the shell last looked
    std::vector<std::string> modules;
    std::map<std::string, std::string> contracts;   // by the name of the module that provides it: the root in hex
    bool operator==(const SeenApp&) const = default;
    bool isEntryOf(const SeenApp& o) const {   // installed or not
        return package == o.package && version == o.version && signer == o.signer && modules == o.modules && contracts == o.contracts;
    }
    bool fitsTheList() const;
};
Bytes encodeApps(const std::vector<SeenApp>& apps);
std::optional<std::vector<SeenApp>> decodeApps(std::span<const std::uint8_t> bytes);

// A rule of the person's that forbids something and names a module: who asks, who is asked, or what is started or controlled. It
// holds for whoever has the name. A version of an app that gives the module another one is not covered.
struct ModuleDeny {
    std::string module;
    std::string package, signer;   // that the rule asks for beside it; empty: any
    std::string rule;              // in words, as the person reads it; empty: too long for the facts
    bool operator==(const ModuleDeny&) const = default;
};

struct State {
    // Of the rules that are for one app, by its package, else its module.
    struct ForApp {
        std::uint32_t stay = 0;      // they forbid something, and the app is not there
        std::uint32_t oneVersion = 0;   // of these: for one version of its contract alone, so they do not follow an update
        std::uint32_t wait = 0;      // they allow something, until the app is back
        std::uint32_t another = 0;   // the same, and the name has another package or key now
        std::uint32_t several = 0;   // the name has had several, and the rule does not say which one is meant
        std::uint32_t unknown = 0;   // it is not known who signed the app
        std::uint32_t former = 0;    // they forbid something, for a version alone that is not the present one
        bool operator==(const ForApp&) const = default;
    };
    // As long as it stays the same, the person was told.
    struct Lasting {
        std::map<std::string, ForApp> apps;
        std::uint32_t asBefore = 0;   // this version cannot read them any more, and what they gave last holds
        std::uint32_t refused = 0;    // logosd's check does not take them
        std::uint32_t unmatched = 0;  // they forbid something about a contract that no app of the list has
        bool operator==(const Lasting&) const = default;
    };
    std::string at;   // when; it tells one start from another
    Lasting lasting;
    // In this start alone.
    std::uint32_t taken = 0;       // forbids something and was not in `own-changes`: it is there now
    std::uint32_t gone = 0;        // allowed something and was not in `own-changes`: it does not hold any more
    std::uint32_t backAgain = 0;   // rules of Basecamp that somebody had taken out
    // Whether a start makes the rules anew for a version of an app that comes later. Else they stay as they were given.
    bool follow = true;
    // The contracts of apps that a rule of the person's forbids something about, by name, with every version that the
    // launcher knew when it made the rules. One with another root came later, and no rule covers it yet.
    std::map<std::string, std::set<std::string>> denied;
    // A rule for each of these contracts, as the person reads it: for the window. The launcher leaves out what is too long.
    std::map<std::string, std::string> rules;
    std::vector<ModuleDeny> modules;
    // Modules that a rule of the person's lets something control. Such a rule has the name alone, and logosd sets up no
    // new app of that name while it holds. Whether a restart ends that: it does not where the line cannot be read any more.
    std::map<std::string, bool> controlled;
    bool operator==(const State&) const = default;
};
// The rules are the person's, and the facts have a bound. A rule that is not here is in the launcher's log all the same.
inline constexpr std::size_t kLongestRule = 600u, kMostRuleBytes = 64u << 10u;
Bytes encodeState(const State& state);
std::optional<State> decodeState(std::span<const std::uint8_t> bytes);

// The names under which `before` has a contract that a rule is about (`denied`) and `now` has none: two versions of one app, by
// package and key. The name comes from the app's own record, so the contract can be there under another one, which no rule
// covers. Not lost is one whose very content is there under another name: a rule has the root, so it goes on for that one.
inline std::vector<std::string> namesLost(const std::map<std::string, std::string>& before, const std::map<std::string, std::string>& now,
                                          const std::map<std::string, std::set<std::string>>& denied) {
    std::vector<std::string> out;
    for (const auto& [name, root] : before) {
        const auto rules = denied.find(name);
        if (rules == denied.end() || now.count(name) != 0u) continue;
        if (std::none_of(now.begin(), now.end(), [&rules](const auto& c) { return rules->second.count(c.second) != 0u; })) out.push_back(name);
    }
    return out;
}

// The same for the modules of two versions of one app: the first rule for a name that is gone, or none.
const ModuleDeny* moduleLost(const std::string& package, const std::string& signer, const std::vector<std::string>& before,
                             const std::vector<std::string>& now, const std::vector<ModuleDeny>& denied);
// The line that says the same of every module of the package, whatever they are called: `--subject-package` in the place of
// `--subject-module`, and for a start or a stop `--target-package` in the place of `--target-module`. By the package alone and not
// its key, which would make a deny narrower. Empty where `rule` is no line, where the reader could read it in another way than it
// is read here, and where it names the module as one whose contract is used: a provider's pattern is for one contract, so no line
// covers all that an app provides. For those there are the words below.
std::string forThePackage(const std::string& rule, const std::string& module, const std::string& package);
std::string wordsForThePackage(const std::string& line, const std::string& package);   // what stands before it
inline constexpr const char* kForTheNamedOne = "Such a rule is for the contract or module that it names, and no rule is for all that an app "
                                               "provides. After a new version, look at what the app has.";

enum class Found { Yes, No, Unfit };
// `why` has the path in it. On Windows the access lists stand in for the rights: no other account can change the file or its
// folder, but one that may read them does no harm.
Found readPrivate(const std::filesystem::path& file, Bytes& out, std::string& why, std::size_t most = kMostBytes);

// The root of the contract that a description (`.lcnbd`) is of, in hex, as the file says it.
std::optional<std::string> primaryRoot(std::span<const std::uint8_t> description);
std::filesystem::path contractFile(const std::filesystem::path& session, const std::string& root);

}  // namespace logos::ownrules
