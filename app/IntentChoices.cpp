#include "IntentChoices.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

IntentChoices::IntentChoices(QString filePath)
    : m_path(std::move(filePath))
{
    load();
}

IntentChoices::Parties IntentChoices::whoTheyAre(const QStringList& names, const IdentityOf& identityOf)
{
    Parties parties;
    for (const QString& name : names) parties.insert(name, identityOf(name));
    return parties;
}

IntentChoices::IdentityOf IntentChoices::stillWhoTheyWere(const Parties& then, const IdentityOf& now)
{
    return [then, now](const QString& name) -> QString {
        const QString was = then.value(name);
        return !was.isEmpty() && now(name) == was ? was : QString();
    };
}

QString IntentChoices::providerFor(const QString& intent, const QString& requester,
                                   const QStringList& offered, const IdentityOf& identityOf) const
{
    // The requester's own rule first, then "any app"; each only while its
    // provider is one the chooser would offer, and both sides are still who
    // they were when it was made.
    const auto same = [&](const QString& name, const QString& id) {
        return !id.isEmpty() && identityOf(name) == id;
    };
    for (const QString& who : {requester, kAnyApp}) {
        for (const Rule& rule : m_rules) {
            if (rule.intent != intent || rule.requester != who) continue;
            if (!offered.contains(rule.provider) || !same(rule.provider, rule.providerId)) continue;
            if (who != kAnyApp && !same(requester, rule.requesterId)) continue;
            return rule.provider;
        }
    }
    return QString();
}

bool IntentChoices::remember(const QString& intent, const QString& requester, const QString& provider,
                             const IdentityOf& identityOf)
{
    if (intent.isEmpty() || requester.isEmpty() || provider.isEmpty()) return false;
    // The person's latest answer replaces the one before, kept or not: one
    // change either way, saved and told once.
    const bool replaced = drop(intent, requester);
    const QString requesterId = requester == kAnyApp ? QString() : identityOf(requester);
    const QString providerId = identityOf(provider);
    const bool kept = !providerId.isEmpty() && (requester == kAnyApp || !requesterId.isEmpty());
    if (kept) {
        m_rules.prepend({intent, requester, requesterId, provider, providerId,
                         QDateTime::currentDateTimeUtc()});
    }
    if (kept || replaced) changed();
    return kept;
}

bool IntentChoices::drop(const QString& intent, const QString& requester)
{
    return m_rules.removeIf([&](const Rule& rule) {
        return rule.intent == intent && rule.requester == requester;
    }) > 0;
}

bool IntentChoices::revoke(const QString& intent, const QString& requester)
{
    if (!drop(intent, requester)) return false;
    changed();
    return true;
}

bool IntentChoices::revokeAll()
{
    if (m_rules.isEmpty()) return false;
    m_rules.clear();
    changed();
    return true;
}

bool IntentChoices::forget(const QString& app)
{
    if (app.isEmpty()) return false;
    const qsizetype before = m_rules.size();
    m_rules.removeIf([&](const Rule& rule) { return rule.requester == app || rule.provider == app; });
    if (m_rules.size() == before) return false;
    changed();
    return true;
}

bool IntentChoices::dropUndeclared(const DeclaredBy& declaredBy)
{
    const qsizetype before = m_rules.size();
    m_rules.removeIf([&](const Rule& rule) {
        const std::optional<QStringList> declared = declaredBy(rule.provider);
        return declared && !declared->contains(rule.intent);
    });
    if (m_rules.size() == before) return false;
    changed();
    return true;
}

void IntentChoices::load()
{
    if (m_path.isEmpty()) return;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();

    for (const QJsonValue& v : root.value(QStringLiteral("rules")).toArray()) {
        const QJsonObject o = v.toObject();
        Rule rule{o.value(QStringLiteral("intent")).toString(),
                  o.value(QStringLiteral("requester")).toString(),
                  o.value(QStringLiteral("requesterId")).toString(),
                  o.value(QStringLiteral("provider")).toString(),
                  o.value(QStringLiteral("providerId")).toString(),
                  QDateTime::fromString(o.value(QStringLiteral("createdAt")).toString(), Qt::ISODate)};
        // A hand-edited file never yields a rule that matches everything, or
        // one held to nobody, which any package taking the name would get.
        if (rule.intent.isEmpty() || rule.requester.isEmpty() || rule.provider.isEmpty()
            || rule.providerId.isEmpty() || (rule.requester != kAnyApp && rule.requesterId.isEmpty()))
            continue;
        m_rules.append(rule);
    }
    m_saved = m_rules;
}

int IntentChoices::comingBack() const
{
    return int(std::count_if(m_saved.cbegin(), m_saved.cend(), [this](const Rule& saved) {
        return std::none_of(m_rules.cbegin(), m_rules.cend(), [&saved](const Rule& rule) {
            return rule.intent == saved.intent && rule.requester == saved.requester;
        });
    }));
}

void IntentChoices::changed()
{
    if (save()) m_saved = m_rules;
    if (m_onChanged) m_onChanged();
}

bool IntentChoices::save() const
{
    if (m_path.isEmpty()) return true;
    QJsonArray rules;
    for (const Rule& rule : m_rules) {
        rules.append(QJsonObject{{QStringLiteral("intent"), rule.intent},
                                 {QStringLiteral("requester"), rule.requester},
                                 {QStringLiteral("requesterId"), rule.requesterId},
                                 {QStringLiteral("provider"), rule.provider},
                                 {QStringLiteral("providerId"), rule.providerId},
                                 {QStringLiteral("createdAt"), rule.createdAt.toString(Qt::ISODate)}});
    }
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(QJsonObject{{QStringLiteral("rules"), rules}})
                          .toJson(QJsonDocument::Compact)) < 0
        || !file.commit()) {
        qWarning() << "IntentChoices: failed to write" << m_path;
        return false;
    }
    return true;
}
