#pragma once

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
// when what would install now is exactly what was shown (G10). Anything else,
// however it came about (another index, a newer release, an upgrade of
// something installed, a key trusted or dropped meanwhile), shows the install
// dialog as always.
//
// Held by repository while App Manager installs the
// batch, dropped when it answers or the hand-off fails (revoke()), and good
// once per app. kMaxHoldMs is only a backstop for an answer that never comes,
// as long as a ConfirmationQueue ticket lives.
class LinkApprovals {
public:
    static constexpr qint64 kMaxHoldMs = 60 * 60 * 1000;

    // What the dialog showed for one app: {plan, trust}. `plan` is
    // logos::trust::approvedPlan()'s rows for it, `trust` logos::trust::summary().
    using Shown = QVariantMap;

    // The click's approval of `shownByApp` ({app: Shown}) from `repositoryUrl`,
    // at `nowMs`. It replaces an earlier one for that repository.
    void approve(const QString& repositoryUrl, const QVariantMap& shownByApp, qint64 nowMs);
    void revoke(const QString& repositoryUrl);
    // Whether `app` from `repositoryUrl` is approved, and that isn't used yet.
    bool holds(const QString& app, const QString& repositoryUrl, qint64 nowMs) const;
    // What was shown for `app`, its approval used up; {} if none.
    Shown take(const QString& app, const QString& repositoryUrl, qint64 nowMs);

    // Why the install that confirm_install planned must go to the install dialog,
    // or "" when it is what the link dialog showed:
    //   "not_shown"  nothing was shown for it
    //   "blocked"    the plan is blocked
    //   "outside"    it takes a package from another repository
    //   "action"     it would change something installed (upgrade, downgrade,
    //                reinstall), or a row could not be resolved
    //   "plan"       another set of packages, or another release, repository,
    //                signer or digest of one
    //   "trust"      a warning (who isn't trusted, and why) the dialog didn't show
    // `changes` are the plan's rows ({name, action, ...}), `trust` the install
    // dialog's summary() of it and `approval` its {plan: approvedPlan()}.
    static QString differs(const Shown& shown, const QVariantList& changes, const QVariantMap& trust,
                           const QVariantMap& approval);

private:
    struct Approval {
        QVariantMap shownByApp;
        qint64 until = 0;
    };
    QHash<QString, Approval> m_approvals;
};
