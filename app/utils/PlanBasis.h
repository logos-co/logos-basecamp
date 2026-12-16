#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

// What an approved plan was made over, so it is not carried out on anything
// else: the release of every package it plans (or "" for none installed),
// and what depended on each installed one it replaces. Header-only, so it is
// under test.
namespace logos::planbasis {

struct Basis {
    QHash<QString, QString> releases;
    // What the plan brings of each signed package besides the one asked for:
    // its release and signer, as `plannedNow` reads a package on disk.
    QHash<QString, QString> planned;
    QHash<QString, QStringList> dependents;
};

// What a plan's rows (an approved plan: name, version, rootHash, signer)
// bring of each signed package besides `asked`, the one asked for, as
// Basis::planned holds it. The package asked for is left out, as an upgrade
// closes what runs on it whatever is on disk.
inline QHash<QString, QString> plannedOf(const QString& asked, const QVariantList& plan)
{
    QHash<QString, QString> planned;
    for (const QVariant& v : plan) {
        const QVariantMap row = v.toMap();
        const QString name = row.value(QStringLiteral("name")).toString();
        const QString rootHash = row.value(QStringLiteral("rootHash")).toString();
        const QString signer = row.value(QStringLiteral("signer")).toString();
        if (name.isEmpty() || name == asked || rootHash.isEmpty() || signer.isEmpty()) continue;
        planned.insert(name, row.value(QStringLiteral("version")).toString() + QLatin1Char('\x01') + rootHash
                                 + QLatin1Char('\x01') + signer);
    }
    return planned;
}

// The first package of `basis` that is not as it was: another release, or
// something that depends on it now and didn't then, which the person was not
// told the plan closes or may break. "" when nothing changed. A package now
// at the release the plan brings, by the signer it names, counts as it was,
// as when two apps queued behind an install both need it and the first
// brings it: the plan has one less to fetch and replaces nothing there.
inline QString changed(const Basis& basis,
                       const std::function<QString(const QString&)>& releaseNow,
                       const std::function<QStringList(const QString&)>& dependentsNow,
                       const std::function<QString(const QString&)>& plannedNow = {})
{
    const auto asPlanned = [&basis, &plannedNow](const QString& name) {
        const QString planned = basis.planned.value(name);
        return !planned.isEmpty() && plannedNow && plannedNow(name) == planned;
    };
    for (auto it = basis.releases.cbegin(); it != basis.releases.cend(); ++it) {
        if (releaseNow(it.key()) != it.value() && !asPlanned(it.key())) return it.key();
    }
    for (auto it = basis.dependents.cbegin(); it != basis.dependents.cend(); ++it) {
        if (asPlanned(it.key())) continue;
        for (const QString& dependent : dependentsNow(it.key())) {
            if (!it.value().contains(dependent)) return it.key();
        }
    }
    return {};
}

}  // namespace logos::planbasis
