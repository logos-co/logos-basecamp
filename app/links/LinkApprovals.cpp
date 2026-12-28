#include "LinkApprovals.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace {

QString text(const QVariantMap& m, const char* key)
{
    return m.value(QString::fromLatin1(key)).toString();
}

// A plan row as what installs: the release, where from, and who signed it
// (or the file's digest, for an unsigned one).
QString releaseOf(const QVariantMap& row)
{
    const QJsonObject o{{QStringLiteral("name"), text(row, "name")},
                        {QStringLiteral("version"), text(row, "version")},
                        {QStringLiteral("rootHash"), text(row, "rootHash")},
                        {QStringLiteral("repositoryUrl"), text(row, "repositoryUrl")},
                        {QStringLiteral("signer"), text(row, "signer")},
                        {QStringLiteral("sha256"), text(row, "sha256")},
                        {QStringLiteral("optional"), row.value(QStringLiteral("optional")).toBool()}};
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

// What a summary() warns about: that it asks, each package not trusted (and
// how), each publisher not trusted yet (and whose name it uses).
QSet<QString> warnings(const QVariantMap& trust)
{
    QSet<QString> out;
    if (trust.value(QStringLiteral("needsPrompt")).toBool()) out << QStringLiteral("asks");
    for (const QVariant& v : trust.value(QStringLiteral("packages")).toList()) {
        const QVariantMap p = v.toMap();
        out << QStringList{QStringLiteral("package"), text(p, "name"), text(p, "version"), text(p, "status"),
                           text(p, "did")}.join(QLatin1Char('\n'));
    }
    for (const QVariant& v : trust.value(QStringLiteral("publishers")).toList()) {
        const QVariantMap p = v.toMap();
        out << QStringList{QStringLiteral("publisher"), text(p, "did"), text(p, "impersonates")}
                   .join(QLatin1Char('\n'));
    }
    return out;
}

} // namespace

QString LinkApprovals::notCovered(const Shown& shown, const Now& now, const linkplan::Planner::Installed& installed)
{
    using State = linkplan::Row::State;
    const QVariantList shownPlan = shown.value(QStringLiteral("plan")).toList();
    const QVariantMap shownTrust = shown.value(QStringLiteral("trust")).toMap();
    if (shownPlan.isEmpty() || shownTrust.isEmpty()) return QStringLiteral("not_shown");
    if (!now.plan.problem.isEmpty() || now.plan.rows.isEmpty()) return QStringLiteral("unplanned");
    const auto any = [&now](State state) {
        return std::any_of(now.plan.rows.cbegin(), now.plan.rows.cend(),
                           [state](const linkplan::Row& r) { return r.state == state; });
    };
    if (any(State::Outside)) return QStringLiteral("outside");
    if (any(State::Change)) return QStringLiteral("change");
    if (now.trust.value(QStringLiteral("blocked")).toBool()) return QStringLiteral("blocked");

    QHash<QString, QVariantMap> waiting;   // shown, by release, and not seen coming yet
    for (const QVariant& r : shownPlan) waiting.insert(releaseOf(r.toMap()), r.toMap());
    bool itself = false;
    for (const QVariant& r : now.approved) {
        if (!waiting.remove(releaseOf(r.toMap()))) return QStringLiteral("plan");
        itself = itself || text(r.toMap(), "name") == now.plan.rows.first().name;
    }
    if (!itself) return QStringLiteral("plan");
    for (const QVariantMap& r : std::as_const(waiting)) {
        const linkplan::Copy copy = installed(text(r, "name"));
        if (copy.rootHash.isEmpty() || copy.rootHash != text(r, "rootHash") || copy.version != text(r, "version"))
            return QStringLiteral("plan");
    }
    if (!warnings(shownTrust).contains(warnings(now.trust))) return QStringLiteral("trust");
    return {};
}

bool LinkApprovals::asksForMore(const linkplan::Plan& plan, const logos::InstallChoices& asked)
{
    for (auto it = asked.selection.cbegin(); it != asked.selection.cend(); ++it)
        if (it.value().toBool()) return true;   // nothing optional is ever planned
    for (auto it = asked.pins.cbegin(); it != asked.pins.cend(); ++it) {
        const linkplan::Row* r = plan.row(it.key());
        if (!r || r->version != it.value().toString()) return true;
    }
    return false;
}

void LinkApprovals::approve(const QString& repositoryUrl, const QVariantMap& shownByApp, qint64 nowMs)
{
    if (repositoryUrl.isEmpty() || shownByApp.isEmpty()) return;
    m_approvals.insert(repositoryUrl, {shownByApp, nowMs + kMaxHoldMs, ++m_clicks});
}

void LinkApprovals::revoke(const QString& repositoryUrl)
{
    m_approvals.remove(repositoryUrl);
}

bool LinkApprovals::holds(const QString& app, const QString& repositoryUrl, qint64 nowMs) const
{
    const auto it = m_approvals.constFind(repositoryUrl);
    return !app.isEmpty() && it != m_approvals.constEnd() && it->until >= nowMs && it->shownByApp.contains(app);
}

LinkApprovals::Taken LinkApprovals::take(const QString& app, const QString& repositoryUrl, qint64 nowMs)
{
    if (!holds(app, repositoryUrl, nowMs)) return {};
    Approval& approval = m_approvals[repositoryUrl];
    return {approval.shownByApp.take(app).toMap(), approval.click};
}

bool LinkApprovals::stands(const QString& repositoryUrl, quint64 click, qint64 nowMs) const
{
    const auto it = m_approvals.constFind(repositoryUrl);
    return it != m_approvals.constEnd() && it->click == click && it->until >= nowMs;
}
