#pragma once

#include <QList>
#include <QString>

#include <optional>

// Which shell Basecamp starts with: the frame around the apps (Legacy's
// sidebar and docks today). The host reads it when it loads the shell
// (ShellStart, app/window.cpp), and Settings lists the shells and saves the
// choice (SettingsService). From Alisher's prototype, xAlisher/logos-basecamp
// exp-0.4.2/shell, docs/custom-shell/PR-1-shell-choice.md.
namespace ShellChoice {

struct Shell {
    QString id;      // what BASECAMP_SHELL and the saved choice name
    QString name;    // what Settings calls it
    QString plugin;  // under the bundle's plugins/, without its extension
};

inline QString legacy() { return QStringLiteral("legacy"); }

// The shells this Basecamp ships, Legacy first. Only these load, and only from
// the bundle: neither BASECAMP_SHELL nor a saved choice can name a library.
// Basecampium, the tabbed shell (shells/basecampium/), starts with
// BASECAMP_SHELL=basecampium.
inline QList<Shell> shipped()
{
    return {
        { legacy(), QStringLiteral("Basecamp Legacy"), QStringLiteral("main_ui/main_ui") },
        { QStringLiteral("basecampium"), QStringLiteral("Basecampium"),
          QStringLiteral("basecampium/basecampium") },
    };
}

inline std::optional<Shell> find(const QString& id, const QList<Shell>& shells = shipped())
{
    for (const Shell& shell : shells)
        if (shell.id == id) return shell;
    return std::nullopt;
}

// A fresh profile's shell. Legacy until Basecampium is the default (S4.6).
inline QString defaultShell() { return legacy(); }

struct Start {
    QString id;
    bool chosen = false;  // by BASECAMP_SHELL or Settings, not the default
};

// BASECAMP_SHELL when set, else the saved choice, else the default. A shell
// this Basecamp doesn't ship (a typo, a path, one from another build) starts
// Legacy. The tests give their own shells and default.
inline Start startShell(const QString& environment, const QString& saved,
                        const QList<Shell>& shells = shipped(),
                        const QString& fallback = defaultShell())
{
    const bool chosen = !environment.isEmpty() || !saved.isEmpty();
    const QString wanted = !environment.isEmpty() ? environment
                         : !saved.isEmpty()       ? saved
                                                  : fallback;
    return { find(wanted, shells) ? wanted : legacy(), chosen };
}

// A start that left its marker behind (the shell crashed, or Basecamp was
// killed while it started) is a strike. A shell someone chose goes back to
// Legacy at the first; the default, which nobody chose, at the second in a
// row, so one killed start doesn't move a fresh profile off it for good.
inline int strikesToFallBack(bool chosen) { return chosen ? 1 : 2; }

} // namespace ShellChoice
