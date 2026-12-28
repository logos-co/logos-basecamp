#pragma once

#include "LinkPlan.h"

#include "ResolverRequest.h"

#include <QHash>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// ── What a link dialog's click approves ─────────────────────────────────────
//
// The person's click in the link dialog (LinkInstallFlow) approves what that
// dialog showed for each app, as Basecamp's own check judged it
// (PackageCoordinator::judgeLinkApps): the packages that would install, each
// at one release (name, version, rootHash, repository, signer or digest), and
// the install dialog's warnings for them. App Manager then asks Basecamp about
// each app as usual (confirm_install), and the install dialog is skipped only
// when what would install now is within what was shown (G10): every package at
// the release shown, and none missing but those on disk at the release shown
// (another app of the batch brought it). Anything else, however it came about
// (another index, a newer release, an upgrade of something installed, a key
// trusted or dropped meanwhile), shows the install dialog as always.
//
// Held by repository while App Manager installs the batch, dropped when it
// answers or the hand-off fails (revoke()), and good once per app. kMaxHoldMs
// is only a backstop for an answer that never comes, as long as a
// ConfirmationQueue ticket lives.
class LinkApprovals {
public:
    static constexpr qint64 kMaxHoldMs = 60 * 60 * 1000;

    // What the dialog showed for one app: {plan, trust}. `plan` is
    // logos::trust::approvedPlan()'s rows for it, `trust`
    // logos::trust::summary().
    using Shown = QVariantMap;

    // What installing it would do now, planned over Basecamp's own catalogue.
    struct Now {
        linkplan::Plan plan;
        QVariantMap trust;       // logos::trust::summary() of it
        QVariantList approved;   // logos::trust::approvedPlan() of it
    };

    // The click's approval of `shownByApp` ({app: Shown}) from
    // `repositoryUrl`, at `nowMs`. It replaces an earlier one for that
    // repository.
    void approve(const QString& repositoryUrl, const QVariantMap& shownByApp, qint64 nowMs);
    void revoke(const QString& repositoryUrl);
    // Whether `app` from `repositoryUrl` is approved, and that isn't used yet.
    bool holds(const QString& app, const QString& repositoryUrl, qint64 nowMs) const;
    // What was shown for `app`, its approval used up; {} if none. `click` is
    // the approve() it comes from, for stands().
    struct Taken {
        Shown shown;
        quint64 click = 0;
    };
    Taken take(const QString& app, const QString& repositoryUrl, qint64 nowMs);
    // Whether that very click still approves: its batch wasn't answered, no
    // later click for that repository took its place, and kMaxHoldMs isn't
    // over. Checking what was taken takes time; asked again before it installs.
    bool stands(const QString& repositoryUrl, quint64 click, qint64 nowMs) const;

    // Why the click doesn't cover `now`, or "" when it does:
    //   "not_shown"  nothing was shown for it
    //   "unplanned"  the repository doesn't list it, or it can't be planned
    //   "outside"    it needs a package the repository doesn't have
    //   "change"     it would replace something installed: a package it needs,
    //                or the app itself, on disk since the dialog offered it
    //   "blocked"    a package in it may not install
    //   "plan"       a package, or another release, repository, signer or
    //                digest of one, that wasn't shown; or one that was shown,
    //                isn't coming, and isn't on disk as shown
    //   "trust"      a warning (who isn't trusted, and why) that wasn't shown
    static QString notCovered(const Shown& shown, const Now& now, const linkplan::Planner::Installed& installed);
    // Whether App Manager asks for something else than `plan`: another version
    // of the app or of a package, or an optional one. Its details page may
    // hold picks for the app, and those were never in the dialog.
    static bool asksForMore(const linkplan::Plan& plan, const logos::InstallChoices& asked);

private:
    struct Approval {
        QVariantMap shownByApp;
        qint64 until = 0;
        quint64 click = 0;
    };
    QHash<QString, Approval> m_approvals;
    quint64 m_clicks = 0;
};
