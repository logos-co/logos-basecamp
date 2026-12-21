#pragma once

#include "ShellChoice.h"

#include <QString>
#include <QVariantMap>

// Picks the shell a start loads (ShellChoice), and keeps a shell other than
// Legacy from stopping Basecamp. Legacy starts instead when that shell fails to
// load, or when it didn't start properly before: a marker,
// <user dir>/shell-starting, is left while it starts, and a start that finds it
// counts a strike (ShellChoice::strikesToFallBack). At the limit Legacy becomes
// the choice, <user dir>/shell.ini. Legacy has no marker: if it fails, the
// install is broken. No safe mode: every shell ships inside Basecamp, so the
// strikes are enough; BASECAMP_SHELL=legacy is the manual way back.
class ShellStart
{
public:
    struct Inputs {
        QString userDirectory;
        QString environment;  // BASECAMP_SHELL
        // None for an instance that may share its user directory
        // (LOGOS_NEW_INSTANCE=1), which would read the other one's.
        bool keepsMarker = true;
        // The tests' own.
        QList<ShellChoice::Shell> shipped = ShellChoice::shipped();
        QString defaultShell = ShellChoice::defaultShell();
    };

    explicit ShellStart(const Inputs& inputs);

    // The shell to load.
    QString shell() const { return m_shell; }
    // { id, reason: "unfinished" | "failed", error } when this start
    // set the chosen shell aside; empty otherwise.
    QVariantMap setAside() const { return m_setAside; }

    // shell() didn't load: Legacy instead. The choice stays.
    void failed(const QString& error);
    // It started, or Basecamp quits before it could tell. The marker stays
    // when Legacy couldn't be saved as the choice after a set-aside.
    void finish() const;

    // What the next start loads, unless it is asked for another or sets it aside.
    static QString chosen(const QString& userDirectory,
                          const QList<ShellChoice::Shell>& shipped = ShellChoice::shipped(),
                          const QString& defaultShell = ShellChoice::defaultShell());
    // For the next start. False for a shell this Basecamp doesn't ship, or
    // when it can't be saved. The strikes stay with the start they count.
    static bool choose(const QString& userDirectory, const QString& id,
                       const QList<ShellChoice::Shell>& shipped = ShellChoice::shipped());

private:
    void setAside(const QString& reason, const QString& error = {});

    QString m_userDirectory;
    QString m_marker;
    QString m_shell;
    QVariantMap m_setAside;
    bool m_keepsMarker = false;
};
