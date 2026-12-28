.pragma library
.import Basecamp.Installer as Installer

// The words for what LinkInstallFlow reports (G11): it answers with codes and
// data, and says nothing itself. The link dialog's, and its toasts'.

// How installs ended while the dialog was hidden (LinkInstallFlow::ended()'s
// outcome), for a toast: {title, message}.
function ended(outcome) {
    const o = outcome || {};
    const repo = o.repository || "";
    if (o.repositoryError)
        return {
            title: (o.enabled ? qsTr("Couldn't enable %1") : qsTr("Couldn't add %1")).arg(repo),
            message: qsTr("Nothing was installed.") + sentence(o.repositoryErrorDetail || (o.repositoryError === "timeout" ? qsTr("it took too long") : ""))
        };
    if (o.repositoryOnly)
        return {
            title: (o.enabled ? qsTr("%1 enabled") : qsTr("%1 added")).arg(repo),
            message: ""
        };
    const chosen = o.chosen || 0;
    let title;
    if (chosen === 1)
        title = (o.ok ? qsTr("Installed %1") : qsTr("Couldn't install %1")).arg(o.only || "");
    else
        title = o.ok ? qsTr("Installed %n apps from %1", "", chosen).arg(repo) : Installer.Stages.fill(qsTr("Installed %1 of %n apps from %2", "", chosen), o.installed || 0, repo);
    // Those that ended alike in one sentence, in the order they were chosen.
    const missing = o.ok ? [] : (o.notInstalled || []);
    const reasons = missing.map(m => m.reason).filter((r, i, all) => all.indexOf(r) === i);
    return {
        title: title,
        message: reasons.map(r => notInstalled(r).arg(missing.filter(m => m.reason === r).map(m => m.name).join(", "))).join(" ")
    };
}

// Why apps (%1) aren't there, in a toast. Applications has the reason only for
// an install that failed there.
function notInstalled(reason) {
    switch (reason) {
    case "error":
        return qsTr("Not installed: %1. Applications says why.");
    case "not_listed":
        return qsTr("The repository didn't list %1.");
    case "unavailable":
        return qsTr("Can't install on this system: %1.");
    case "handoff":
        return qsTr("Not installed: %1. Applications couldn't start installing.");
    case "unknown":
        return qsTr("Not installed: %1. Applications didn't say how it ended.");
    }
    return qsTr("Not installed: %1.");
}

// Why a link wasn't opened (LinkInstallFlow::refused()'s reason), for a toast.
function refusal(reason) {
    switch (reason) {
    case "address":
        return qsTr("Basecamp can't use the repository address in that link.");
    case "busy":
        return qsTr("Apps from another link are still installing. Open this link again when they're done.");
    }
    return qsTr("Basecamp couldn't open the link.");
}

// Its server answered, with something Basecamp won't read: it was reached.
function answeredButUnread(reason) {
    return ["http", "too_large", "redirect", "not_https"].indexOf(reason || "") >= 0;
}

// A problem screen's title, for the phase ("unreachable" or "invalid") and the
// flow's reason.
function problemTitle(phase, reason) {
    if (phase === "invalid")
        return reason === "includes" ? qsTr("Can't add this repository from a link") : qsTr("Not a repository");
    return answeredButUnread(reason) ? qsTr("Couldn't read the repository") : qsTr("Couldn't reach the repository");
}

// Why the repository couldn't be read.
function problem(phase, reason, detail, url) {
    let what = phase === "invalid" ? qsTr("%1 isn't a Basecamp repository.").arg(url) : (answeredButUnread(reason) ? qsTr("Basecamp couldn't read %1.") : qsTr("Basecamp couldn't reach %1.")).arg(url);
    let why = "";
    switch (reason) {
    case "timeout":
        why = qsTr("It took too long to answer.");
        break;
    case "too_large":
        why = qsTr("It's too large to open from a link.");
        break;
    case "http":
        why = detail ? qsTr("It answered with HTTP status %1.").arg(detail) : qsTr("It answered with an HTTP error.");
        break;
    case "redirect":
        why = qsTr("It redirects too often, or to an address that isn't secure (https).");
        break;
    case "network":
        why = qsTr("The connection failed.") + sentence(detail);
        break;
    case "not_https":
        why = qsTr("Basecamp reads repositories only over https.");
        break;
    case "not_repository":
        why = qsTr("It didn't answer with a repository description.");
        break;
    case "index_missing":
        why = qsTr("Its description names no list of packages.");
        break;
    case "index_address":
        why = qsTr("Its list of packages isn't at a secure (https) address Basecamp can use.");
        break;
    case "not_index":
        why = qsTr("Its list of packages isn't one Basecamp can read.");
        break;
    case "includes":
        what = qsTr("%1 includes other repositories, which a link can't add yet.").arg(url);
        why = qsTr("You can add it in Settings → Package Repositories.");
        break;
    }
    return [what, why, qsTr("Nothing was added or installed.")].filter(t => t !== "").join(" ");
}

// Why the repository wasn't added or enabled, from the flow's `progress`.
function repositoryError(progress) {
    const detail = progress.repositoryErrorDetail || "";
    if (detail === "" && progress.repositoryError === "timeout")
        return qsTr("It took too long.");
    return sentence(detail).trim();
}

// " <Reason>." from a reason that may or may not end in a stop.
function sentence(text) {
    const t = (text || "").trim();
    if (t === "")
        return "";
    return " " + t.charAt(0).toUpperCase() + t.slice(1) + (/[.!?]$/.test(t) ? "" : ".");
}

// Section titles: "App" or "Apps" by how many the part lists.
function appsTitle(n) {
    return n === 1 ? qsTr("App") : qsTr("Apps");
}

// ── An app on the list ─────────────────────────────────────────────────────

// Why Basecamp can't plan it, or who signed it, in Applications' words
// (Trust.js); "" when neither is known to anyone (installed, or not in the
// repository).
function appLine(app) {
    if (app.problem)
        return unplanned(app.problem);
    if (!app.trust)
        return "";
    return app.trust.pending ? qsTr("Checking who signed it…") : Installer.Trust.description(app.trust);
}

function unplanned(problem) {
    switch (problem) {
    case "too_large":
        return qsTr("Needs more packages than a link can install");
    case "too_much":
        // The repository's packages took all the checking one link gets, this
        // app's own or others' before it.
        return qsTr("Not checked: this repository takes too long to check");
    }
    return qsTr("Basecamp can't read what it needs");
}

function status(code) {
    switch (code) {
    case "installed":
        return Installer.Stages.stageWord(Installer.Types.InstallStage.Installed);
    case "no_build":
        return qsTr("No build for this system");
    case "not_found":
        return qsTr("Not in this repository");
    case "not_app":
        return qsTr("Not an app");
    case "blocked":
        return qsTr("Blocked");
    }
    return "";
}

// Every status that keeps an app from being installed from this link (not in
// the repository, not an app, no build for this system, blocked) reads as a
// problem; Installed does not.
function statusIsProblem(code) {
    return code === "not_found" || code === "not_app" || code === "no_build" || code === "blocked";
}

// ── An app that installs, or did ───────────────────────────────────────────

// Its pill, in Applications' words (App Manager's install badge), with the
// bytes while they move.
function itemState(item) {
    switch (item.state) {
    case "waiting":
        return Installer.Stages.stageWord(Installer.Types.InstallStage.Queued);
    case "installing":
        return Installer.Stages.progressWord({
            queued: false,
            transport: "http",
            received: item.received || 0,
            total: item.total || 0
        });
    case "installed":
        return Installer.Stages.stageWord(Installer.Types.InstallStage.Installed);
    case "failed":
        return Installer.Stages.stageWord(Installer.Types.InstallStage.Failed);
    }
    return qsTr("Skipped");
}

// The line under its name: what it is, or why it isn't there.
function itemLine(item) {
    switch (item.state) {
    case "skipped":
        return qsTr("Skipped: %1").arg(skipped(item.reason));
    case "failed":
        return failedLine(item);
    }
    return [item.version ? "v" + item.version : "", item.name].filter(s => s !== "").join(" · ");
}

// U7: a failed row's one line, a few plain words that fit at 390. No package
// id and no raw message (those are behind Details). Only a kind Basecamp knows
// gets its own words; anything else gets the generic line, not a guess (G8).
function failedLine(item) {
    switch (item.reason) {
    case "error":
        // The downloader's own message: "[<name>: ]download failed for ...".
        return /^(?:[A-Za-z0-9_.-]+:\s*)?download failed\b/i.test((item.error || "").trim()) ? qsTr("Download failed") : qsTr("Couldn't install");
    case "repository":
        return qsTr("Repository not added");
    case "not_enabled":
        return qsTr("Repository not enabled");
    case "not_listed":
        return qsTr("Repository didn't list it");
    case "unavailable":
        return qsTr("Can't install on this system");
    }
    return qsTr("Couldn't install");
}

// What Details shows: the longer reason, then the raw message as it came,
// unchanged.
function failedDetails(item) {
    const raw = (item.error || "").trim();
    let why = "";
    switch (item.reason) {
    case "repository":
        why = qsTr("The repository wasn't added.");
        break;
    case "not_enabled":
        why = qsTr("The repository wasn't enabled.");
        break;
    case "not_listed":
        why = qsTr("Basecamp waited, but the repository didn't list it.");
        break;
    case "unavailable":
        why = qsTr("It can't be installed on this system.");
        break;
    case "handoff":
        why = qsTr("Applications couldn't start the install.");
        break;
    case "unknown":
        why = qsTr("Applications didn't say how it ended.");
        break;
    }
    if (why === "" && raw === "")
        why = qsTr("No reason was given.");
    return [why, raw !== "" ? item.error : ""].filter(t => t !== "").join("\n");
}

function skipped(reason) {
    switch (reason) {
    case "cancelled":
        // By the person there, or App Manager stopped before it got to it.
        return qsTr("Applications didn't install it");
    case "installed":
        return qsTr("already installed");
    case "no_build":
        return qsTr("no build for this system");
    case "not_found":
        return qsTr("not in this repository");
    case "not_app":
        return qsTr("not an app");
    case "blocked":
        return qsTr("Basecamp's check blocked it");
    }
    return qsTr("not chosen");
}
