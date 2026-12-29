#pragma once
// The apps of this session, for the person's own access rules (OwnRulesFiles.h). The shell keeps the list, since the
// launcher cannot see an app that came and went while Basecamp ran. And it asks here before it starts an app: a rule of
// the person's can forbid something about its contract, and an app that was installed in this run can have another version
// of that contract. The rule covers it from the next start on, so it does not start before.
// What is installed comes from the Package Manager's own records, with the key that it verified. No Qt.

#include "OwnRulesFiles.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace logos::ownrules {

struct Installed {
    SeenApp app;
    std::map<std::string, std::filesystem::path> descriptions;   // of its contracts, by the root
    std::int64_t atMs = 0;   // when, since 1970
};
// The number that the Package Manager gives each state of its records; nullopt where it cannot be read. 0: there is none yet.
std::optional<std::uint64_t> installedSequence(const std::filesystem::path& pmState, std::string& why);
std::optional<std::vector<Installed>> readInstalled(const std::filesystem::path& pmState, std::string& why);

// The list with what is installed now. The newest is last. What is gone stays, up to the size that the file may have; then the
// oldest goes first, but none with a contract of these roots or a module that a rule names. An app that does not fit the list (SeenApp) is not in it. The
// list can still be too large, with very many apps.
std::vector<SeenApp> withInstalled(std::vector<SeenApp> known, const std::vector<Installed>& now, const std::set<std::string>& keep = {},
                                   const std::vector<ModuleDeny>& denied = {});

// Any thread. In a session that Basecamp's launcher does not keep there are no such rules, so this does nothing there.
class KnownApps {
public:
    using Write = std::function<bool(const std::filesystem::path&, const Bytes&)>;   // whole or not at all, for this account alone
    using Log = std::function<void(const std::string&)>;

    // `runSinceMs`: when this logosd started, since 1970. Without the launcher's facts it says what was installed in this run.
    KnownApps(std::filesystem::path session, std::filesystem::path pmState, std::int64_t runSinceMs, Write write, Log log);

    // The installed apps, by package, that have a module or a contract which no other version of the list had and no rule of the
    // person's names, while one is for another one of that app. `news`: those that came since the last look() that said it. The log
    // has the rule, once for each of these objects: logosd's log is a new one at each start of it.
    struct Grown {
        std::vector<std::string> now, news;
    };
    // Reads what is installed, if that has changed, and brings the list and the kept contracts up to date.
    Grown look();

    bool isKept() const { return m_kept; }   // by Basecamp's launcher

    // For a logosd that said late when it started: 0 in the constructor, so that every app counted as installed in this run.
    void setRunSince(std::int64_t ms) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_runSinceMs = ms;
    }

    enum class Held {
        No,
        Rule,       // a rule of the person's is for a contract of it, and was made without this version
        Contract,   // the same, but the last start saw this version and could not read its contract
        Version,    // a rule of the person's is for another version of its contract, and no start makes one for this version
        Renamed,    // a rule is for a contract or a module that another version of this app has, and this one has none of that name
        Facts,      // what the rules cover cannot be read, although it is written down. Or it is not written down, and the app was
                    // installed in this run, or nobody can say when. Also where what is installed cannot be read, and only
                    // the app's package is known
        List,       // a rule is for a contract of that name, and what is installed cannot be read
        Unlisted,   // a rule is for a contract that no app of the list has, and this app is not in the list: it can be the one
    };
    struct Answer {
        Held held = Held::No;
        std::string package;   // the app that it is about, else its module
        // With Renamed: the name that is gone, and the rule in words, where the facts have it. Then those that this version has.
        std::string name{}, rule{};
        std::vector<std::string> names{};
        bool module = false;     // they are the names of modules, not of contracts
        std::string lasting{};   // the line for the whole package, where there is one
    };
    // Whether this app is not to be started. `module` where the instance names no package.
    Answer held(const std::string& package, const std::string& version, const std::string& module);

    // What the person's rules do in this run; nullopt where nobody can say.
    std::optional<State> facts() const;
    // It is written down and cannot be read: a start of the launcher writes it again, and no app opens until then.
    bool factsAreUnfit() const { return m_unfit; }

private:
    void lookLocked();

    const std::filesystem::path m_session, m_pmState;
    std::int64_t m_runSinceMs;   // under m_mu
    const bool m_kept;
    const Write m_write;
    const Log m_log;
    std::optional<State> m_facts;
    bool m_unfit = false;
    mutable std::mutex m_mu;
    std::optional<std::uint64_t> m_sequence;
    std::vector<Installed> m_installed;
    std::vector<SeenApp> m_listed;   // the list as it is on the disk
    bool m_readable = true;   // whether m_installed is of now
    Grown m_grown;
    std::set<std::string> m_loggedGrown;   // what the log has of them
    std::string m_fault;   // the last one, so that it is said once
};

}  // namespace logos::ownrules
