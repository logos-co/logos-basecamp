#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

// What the person told the chooser to remember (#612).
//
// A rule is { intent, requester | "*", provider, createdAt }. It routes a
// request without the chooser only while its provider is among the ones the
// chooser would have offered, which is "still installed and still declares the
// intent". A requester's own rule wins over an "any app" one.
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

    struct Rule {
        QString intent;
        QString requester;   // an app, or kAnyApp
        QString provider;
        QDateTime createdAt;
    };

    // An empty path keeps everything in memory.
    explicit IntentChoices(QString filePath = QString());

    // The provider a rule routes this request to, or "" for the chooser.
    QString providerFor(const QString& intent, const QString& requester,
                        const QStringList& offered) const;

    // Replaces the rule for the same intent and requester.
    void remember(const QString& intent, const QString& requester, const QString& provider);
    bool revoke(const QString& intent, const QString& requester);

    // Drops the rules whose provider no longer provides their intent. A new
    // provider of the intent never inherits them. Returns how many went.
    int prune(const std::function<bool(const QString& provider, const QString& intent)>& stillProvides);

    const QList<Rule>& rules() const { return m_rules; }

private:
    void load();
    void save() const;

    QString m_path;
    QList<Rule> m_rules;
};
