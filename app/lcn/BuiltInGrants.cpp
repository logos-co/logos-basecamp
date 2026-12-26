#include "BuiltInGrants.h"

#include <QByteArray>
#include <QVariantList>

#include <algorithm>
#include <map>
#include <set>

namespace logos::lcn {
namespace {

using Provider = builtin::InstanceNames::Provider;

bool has(const std::vector<std::string>& all, const std::string& one)
{
    return std::find(all.begin(), all.end(), one) != all.end();
}

std::string textOf(const QVariantMap& m, const char* key) { return m.value(QLatin1String(key)).toString().toStdString(); }

}  // namespace

std::optional<AppGrant> appGrantOf(const QVariantMap& grant, const QString& issuer, const QString& runtimeId)
{
    const QVariantMap by = grant.value(QStringLiteral("issuer")).toMap();
    if (by.value(QStringLiteral("kind")).toString() != QLatin1String("module")
        || by.value(QStringLiteral("module")).toMap().value(QStringLiteral("module_instance_id")).toString() != issuer)
        return std::nullopt;
    const QVariantMap target = grant.value(QStringLiteral("target")).toMap();
    if (target.value(QStringLiteral("runtime_instance_id")).toString() != runtimeId) return std::nullopt;
    if (grant.contains(QStringLiteral("expires_at"))) return std::nullopt;

    AppGrant out{textOf(grant, "grant_id"), textOf(target, "module_instance_id"), textOf(grant, "status") == "active", {}};
    if (out.id.empty() || out.target.empty()) return std::nullopt;
    for (const QVariant& s : grant.value(QStringLiteral("scopes")).toList()) {
        const QVariantMap scope = s.toMap();
        if (scope.value(QStringLiteral("kind")).toString() != QLatin1String("provider-access")) continue;
        const QByteArray root = QByteArray::fromHex(
            scope.value(QStringLiteral("contract")).toMap().value(QStringLiteral("schema_root")).toString().toLatin1());
        if (root.size() != 32) continue;
        for (const QVariant& p : scope.value(QStringLiteral("providers")).toList()) {
            const QVariantMap provider = p.toMap();
            const QString at = provider.value(QStringLiteral("runtime_instance_id")).toString();
            if (!at.isEmpty() && at != runtimeId) return std::nullopt;
            Provider named{{}, textOf(provider, "provider")};
            std::copy(root.begin(), root.end(), named.contract.begin());
            if (!named.id.empty()) out.providers.push_back(std::move(named));
        }
    }
    if (out.providers.empty()) return std::nullopt;
    return out;
}

std::vector<GrantStep> planGrants(const std::vector<AppGrant>& grants, const std::vector<BuiltInKind>& kinds,
                                  const std::vector<std::string>& targets)
{
    std::vector<GrantStep> steps;
    for (const std::string& target : targets) {
        for (const BuiltInKind& kind : kinds) {
            // A grant that names something else beside a former instance is not one that Basecamp gave: it stays.
            const auto of = [&](const std::vector<std::string>& ids, bool active) {
                std::vector<const AppGrant*> found;
                for (const AppGrant& g : grants) {
                    if (g.target != target || (active && !g.active)) continue;
                    if (std::all_of(g.providers.begin(), g.providers.end(),
                                    [&](const Provider& p) { return has(ids, p.id); }))
                        found.push_back(&g);
                }
                return found;
            };
            const bool atPresent = !kind.present.empty() && !of({kind.present}, false).empty();
            std::size_t newest = kind.former.size();
            if (!atPresent)
                while (newest > 0 && of(kind.former[newest - 1].providers, false).empty()) --newest;
            if (newest == 0 && !atPresent) continue;

            GrantStep step{target, kind.first, false, {}, std::nullopt};
            const auto revokeTo = [&](std::size_t end) {
                for (std::size_t i = 0; i < end; ++i)
                    for (const AppGrant* g : of(kind.former[i].providers, true))
                        if (!has(step.revoke, g->id)) step.revoke.push_back(g->id);
            };
            const auto held = atPresent ? std::vector<const AppGrant*>{} : of(kind.former[newest - 1].providers, true);
            if (held.empty()) {
                revokeTo(kind.former.size());
            } else if (std::any_of(held.begin(), held.end(), [&](const AppGrant* g) {
                           return std::any_of(g->providers.begin(), g->providers.end(),
                                              [&](const Provider& p) { return kind.contract == p.contract; });
                       })) {
                if (kind.present.empty()) continue;  // it is not there yet: the next start
                step.issue = true;
                revokeTo(kind.former.size());
                if (newest < kind.former.size()) step.news = GrantNews{GrantNews::What::Again, target, kind.first};
            } else {
                if (!kind.contract) continue;  // not known, so nothing is said to be gone
                revokeTo(newest - 1);
                step.news = GrantNews{GrantNews::What::Gone, target, kind.first};
            }
            if (step.issue || step.news || !step.revoke.empty()) steps.push_back(std::move(step));
        }
    }
    return steps;
}

std::vector<GrantNews> settleBuiltIns(const builtin::InstanceNames& names,
                                      const std::vector<std::pair<std::string, std::optional<ContractRoot>>>& contracts,
                                      const SettleOps& ops)
{
    std::vector<GrantNews> news;
    const auto log = [&](const QString& line) { if (ops.log) ops.log(line); };
    if (std::all_of(names.all().begin(), names.all().end(), [](const auto& n) { return n.former.empty(); })) return news;

    QString why;
    const auto rows = ops.rows(&why);
    if (!rows) {
        log(QStringLiteral("the former built-ins are left for the next start: %1").arg(why));
        return news;
    }
    std::map<std::string, const SettleRow*> there;
    std::vector<std::string> targets;
    for (const SettleRow& r : *rows) {
        there[r.instance] = &r;
        if (!has(targets, r.instance)) targets.push_back(r.instance);
    }

    std::vector<BuiltInKind> kinds;
    std::set<std::string> known;   // former instances whose records the launcher has kept, or that never had one
    bool anyFormer = false;
    for (const auto& [first, contract] : contracts) {
        BuiltInKind kind{first, contract, {}, {}};
        for (const auto& n : names.all()) {
            if (n.first != first) continue;
            if (const auto at = there.find(n.present); at != there.end()) kind.present = at->second->provider;
            for (const auto& f : n.former) {
                BuiltInKind::Former former{f.instance, {}};
                for (const Provider& p : f.providers) former.providers.push_back(p.id);
                const auto at = there.find(f.instance);
                const std::string live = at == there.end() ? std::string() : at->second->provider;
                if (live.empty() || has(former.providers, live)) known.insert(f.instance);
                else former.providers.push_back(live);
                anyFormer = anyFormer || !former.providers.empty();
                kind.former.push_back(std::move(former));
            }
        }
        kinds.push_back(std::move(kind));
    }

    bool settled = true;
    if (anyFormer) {
        const auto grants = ops.grants(&why);
        if (!grants) {
            log(QStringLiteral("the apps' grants to the former built-ins are left for the next start: %1").arg(why));
            settled = false;
        } else {
            for (const GrantStep& step : planGrants(*grants, kinds, targets)) {
                const QString who = QString::fromStdString(step.target);
                const QString kind = QString::fromStdString(step.kind);
                if (step.issue && !ops.issue(step.kind, step.target, &why)) {
                    log(QStringLiteral("%1's grant to %2 was not carried over: %3").arg(who, kind, why));
                    settled = false;
                    continue;
                }
                if (step.issue) log(QStringLiteral("%1's grant to %2 was carried over").arg(who, kind));
                for (const std::string& id : step.revoke) {
                    if (ops.revoke(id, &why)) continue;
                    log(QStringLiteral("%1's former grant to %2 was not revoked: %3").arg(who, kind, why));
                    settled = false;
                }
                if (step.news) news.push_back(*step.news);
            }
        }
    }

    for (const auto& n : names.all()) {
        const bool holdsGrants = std::any_of(contracts.begin(), contracts.end(),
                                             [&](const auto& c) { return c.first == n.first; });
        for (const auto& f : n.former) {
            const auto at = there.find(f.instance);
            if (at == there.end() || f.instance == n.present) continue;
            if (holdsGrants && (!settled || known.count(f.instance) == 0u)) continue;
            const QString name = QString::fromStdString(f.instance);
            if (ops.retire(*at->second, &why)) log(QStringLiteral("the former built-in %1 was retired").arg(name));
            else log(QStringLiteral("the former built-in %1 was not retired: %2").arg(name, why));
        }
    }
    return news;
}

}  // namespace logos::lcn
