#include "LinkConsent.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>


namespace {

QString text(const QVariantMap& m, const char* key)
{
    return m.value(QString::fromLatin1(key)).toString();
}

// A plan row as what installs: the release, where from, and who signed it
// (or the file's digest, for an unsigned one).
QString planKey(const QVariantMap& row)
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

QStringList planKeys(const QVariantList& plan)
{
    QStringList out;
    for (const QVariant& r : plan) out << planKey(r.toMap());
    out.sort();
    return out;
}

// What a summary() warns about: whether it asks, each package not trusted
// (and how), each publisher not trusted yet (and whose name it uses).
QString warnings(const QVariantMap& trust)
{
    QStringList packages, publishers;
    for (const QVariant& v : trust.value(QStringLiteral("packages")).toList()) {
        const QVariantMap p = v.toMap();
        packages << QStringList{text(p, "name"), text(p, "version"), text(p, "status"), text(p, "did")}
                        .join(QLatin1Char('\n'));
    }
    for (const QVariant& v : trust.value(QStringLiteral("publishers")).toList()) {
        const QVariantMap p = v.toMap();
        publishers << QStringList{text(p, "did"), text(p, "impersonates")}.join(QLatin1Char('\n'));
    }
    packages.sort();
    publishers.sort();
    return QStringList{trust.value(QStringLiteral("needsPrompt")).toBool() ? QStringLiteral("asks")
                                                                            : QStringLiteral("quiet"),
                       packages.join(QLatin1Char('\t')), publishers.join(QLatin1Char('\t'))}
        .join(QLatin1Char('|'));
}

} // namespace

namespace linkconsent {

QString differs(const Shown& shown, const QVariantList& changes, const QVariantMap& trust,
                const QVariantMap& approval)
{
    const QVariantList shownPlan = shown.value(QStringLiteral("plan")).toList();
    const QVariantMap shownTrust = shown.value(QStringLiteral("trust")).toMap();
    if (shownPlan.isEmpty() || shownTrust.isEmpty()) return QStringLiteral("not_shown");
    if (trust.value(QStringLiteral("blocked")).toBool()) return QStringLiteral("blocked");
    if (!trust.value(QStringLiteral("outsideDependencies")).toList().isEmpty()) return QStringLiteral("outside");
    for (const QVariant& c : changes) {
        const QString action = text(c.toMap(), "action");
        // A new package, or one already on disk as planned: nothing installed changes.
        if (action != QLatin1String("install") && action != QLatin1String("installed"))
            return QStringLiteral("action");
    }
    const QVariantList plan = approval.value(QStringLiteral("plan")).toList();
    if (plan.isEmpty() || planKeys(plan) != planKeys(shownPlan)) return QStringLiteral("plan");
    if (warnings(trust) != warnings(shownTrust)) return QStringLiteral("trust");
    return {};
}

} // namespace linkconsent

void LinkApprovals::grant(const QString& repositoryUrl, const QVariantMap& shownByApp, qint64 nowMs)
{
    if (repositoryUrl.isEmpty() || shownByApp.isEmpty()) return;
    m_grants.insert(repositoryUrl, {shownByApp, nowMs + kMaxHoldMs});
}

void LinkApprovals::revoke(const QString& repositoryUrl)
{
    m_grants.remove(repositoryUrl);
}

bool LinkApprovals::holds(const QString& app, const QString& repositoryUrl, qint64 nowMs) const
{
    const auto it = m_grants.constFind(repositoryUrl);
    return !app.isEmpty() && it != m_grants.constEnd() && it->until >= nowMs && it->shownByApp.contains(app);
}

linkconsent::Shown LinkApprovals::take(const QString& app, const QString& repositoryUrl, qint64 nowMs)
{
    if (!holds(app, repositoryUrl, nowMs)) return {};
    return m_grants[repositoryUrl].shownByApp.take(app).toMap();
}
