#pragma once
// After an update of Basecamp, what an installed app may ask of the built-ins goes on.
//
// An app holds a grant to `shell` (it may ask the person for confirmation) and one to `intents` (it may send requests
// to other apps). A grant names the provider record of an instance, and an update gives a changed built-in a new
// instance. So at every start the shell carries the grants over to the present one, and then ends what is left of the
// former ones. Nothing is derived from what an app asks for: a grant that the person revoked stays revoked.
//
// For each app and each of the two kinds the newest instance decides that ever had a grant of this kind for this app:
//   - the present one, active or revoked: every active former grant is revoked;
//   - a former one with an active grant: the present one gets it, then every active former one is revoked;
//   - a former one whose grants are all revoked: nothing is issued, and every active former one is revoked;
//   - none: nothing. No app gets a kind that it did not have.
// An app that was made for a contract that this Basecamp does not have any more keeps its former grant as it is: a later
// Basecamp may have that contract again, and until then the person sees it in Settings and can revoke it.
//
// Pure: the Runtime and the authority are SettleOps; LcnCoreRuntime wires them.
#include "../interfaces/InstanceNames.h"

#include <QString>
#include <QVariantMap>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace logos::lcn {

using ContractRoot = std::array<std::uint8_t, 32>;

// One grant that an app holds from lcn_call, with the provider records that it names.
struct AppGrant {
    std::string id;
    std::string target;
    bool active = false;
    std::vector<builtin::InstanceNames::Provider> providers;
};

// Reads one entry of the authority's list_grants. Nullopt for a grant that is not one of these: another issuer, one with
// an end of its own (a person gave it, and it ends by itself), another node's, or one that names no provider.
std::optional<AppGrant> appGrantOf(const QVariantMap& grant, const QString& issuer, const QString& runtimeId);

// One of the two kinds, in this session.
struct BuiltInKind {
    std::string first;                      // "shell" or "intents"
    std::optional<ContractRoot> contract;   // what this package's one has; none when the package's files do not say
    std::string present;                    // the present instance's provider record; empty when it has none yet
    struct Former {
        std::string instance;
        std::vector<std::string> providers;
    };
    std::vector<Former> former;             // the oldest first
};

// What the window says, once for each new instance.
struct GrantNews {
    enum class What { Gone, Again };
    What what{};
    std::string target;
    std::string kind;
    bool operator==(const GrantNews&) const = default;
};

struct GrantStep {
    std::string target;
    std::string kind;
    bool issue = false;               // first: a failure leaves everything as it is, for the next start
    std::vector<std::string> revoke;  // then
    std::optional<GrantNews> news;    // when the step went through
};

// The steps for `grants`, of apps that are still there (`targets`).
std::vector<GrantStep> planGrants(const std::vector<AppGrant>& grants, const std::vector<BuiltInKind>& kinds,
                                  const std::vector<std::string>& targets);

// One row of the Runtime's list, as this needs it.
struct SettleRow {
    std::string instance;
    std::string module;
    std::string provider;
};

struct SettleOps {
    std::function<std::optional<std::vector<SettleRow>>(QString* err)> rows;   // whole and local, or nothing
    std::function<std::optional<std::vector<AppGrant>>(QString* err)> grants;  // every one, revoked ones too
    std::function<bool(const std::string& kind, const std::string& target, QString* err)> issue;
    std::function<bool(const std::string& grantId, QString* err)> revoke;
    std::function<bool(const SettleRow& row, QString* err)> retire;            // stopped first
    std::function<void(const QString& line)> log;
};

// The step of a start: the grants, then every former instance that the Runtime still has is retired. Only names that
// `names` lists: an instance of the same module that a person made is not touched. A former `shell` or `intents` stays
// until its provider records are in `names`, which the launcher keeps for the next update: with the instance the Runtime
// forgets them. What could not be done is logged and done by the next start.
std::vector<GrantNews> settleBuiltIns(const builtin::InstanceNames& names,
                                      const std::vector<std::pair<std::string, std::optional<ContractRoot>>>& contracts,
                                      const SettleOps& ops);

}  // namespace logos::lcn
