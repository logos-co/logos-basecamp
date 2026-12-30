#pragma once
// What a start makes of a session that exists: this package's configuration, with what is the person's in it.
//
// The package's part is renewed as a whole. The Runtime takes no other bytes under an instance name that it knows, so a
// built-in that changed gets a new name, and its state moves there. What no package writes stays as it is.
// Values in, values out: no file is read here and no program run. main.cpp does that.

#include "DaemonConfigBuilder.h"
#include "OwnRules.h"
#include "../app/interfaces/InstanceNames.h"

#include <logos/sdk/cbor.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logos::launcher {

// Raise it when a built-in's stored state, the Runtime's own store or logosd's configuration takes a form that the
// packages before cannot read. A package with a lower number leaves the session alone.
inline constexpr std::uint64_t kStoredForms = 1u;

// One thing that a person set on a built-in: a key of its configuration, or a permission.
struct PersonsSetting {
    std::string builtIn;          // by the name that it had first
    bool permission = false;
    std::string name;
    std::optional<Bytes> value;   // a permission's constraints, or the key's value; none: taken away
    bool operator==(const PersonsSetting&) const = default;
};
// "the setting confirm_requesters of intents"
std::string describe(const PersonsSetting& s);

// What the session's configuration was when a package set it, beside that configuration.
struct SessionMark {
    std::string version;                  // the package's
    std::uint64_t storedForms = kStoredForms;
    std::string linkRoot;                 // hex: what the session's shell answers to
    std::string packageManagerRoot;       // hex; empty when the package has none
    Bytes held;                           // the configuration as it was set
    bool answered = false;                // a logosd has answered with it
    Bytes packaged;                       // the same as the package alone wanted it
    logos::builtin::InstanceNames names;  // every built-in that the session has had
    std::vector<PersonsSetting> leftOut;  // what a package did not take; a later one may
    // The permissions with which a package alone would have made an instance, where `packaged` says something else by
    // now. They count only when the Runtime makes it.
    std::map<std::string, Bytes> made;
    std::vector<OwnRecord> own;           // the person's own rules that have applied
    std::map<std::string, std::string> contracts;   // what a line can name of the package's: the root, in hex

    // What to go back to when logosd refuses `held`: there until a logosd has answered with it.
    struct Before {
        Bytes held;
        Bytes mark;                       // empty: that one was set by a package from before the marks
    };
    std::optional<Before> before;
};

Bytes encodeMark(const SessionMark& mark);
std::optional<SessionMark> decodeMark(std::span<const std::uint8_t> bytes);

// One state directory, as `logosctl --json state list` tells of it, and as logosd's next start has it. An end of logosd between
// the record of a move and the renaming of the directory leaves it under the former name. That start renames it before anything
// else, so it counts here as there under the new name and not under the former one.
struct StateEntry {
    std::string assignment;
    std::string instance;     // who has it; empty for nobody
    bool present = false;     // the directory is there
    bool taken = false;       // a transfer brought it: the entry of state_transfers was applied
    std::string from;         // the directory that a move made it of; empty for none
};
std::optional<std::vector<StateEntry>> parseStateList(std::string_view json);
// One instance, as `logosctl --json state show` tells of it.
struct InstanceState {
    std::string instance, module;
    std::string package, version;   // of an app; empty for a built-in
    std::vector<logos::builtin::InstanceNames::Provider> providers;   // one for each contract
    std::optional<std::map<std::string, Bytes>> permissions;          // each with its constraints; none: not known
    bool permissionsChanged = false;    // since the instance was made
    bool configurationChanged = false;  // by a person, since the session's configuration gave it a value
    bool refused = false;               // no start takes the value that the session's configuration gives it now
    bool unusable = false;              // its configuration is under another declaration
    std::optional<Bytes> value;         // what the next start would use; there when the instance was asked for by name
};
std::optional<std::vector<InstanceState>> parseStateShow(std::string_view json);
// What a command of logosctl says of its failure: the message in its answer, or all of what it wrote.
std::string messageOf(std::string_view said);

struct Renewal {
    std::string refused;               // why the session is left as it is; empty: go on
    bool write = false;                // `mark.held` is another configuration than the held one
    SessionMark mark;                  // `before` is set when `write` is
    std::vector<std::string> renewed;  // the built-ins that got a new instance, by their first names
    bool keepReplaced = false;         // a person may have changed the held one: it is kept in a folder of its own
    // The person's own access rules. `addToOwn` goes into the file before the configuration is set: deny rules that
    // somebody gave the session in another way.
    OwnRules own;
    bool follow = true;                    // the rules are made from the person's lines, so a version that comes later gets them
    std::map<std::string, std::set<std::string>> denied;   // deniedContracts()
    std::map<std::string, std::string> ruleFor;            // rulesOfDenied()
    std::vector<ownrules::ModuleDeny> deniedModules;       // deniedModules()
    std::vector<UnmatchedDeny> unmatched;  // unmatchedDenies()
    std::vector<KnownApp> apps;            // what the reader of the store and `known-apps` gave, if a line needed it
    std::vector<OwnBlock> addToOwn;
    std::vector<std::string> taken;        // the lines in it
    std::vector<std::string> refusedOwn;   // rules that logosd's own check does not take; they do not hold
    std::vector<std::string> uncovered;    // apps that the shell holds back, since no rule covers their contract or a module of theirs
    std::vector<std::string> byName;       // a line for each rule that had to be kept whole and can be said with names now
    std::vector<std::string> gone;         // rules that allow something and that no package wrote: they do not hold any more
    std::vector<std::string> backAgain;    // the package's own that somebody had taken out, each as the deny line for it
    std::size_t rulesByHand = 0;           // how many are gone; 0 without a mark, since nobody can tell whose they were
    std::vector<PersonsSetting> kept;     // what a person set on this package's built-ins and still holds
    std::vector<PersonsSetting> leftOut;  // and what this package does not take
};

// The contract `consent_prompt` as each published package had it. Every package denies it to the shell and to the
// system's own instances; in a session from before the marks that rule is known by these alone. One that changes the
// contract adds the former root (tst_session_renewal compares).
extern const std::vector<std::string> kPublishedConsentRoots;

struct RenewalInput {
    const DaemonConfigSpec* package = nullptr;   // with the names that the built-ins had first
    std::string version;
    std::string linkRoot;
    std::string packageManagerRoot;
    Bytes held;
    std::optional<SessionMark> mark;
    std::set<std::string> startFresh;            // built-ins whose former state is given up
    // Asked once, and only when an instance is replaced or an earlier transfer is still in the file.
    std::function<std::optional<std::vector<StateEntry>>(std::string* why)> states;
    // Asked only when a file is written: every instance, or the named one with its value.
    std::function<std::optional<std::vector<InstanceState>>(const std::string& instance, std::string* why)> shown;
    std::map<std::string, std::string> contracts;   // this package's, by name: the root, in hex
    // Every app that the session has or had; asked only for a rule that names one. `names`: this package's.
    std::function<std::optional<std::vector<KnownApp>>(const OwnNames& names, std::string* why)> apps;
    // The person's own rules (OwnRulesReader.h). Without a reader the file is not looked at, and a deny that somebody gave
    // the session is carried over as it stands. It does not follow an update of the app then, so the app stays closed.
    struct OwnReader {
        // The lines of the file, and after them those of `add`. `names`: this package's.
        std::function<std::optional<std::vector<OwnLine>>(const OwnNames& names, const std::vector<OwnBlock>& add, std::string* why)> lines;
        // A line for each of these rules. `names`: of the configuration that they come from. Empty: there is none.
        struct Written {
            std::string text;
            std::vector<std::vector<std::string>> commands;
            bool oneVersion = false;   // it does not follow an update of the app
            std::string why;
        };
        std::function<std::optional<std::vector<Written>>(const OwnNames& names, const std::vector<logos::sdk::cbor::Value>& rules,
                                                          std::string* why)> written;
        std::function<std::optional<logos::sdk::cbor::Value>(const std::vector<std::string>& words, std::string* why)> gives;
    };
    std::optional<OwnReader> own;
    std::string now;   // the time, for the comment over what is added
    // Whether logosd takes this configuration, and why not. Asked only when a person has set something.
    std::function<bool(const Bytes& config, std::string* why)> fits;
};

Renewal planRenewal(const RenewalInput& in);

// Whether another package than this one gave the session what it runs with. The same package from another place is not
// another one, nor is a build with the same built-ins and the same version.
bool anotherPackages(const SessionMark& mark, const DaemonConfigSpec& package, const std::string& version);

// After logosd refused the renewed configuration: whether the one before can go back. It can as long as no transfer of
// the new one was applied, since an applied one retired the instance that the old configuration names.
bool canGoBack(const SessionMark& mark, const std::vector<StateEntry>& states);

}  // namespace logos::launcher
