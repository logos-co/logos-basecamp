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

// One app by one package, version and key. An app stays in the list when it is gone.
struct SeenApp {
    std::string package, version;
    std::string signer;       // the publisher's key in hex; empty: nobody verified it
    bool installed = false;   // when the shell last looked
    std::vector<std::string> modules;
    std::map<std::string, std::string> contracts;   // by the name of the module that provides it: the root in hex
    bool operator==(const SeenApp&) const = default;
};
Bytes encodeApps(const std::vector<SeenApp>& apps);
std::optional<std::vector<SeenApp>> decodeApps(std::span<const std::uint8_t> bytes);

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
    // Modules that a rule of the person's lets something control. Such a rule has the name alone, and logosd sets up no
    // new app of that name while it holds. Whether a restart ends that: it does not where the line cannot be read any more.
    std::map<std::string, bool> controlled;
    bool operator==(const State&) const = default;
};
Bytes encodeState(const State& state);
std::optional<State> decodeState(std::span<const std::uint8_t> bytes);

enum class Found { Yes, No, Unfit };
// `why` has the path in it. On Windows the folder's access list stands in for the rights and the owner.
Found readPrivate(const std::filesystem::path& file, Bytes& out, std::string& why);

// The root of the contract that a description (`.lcnbd`) is of, in hex, as the file says it.
std::optional<std::string> primaryRoot(std::span<const std::uint8_t> description);
std::filesystem::path contractFile(const std::filesystem::path& session, const std::string& root);

}  // namespace logos::ownrules
