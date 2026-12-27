#pragma once
// The person's own access rules, `own-changes` in the session's folder: what each line gives in this start, and what the
// session's configuration has that nobody wrote there.
//
// A small program that lcn-node shares with Basecamp reads the file and knows logosctl's options (OwnRulesReader.h). Here is
// what is Basecamp's alone: apps come and go. An allow is for the app that it was written for, by package and key; a deny
// stays, whoever has the name. A line stops a start only if it has never applied.
// Values in, values out: no file is read here and no program run.

#include "../app/lcn/OwnRulesFiles.h"

#include <logos/sdk/cbor.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace logos::launcher {

using Bytes = std::vector<std::uint8_t>;

// What a line can name of a package of Basecamp.
struct OwnNames {
    struct BuiltIn {
        std::string first, module, present;   // the instance's name at first and now
        bool operator==(const BuiltIn&) const = default;
    };
    std::vector<BuiltIn> builtIns;
    std::map<std::string, std::string> contracts;   // by name: the root, in hex
    bool operator==(const OwnNames&) const = default;
};

// Who made an app: its package, and the key that signed it (hex; empty where nobody verified it).
struct AppOrigin {
    std::string package;
    std::string signer;
    bool operator==(const AppOrigin&) const = default;
};

// An app that this session has or had. One that came back with another key is another entry.
struct KnownApp {
    AppOrigin origin;
    std::vector<std::string> modules;
    std::map<std::string, std::string> contracts;   // by name: the root, in hex
    bool there = false;
    std::set<std::string> undescribed;   // of those roots: the reader does not have them, so no line gives a rule for one
};

// One line of the file, as the reader tells of it.
struct OwnLine {
    struct Named {   // what it names that comes from an app: one of these
        std::string at;   // subject, provider, target, recipient or contract
        std::string module, package, signer, contract;
    };
    struct Fault {
        std::string kind;   // form, unknown or instance
        std::string what;
        std::string text;
    };
    std::uint64_t number = 0;
    bool taken = false;   // the launcher wrote it
    std::string key;      // empty: it can never apply
    std::string shown;
    std::string kind;     // deny, allow, issue, revoke or inspect
    std::vector<std::vector<std::string>> commands;
    std::optional<Bytes> kept;   // `kept-rule`: the rule itself
    bool oneVersion = false;     // it has a contract by its root, or one version of it: it does not follow an update
    std::vector<Named> names;
    std::vector<std::string> notes;   // what the reader says about a line that it takes
    std::vector<Fault> faults;
};

// What the launcher adds to the file. The reader writes the `#` before each line of the comment.
struct OwnBlock {
    std::vector<std::string> comment;
    std::vector<std::string> lines;
};

// What the mark keeps of a line that applied.
struct OwnRecord {
    std::string key;
    // The app that it is for, by the module that the line names, or by the contract or package (`contract chat`).
    std::map<std::string, AppOrigin> boundTo;
    std::vector<Bytes> rules;   // what it gave last. Of a deny: all that it ever gave
    bool leftOut = false;       // logosd's check refused it, so it is not in the configuration
    bool told = false;          // the person has the line that says a kept rule with names
    bool operator==(const OwnRecord&) const = default;
};

struct OwnRulesInput {
    std::vector<OwnLine> lines;
    std::vector<KnownApp> apps;
    std::vector<OwnRecord> before;
    std::map<std::string, std::string> renamed;   // each name that a built-in had, and its present one
    // The rule that these words of logosctl give.
    std::function<std::optional<logos::sdk::cbor::Value>(const std::vector<std::string>& words, std::string* why)> gives;
};

struct OwnRules {
    struct Given {
        std::uint64_t number = 0;
        std::string shown;
        bool first = false;   // it has never applied, and the person wrote it: what is wrong with it stops the start
        OwnRecord record;     // what it gives now, and what the mark keeps
        std::set<std::string> contracts;   // that it names, also one that nothing here knows any more
        std::set<std::string> former{};    // of a deny: roots that it was for at an earlier start and is not now
        bool asBefore = false;   // it cannot be read any more, and gives what it gave last
    };
    using News = logos::ownrules::State::ForApp;
    std::vector<std::string> faults;   // the start stops for these
    std::vector<Given> given;
    std::map<std::string, News> news;   // by the app's package, else its module
    std::uint32_t asBefore = 0;        // lines that this version cannot read any more; what they gave last holds
    std::vector<std::string> said;     // the lines themselves, for the log
    std::vector<std::string> notes;    // about lines that the person has just written, for the log
};

OwnRules ownRules(const OwnRulesInput& in);

// The contracts of apps that a deny is about, by the contract's name, with every root that the rules were made with. An app
// that comes with another one is not covered before the next start. `follow`: this start made the rules from the person's
// lines, for each version that it knows. Else a deny is for the versions that it names, and no start covers another one.
std::map<std::string, std::set<std::string>> deniedContracts(const std::vector<OwnRules::Given>& given,
                                                             const std::vector<KnownApp>& apps, bool follow);

// Of the same contracts: the first of these rules, in words.
std::map<std::string, std::string> rulesOfDenied(const std::vector<OwnRules::Given>& given, const std::vector<KnownApp>& apps);

// An app that is there, and a contract that a deny is about: another version of the app has it, and this one has none of that
// name. It can be one of the others now, which no rule covers.
struct LostContract {
    std::string package, name;
    std::vector<std::string> names;   // that this version has
};
std::vector<LostContract> lostContracts(const std::vector<KnownApp>& apps, const std::map<std::string, std::set<std::string>>& denied);

// The modules that a deny names, each with the first rule for it, and the same question about them. `notApps`: the modules of this
// Basecamp and of the system. No app may have the name of one.
std::vector<ownrules::ModuleDeny> deniedModules(const std::vector<OwnRules::Given>& given, const std::set<std::string>& notApps);
struct LostModule {
    std::string package;
    ownrules::ModuleDeny deny;
    std::vector<std::string> names;
};
std::vector<LostModule> lostModules(const std::vector<KnownApp>& apps, const std::vector<ownrules::ModuleDeny>& denied);

// A deny on a contract or a module that neither an app nor this Basecamp has, as far as anybody here knows. It holds back no app
// of the list, since nobody can tell which one it is for. An app that is not in the list stays closed.
struct UnmatchedDeny {
    std::string what;    // "contract " and its root in hex, or "module " and its name
    std::string shown;   // the rule in words
};
// `basecamps`: the contracts of this Basecamp, by name.
std::vector<UnmatchedDeny> unmatchedDenies(const std::vector<OwnRules::Given>& given, const std::vector<KnownApp>& apps,
                                           const std::map<std::string, std::string>& basecamps, const std::set<std::string>& notApps);

// The modules that a rule lets something control, by the name alone (G295). True: the next start takes the rule out where
// the app is gone.
std::map<std::string, bool> controlledModules(const std::vector<OwnRules::Given>& given);

// Rules with one scope each: a rule with several says the same as one for each of them. Not so for an allow of a start,
// which has to hold the start and its permissions together: that one stays whole.
std::vector<logos::sdk::cbor::Value> apart(const std::vector<logos::sdk::cbor::Value>& rules);

// Gives the instances that a rule names their present names.
void givePresentNames(logos::sdk::cbor::Value& rule, const std::map<std::string, std::string>& renamed);

// What a session's policy has beside what a package wrote, and the other way.
struct RulesByHand {
    std::vector<logos::sdk::cbor::Value> denies;
    std::vector<logos::sdk::cbor::Value> others;
    std::vector<logos::sdk::cbor::Value> takenOut;
};
// `own`: what the lines of the file gave in the configuration that is held.
RulesByHand rulesByHand(const std::vector<logos::sdk::cbor::Value>& held, const std::vector<logos::sdk::cbor::Value>& packaged,
                        const std::vector<Bytes>& own);

logos::sdk::cbor::Value recordsValue(const std::vector<OwnRecord>& records);
std::vector<OwnRecord> recordsFrom(const logos::sdk::cbor::Value* v);

}  // namespace logos::launcher
