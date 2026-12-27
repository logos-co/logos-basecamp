#pragma once
// Reads `own-changes`, the person's own access rules: gives the reader (`own-rules-reader`, one source with lcn-node) the
// names and contracts that a line can have here, and turns its words into rules with logosctl. What becomes of the rules,
// OwnRules.h decides.

#include "SessionCommands.h"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace logos::launcher {

// A contract that a line can name, with the file that describes it.
struct NamedContract {
    std::string name;
    std::string version;   // empty as long as the name has had one
    std::string root;      // hex
};

class OwnRulesReader {
public:
    // `program`: empty where a package has no reader yet (Windows).
    OwnRulesReader(std::filesystem::path session, std::string program, std::string logosctl, SessionFiles files, CommandRunner run);

    // The instances of the session, asked at most once.
    std::function<std::optional<std::vector<InstanceState>>(std::string* why)> instances;

    bool there() const { return !program_.empty(); }
    RenewalInput::OwnReader functions();
    // Every app that the session has or had. What the list says of an app that is there counts only for its key.
    std::optional<std::vector<KnownApp>> apps(const OwnNames& builtIns, std::string* why);
    // Of the last apps(): why the list of the session's apps was not used, although it is there; and whether it is.
    const std::string& listFault() const { return listFault_; }
    bool listIsThere() const { return listIsThere_; }
    // Adds to the file what lines() was given last. `changed`: somebody wrote the file since.
    bool add(const std::vector<OwnBlock>& blocks, bool* changed, std::string* why);

private:
    using Value = logos::sdk::cbor::Value;
    std::optional<Value> ask(const char* call, std::vector<logos::sdk::cbor::Entry> input, int* code, std::string* why);
    // The same with the table for these names. A description that the reader does not take is left out.
    std::optional<Value> askWithTable(const char* call, const OwnNames& names, std::vector<logos::sdk::cbor::Entry> input, int* code,
                                      std::string* why);
    bool isDescribed(const std::string& root) const;
    std::vector<NamedContract> contracts(const OwnNames& names, const std::vector<KnownApp>& apps) const;
    std::optional<std::vector<OwnLine>> lines(const OwnNames& names, const std::vector<OwnBlock>& add, std::string* why);
    std::optional<std::vector<RenewalInput::OwnReader::Written>> written(const OwnNames& names, const std::vector<Value>& rules,
                                                                         std::string* why);
    std::optional<Value> gives(const std::vector<std::string>& words, std::string* why);

    std::filesystem::path session_;
    std::string program_, logosctl_;
    SessionFiles files_;
    CommandRunner run_;
    std::optional<OwnNames> names_;          // of the last lines()
    std::optional<std::string> digest_;      // of the file as lines() read it
    std::set<std::string> unusable_;         // roots of descriptions that the reader does not take
    std::string listFault_;                  // why known-apps.cbor was not used, although it is there
    bool listIsThere_ = true;
    std::vector<std::uint8_t> noRules_;      // a policy without any, as logosctl writes it
};

}  // namespace logos::launcher
