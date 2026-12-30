#pragma once

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

// What the person told the chooser to remember (#612).
//
// A rule is { intent, requester | "*", provider, createdAt }, and who the
// requester and the provider were when it was made: their publisher, or for
// an unsigned package its exact build (logos::trust::installedIdentity()). It
// routes a request without the chooser only while its provider is among the
// ones the chooser would have offered ("installed and declares the intent"),
// and only while both still are who they were: an update from the same
// publisher keeps it, another package under either name doesn't get it. A
// requester's own rule wins over an "any app" one.
//
// Rules go when the person uninstalls an app (not the uninstall half of an
// update), on either side, so installing it again asks again; and on a
// rescan, when the provider is installed but no longer declares the intent.
// A provider that is just missing keeps them: an update uninstalls, then
// installs, and the rule has to be there after. Settings lists and revokes
// them.
//
// The shell's alone: no app reads the rules, and a request answers exactly as
// it would through the chooser, so this adds no way to learn what is
// installed. Kept in the profile (--user-dir), so it resets with it.
//
// Dependency-free like RecentlyClosedStore, so the matching rules are unit
// tested without a shell.
class IntentChoices {
public:
    static inline const QString kAnyApp = QStringLiteral("*");

    // Who the app or module `name` is now, or "" when that can't be told.
    using IdentityOf = std::function<QString(const QString& name)>;
    // Who each of some apps was at one moment: when the chooser came up.
    using Parties = QHash<QString, QString>;
    static Parties whoTheyAre(const QStringList& names, const IdentityOf& identityOf);
    // `now`, for an app still who it was in `then`; "" for one that changed
    // since, or that couldn't be told then. What the person answered is the
    // apps the chooser showed them, so only those are remembered.
    static IdentityOf stillWhoTheyWere(const Parties& then, const IdentityOf& now);

    struct Rule {
        QString intent;
        QString requester;     // an app, or kAnyApp
        QString requesterId;   // who it was; "" for kAnyApp
        QString provider;
        QString providerId;
        QDateTime createdAt;
    };

    // An empty path keeps everything in memory.
    explicit IntentChoices(QString filePath = QString());

    // The provider a rule routes this request to, or "" for the chooser.
    QString providerFor(const QString& intent, const QString& requester,
                        const QStringList& offered, const IdentityOf& identityOf) const;

    // Replaces the rule for the same intent and requester. Keeps nothing, and
    // says so, when either side can't be told apart from another package
    // under its name.
    bool remember(const QString& intent, const QString& requester, const QString& provider,
                  const IdentityOf& identityOf);
    bool revoke(const QString& intent, const QString& requester);
    // Settings' "Revoke all": every request asks again. With nothing left but
    // what the file still holds, it saves that.
    bool revokeAll();

    // The person uninstalled `app` (not the uninstall half of an update):
    // every rule naming it, as requester or as provider, goes. Installed
    // again, it is asked about again.
    bool forget(const QString& app);

    // What a provider declares now, or nullopt when it isn't installed or its
    // declaration can't be read.
    using DeclaredBy = std::function<std::optional<QStringList>(const QString& provider)>;
    // After a rescan: a rule goes when its provider is installed but no longer
    // declares the intent. One whose provider is missing stays: an update
    // uninstalls, then installs, and a folder can be moved back.
    bool dropUndeclared(const DeclaredBy& declaredBy);

    const QList<Rule>& rules() const { return m_rules; }

    // How many choices a restart changes, because the file as last read or
    // written differs from the rules: one taken out comes back, a new one is
    // gone, a replaced one is the old one again. 0 once a save works.
    int unsaved() const;

    // Called after the rules changed, whatever changed them: Settings lists
    // them as they are.
    void setOnChanged(std::function<void()> onChanged) { m_onChanged = std::move(onChanged); }

private:
    void load();
    // Takes the rule out without saving; whether there was one.
    bool drop(const QString& intent, const QString& requester);
    // Whether the file took it; an empty path keeps nothing to fail.
    bool save() const;
    // Saves, then says so.
    void changed();

    QString m_path;
    QList<Rule> m_rules;
    // What the file holds: m_rules at the last load or save that worked.
    QList<Rule> m_saved;
    std::function<void()> m_onChanged;
};
