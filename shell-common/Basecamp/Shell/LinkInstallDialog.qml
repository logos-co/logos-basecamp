pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Logos.Controls
import Logos.Icons
import Logos.Theme
import Basecamp.Common
import Basecamp.Installer

// "Install these apps from this repository?", for a `basecamp://` link
// (#626).
//
// Two layers. On top: what you get, who signed it, what blocks, what the click
// does. Behind a row's ›: the same sections as the app's Details panel in
// Applications (the full address with a copy button, the description, the
// required packages split by what installs and what you have, the systems it
// runs on, the size). The drill slides in inside the dialog, and the ticks
// stay where they were.
//
// It says what the install dialog says (ConfirmationDialog, "installGate"):
// the repository, who signed each package, the version, and what changes, in
// the same words, warning boxes and pills. Only the number of clicks differs.
//
// After the click the dialog stays: each app's progress, then each app as a
// card (Open for those installed, the reason for the rest). Hide lets the
// installs go on in Applications, and a toast says how they ended.
//
// DATA IN, SIGNALS OUT (G4). `linkState` and `progress` are LinkInstallFlow's
// (backend.linkInstall); the dialog opens while the phase is anything but
// "idle" and closes when it goes back. It decides nothing: the button sends the ticked names, and the backend
// checks them again against what it offered.
//
// EVERY STRING HERE IS EITHER BASECAMP'S OR LABELLED AS THE REPOSITORY'S (G1).
// The trust words are Basecamp's own check (Trust.js, as Applications says
// them), not anything the link or the repository claims, and each app has its
// own: Basecamp checks packages, not repositories. Until the check answers,
// nothing can be clicked that installs (G2).
IntentDialog {
    id: root

    // ── Data in ────────────────────────────────────────────────────────────
    property var linkState: ({
            phase: "idle"
        })
    // How the installs go, apart from the rest: it changes with every
    // download's bytes, and the app rows needn't be built again for that.
    property var progress: ({})
    readonly property string phase: (linkState && linkState.phase) || "idle"
    // For tests: the names the button would send.
    readonly property var checkedNames: d.checkedNames

    // ── Signals out ────────────────────────────────────────────────────────
    // The ticked names; [] adds (or enables) the repository alone.
    signal confirmed(var names)
    // Cancel before the click, Hide while installing, Done after.
    signal dismissed
    signal retryRequested
    signal openRequested(string name)
    signal applicationsRequested

    // The words for what the backend reports outside the dialog, so they
    // live with the rest (G11). `outcome` is LinkInstallFlow::ended()'s: {ok,
    // repository, enabled, repositoryOnly, repositoryError,
    // repositoryErrorDetail, chosen, installed, notInstalled, only}. Returns
    // {title, message}.
    function endedWords(outcome) {
        const o = outcome || {};
        const repo = o.repository || "";
        if (o.repositoryError)
            return {
                title: (o.enabled ? qsTr("Couldn't enable %1") : qsTr("Couldn't add %1")).arg(repo),
                message: qsTr("Nothing was installed.") + d.sentence(o.repositoryErrorDetail || (o.repositoryError === "timeout" ? qsTr("it took too long") : ""))
            };
        if (o.repositoryOnly)
            return {
                title: (o.enabled ? qsTr("%1 enabled") : qsTr("%1 added")).arg(repo),
                message: ""
            };
        const chosen = o.chosen || 0;
        const installed = o.installed || 0;
        let title;
        if (chosen === 1)
            title = o.ok ? qsTr("Installed %1").arg(o.only || "") : qsTr("Couldn't install %1").arg(o.only || "");
        else
            title = o.ok ? qsTr("Installed %n apps from %1", "", chosen).arg(repo) : d.fill(qsTr("Installed %1 of %n apps from %2", "", chosen), [installed, repo]);
        const missing = o.notInstalled || [];
        return {
            title: title,
            message: o.ok || missing.length === 0 ? "" : qsTr("Not installed: %1. Applications says why.").arg(missing.join(", "))
        };
    }

    // Why a link wasn't opened (LinkInstallFlow::refused()'s reason), for a
    // toast.
    function refusalWords(reason) {
        switch (reason) {
        case "address":
            return qsTr("Basecamp can't use the repository address in that link.");
        case "busy":
            return qsTr("Apps from another link are still installing. Open this link again when they're done.");
        }
        return qsTr("Basecamp couldn't open the link.");
    }

    objectName: "linkInstallDialog"
    title: d.titleText()
    // Wide enough for three footer buttons side by side.
    preferredWidth: 560

    // ── Footer ─────────────────────────────────────────────────────────────
    // One row of buttons whose set follows the state; the main one last.
    rightActions: [
        LogosButton {
            objectName: "linkInstallCancel"
            // On a problem screen there is nothing left to cancel.
            text: root.phase === "unreachable" || root.phase === "invalid" ? qsTr("Close") : qsTr("Cancel")
            visible: root.phase === "loading" || root.phase === "unreachable" || root.phase === "invalid" || (root.phase === "ready" && !d.allInstalled)
            onClicked: root.close()
        },
        LogosButton {
            objectName: "linkInstallRetry"
            text: qsTr("Try again")
            // Only where another try may go better.
            visible: root.phase === "unreachable" && root.linkState.canRetry === true
            onClicked: root.retryRequested()
        },
        LogosButton {
            objectName: "linkInstallOpenApplications"
            text: qsTr("Open Applications")
            visible: (root.phase === "results" && !!d.progress.repositoryOnly && !d.progress.repositoryError) || (d.allInstalled && root.phase === "ready" && d.installedApps.length > 1)
            onClicked: root.applicationsRequested()
        },
        LogosButton {
            objectName: "linkInstallOpenApp"
            readonly property var app: d.installedApps.length > 0 ? d.installedApps[0] : ({})
            text: qsTr("Open %1").arg(app.displayName || app.name || "")
            visible: root.phase === "ready" && d.allInstalled && d.installedApps.length === 1
            onClicked: root.openRequested(app.name)
        },
        LogosButton {
            objectName: "linkInstallRepositoryOnly"
            text: d.allInstalled ? qsTr("Add repository") : qsTr("Add repository only")
            visible: root.phase === "ready" && !d.added && (d.count > 0 || d.allInstalled)
            enabled: !d.judging
            onClicked: root.confirmed([])
        },
        LogosButton {
            objectName: "linkInstallHide"
            text: qsTr("Hide")
            visible: root.phase === "working"
            onClicked: d.finish()
        },
        LogosButton {
            objectName: "linkInstallDone"
            text: qsTr("Done")
            variant: d.openOnResults ? LogosButton.Variant.Secondary : LogosButton.Variant.Primary
            visible: root.phase === "results" || (root.phase === "ready" && d.allInstalled)
            onClicked: d.finish()
        },
        LogosButton {
            objectName: "linkInstallResultOpen"
            text: qsTr("Open %1").arg(d.openOnResults ? (d.items[0].displayName || d.items[0].name) : "")
            variant: LogosButton.Variant.Primary
            visible: d.openOnResults
            onClicked: root.openRequested(d.items[0].name)
        },
        LogosButton {
            objectName: "linkInstallConfirm"
            text: d.primaryText
            variant: LogosButton.Variant.Primary
            visible: root.phase === "ready" && !d.allInstalled
            enabled: d.canConfirm
            onClicked: root.confirmed(d.checkedNames)
        }
    ]

    // ── Body: the list, and the drills that slide over it ──────────────────
    body: LogosStackView {
        id: stack

        objectName: "linkInstallStack"
        implicitHeight: currentItem ? currentItem.implicitHeight : 0
        clip: true
        initialItem: mainPage
    }

    onPhaseChanged: {
        if (root.phase === "idle") {
            d.answered = true;
            root.close();
            return;
        }
        if (root.phase === "ready")
            d.resetChecks();
        if (root.phase !== "ready")
            d.backToList();
        if (!root.visible && !d.hidden) {
            d.answered = false;
            root.open();
        }
    }

    // The backend's `hidden`, for Open on an app that installed while others
    // still install: the dialog goes, as on Hide, and the installs go on.
    readonly property bool hiddenByBackend: d.hidden
    onHiddenByBackendChanged: {
        if (!root.hiddenByBackend || !root.visible)
            return;
        d.answered = true;
        root.close();
    }

    // Escape, or any dismissal the dialog didn't make: the person's answer.
    onClosed: {
        if (!d.answered)
            root.dismissed();
        d.answered = false;
        d.backToList();
    }

    QtObject {
        id: d

        // Fills %1, %2… in one pass: a repository name that reads "%2"
        // stays as it is.
        function fill(template, values) {
            return template.replace(/%([1-9])/g, (match, n) => n <= values.length ? values[n - 1] : match);
        }

        readonly property var repository: (root.linkState && root.linkState.repository) || ({})
        readonly property var apps: (root.linkState && root.linkState.apps) || []
        readonly property var progress: root.progress || ({})
        readonly property var items: d.progress.items || []
        readonly property bool hidden: !!d.progress.hidden
        readonly property bool added: !!d.repository.added
        readonly property bool enabled: !!d.repository.enabled
        readonly property string repoName: d.repository.displayName || d.repository.host || ""
        readonly property int maxApps: 20
        // Four and a half rows show; a cut row says the list goes on.
        readonly property int rowHeight: Theme.controls.listRow.subtitleHeight

        // name -> ticked, seeded from the backend's `checked` at each ready.
        property var checks: ({})
        property bool answered: false
        // What the drill shows: "" (the list), "source", or an app's name.
        property string drill: ""

        readonly property var checkedNames: {
            const out = [];
            for (let i = 0; i < d.apps.length; ++i) {
                const a = d.apps[i];
                if (a.status === "available" && d.checks[a.name] === true)
                    out.push(a.name);
            }
            return out;
        }
        readonly property int count: d.checkedNames.length

        readonly property var installedApps: d.apps.filter(a => a.status === "installed")
        readonly property var checkedApps: d.apps.filter(a => a.status === "available" && d.checks[a.name] === true)
        // Basecamp's check hasn't answered for something ticked: nothing that
        // installs can be clicked (G2). Rows are judged a few at a time, so
        // one not ticked may still be waiting; it holds nothing up.
        readonly property bool judging: d.checkedApps.some(a => !a.trust || a.trust.pending === true)
        // The install dialog's "Dependency changes", for everything ticked:
        // each app, then each package it brings that installs, once.
        readonly property var changes: {
            const seen = {};
            const out = [];
            const add = function (row) {
                if (seen[row.name])
                    return;
                seen[row.name] = true;
                out.push(row);
            };
            for (let i = 0; i < d.checkedApps.length; ++i) {
                const a = d.checkedApps[i];
                add({
                    name: a.name,
                    version: a.version,
                    action: "install",
                    trust: a.trust && !a.trust.pending ? a.trust : undefined
                });
                (a.packages || []).filter(d.downloads).forEach(add);
            }
            return out;
        }

        // What installs with an app: a new package, or one in place of the
        // installed.
        function downloads(pkg) {
            return pkg.state === "install" || pkg.state === "change";
        }

        // Which ticked app needs what in `state`: [{app, names}].
        function neededIn(state) {
            return d.checkedApps.map(a => ({
                        app: a.displayName || a.name,
                        names: (a.packages || []).filter(p => p.state === state).map(p => p.name)
                    })).filter(n => n.names.length > 0);
        }

        // A line per app, then what Basecamp does about it: one app's fit on
        // one line.
        function neededWords(needed, one, many, then) {
            const lines = needed.map(n => Stages.fill(n.names.length === 1 ? one : many, n.app, n.names.join(", ")));
            return lines.concat(then).join(lines.length === 1 ? " " : "\n");
        }
        // Not provided by this repository, and what they would replace.
        readonly property var outside: d.neededIn("outside")
        readonly property var replaces: d.neededIn("change")

        // The install dialog's warning (InstallTrustNotice) for everything
        // ticked, from each app's `notice`. A link never offers to trust.
        readonly property var notice: d.noticeOfTicked()

        function noticeOfTicked() {
            if (d.count === 0)
                return {};
            if (d.judging)
                return {
                    pending: true
                };
            let needsPrompt = false;
            let blocked = false;
            const packages = [];
            const publishers = [];
            for (let i = 0; i < d.checkedApps.length; ++i) {
                const n = d.checkedApps[i].notice || {};
                needsPrompt = needsPrompt || n.needsPrompt === true;
                blocked = blocked || n.blocked === true;
                const pkgs = n.packages || [];
                for (let j = 0; j < pkgs.length; ++j)
                    if (!packages.some(p => p.name === pkgs[j].name))
                        packages.push(pkgs[j]);
                const pubs = n.publishers || [];
                for (let j = 0; j < pubs.length; ++j) {
                    const at = publishers.findIndex(p => p.did === pubs[j].did);
                    if (at < 0) {
                        publishers.push(Object.assign({}, pubs[j]));
                        continue;
                    }
                    const merged = Object.assign({}, publishers[at]);
                    merged.packages = (merged.packages || []).concat((pubs[j].packages || []).filter(x => (merged.packages || []).indexOf(x) < 0));
                    publishers[at] = merged;
                }
            }
            return {
                needsPrompt: needsPrompt,
                blocked: blocked,
                packages: packages,
                publishers: publishers
            };
        }
        // The install dialog's button says "anyway" over its warning.
        readonly property string anyway: d.notice.needsPrompt === true ? qsTr(" anyway") : ""
        readonly property bool allInstalled: d.apps.length > 0 && d.installedApps.length === d.apps.length
        // One app asked for, and the results show it installed: the main
        // button opens it. Anything else (failed, refused, several apps)
        // keeps Done as the main one (G2).
        readonly property bool openOnResults: root.phase === "results" && !d.progress.repositoryOnly && d.items.length === 1 && d.items[0].state === "installed"

        // What the ticked apps download: each app, and each package that
        // installs with one, once.
        readonly property var download: {
            const seen = {};
            let packages = 0;
            let size = 0;
            for (let i = 0; i < d.apps.length; ++i) {
                const a = d.apps[i];
                if (a.status !== "available" || d.checks[a.name] !== true)
                    continue;
                size += a.size || 0;
                const pkgs = a.packages || [];
                for (let j = 0; j < pkgs.length; ++j) {
                    const p = pkgs[j];
                    if (!d.downloads(p) || seen[p.name])
                        continue;
                    seen[p.name] = true;
                    ++packages;
                    size += p.size || 0;
                }
            }
            return {
                packages: packages,
                size: size
            };
        }

        readonly property string summary: {
            const parts = [];
            if (!d.added)
                parts.push(qsTr("adds 1 repository"));
            else if (!d.enabled)
                parts.push(qsTr("enables 1 repository"));
            if (d.count > 0) {
                const apps = d.count === 1 ? qsTr("1 app") : qsTr("%n apps", "", d.count);
                const n = d.download.packages;
                const packages = d.count === 1 ? (n === 1 ? qsTr("1 package it needs") : qsTr("%n packages it needs", "", n)) : (n === 1 ? qsTr("1 package they need") : qsTr("%n packages they need", "", n));
                parts.push(n > 0 ? Stages.fill(qsTr("installs %1 and %2"), apps, packages) : qsTr("installs %1").arg(apps));
                if (d.download.size > 0)
                    parts.push(Downloads.bytes(d.download.size));
            }
            const s = parts.join(" · ");
            return s.length > 0 ? s.charAt(0).toUpperCase() + s.slice(1) : "";
        }

        readonly property bool canConfirm: root.phase === "ready" && !d.judging && d.count <= d.maxApps && (d.count > 0 || !d.added || !d.enabled)

        readonly property string primaryText: {
            if (!d.added)
                return d.count > 0 ? Stages.fill(qsTr("Add and install%1 (%2)"), d.anyway, d.count) : qsTr("Add repository");
            if (!d.enabled)
                return d.count > 0 ? Stages.fill(qsTr("Enable and install%1 (%2)"), d.anyway, d.count) : qsTr("Enable repository");
            return d.count > 0 ? Stages.fill(qsTr("Install%1 (%2)"), d.anyway, d.count) : Stages.actionWord(Types.RowAction.Install);
        }

        // ── Progress and results ───────────────────────────────────────────
        // What was chosen: all but what the dialog showed as not installable.
        readonly property var chosen: d.items.filter(i => i.state !== "skipped" || i.reason === "cancelled")
        readonly property int installedCount: d.chosen.filter(i => i.state === "installed").length

        function titleText() {
            switch (root.phase) {
            case "loading":
                return qsTr("Opening a web link");
            case "unreachable":
                return d.answeredButUnread ? qsTr("Couldn't read the repository") : qsTr("Couldn't reach the repository");
            case "invalid":
                return root.linkState.reason === "includes" ? qsTr("Can't add this repository from a link") : qsTr("Not a repository");
            case "working":
                if (d.progress.repositoryOnly)
                    return d.progress.added ? qsTr("Adding %1").arg(d.repoName) : qsTr("Enabling %1").arg(d.repoName);
                return d.chosen.length === 1 ? qsTr("Installing %1").arg(d.chosen[0].displayName || d.chosen[0].name) : qsTr("Installing %n apps", "", d.chosen.length);
            case "results":
                if (d.progress.repositoryError)
                    return (d.progress.enabled ? qsTr("Couldn't enable %1") : qsTr("Couldn't add %1")).arg(d.repoName);
                if (d.progress.repositoryOnly)
                    return d.progress.added ? qsTr("%1 added").arg(d.repoName) : qsTr("%1 enabled").arg(d.repoName);
                if (d.chosen.length === 1)
                    return d.installedCount === 1 ? qsTr("Installed %1").arg(d.chosen[0].displayName || d.chosen[0].name) : qsTr("Couldn't install %1").arg(d.chosen[0].displayName || d.chosen[0].name);
                return d.installedCount === d.chosen.length ? qsTr("Installed %n apps", "", d.chosen.length) : qsTr("Installed %1 of %n", "", d.chosen.length).arg(d.installedCount);
            }
            if (d.drill === "source")
                return d.repoName;
            if (d.drill !== "") {
                const a = d.appByName(d.drill);
                return a.displayName || a.name || "";
            }
            if (d.allInstalled)
                return d.installedApps.length === 1 ? qsTr("%1 is installed").arg(d.installedApps[0].displayName || d.installedApps[0].name) : qsTr("These apps are installed");
            if (d.count === 1)
                return qsTr("Install %1?").arg(d.appByName(d.checkedNames[0]).displayName || d.checkedNames[0]);
            if (d.count > 1)
                return qsTr("Install %n apps from %1?", "", d.count).arg(d.repoName);
            if (!d.added)
                return qsTr("Add %1?").arg(d.repoName);
            if (!d.enabled)
                return qsTr("Enable %1?").arg(d.repoName);
            return qsTr("Install apps from %1?").arg(d.repoName);
        }

        readonly property string headline: {
            if (d.progress.repositoryError)
                return [d.progress.enabled ? qsTr("Basecamp couldn't enable the repository.") : qsTr("Basecamp couldn't add the repository."), d.repositoryErrorText(), qsTr("Nothing was installed.")].filter(t => t !== "").join(" ");
            const what = d.progress.added ? qsTr("%1 was added to your repositories.").arg(d.repoName) : d.progress.enabled ? qsTr("%1 is enabled.").arg(d.repoName) : "";
            if (!d.progress.repositoryOnly)
                return what;
            const n = d.repository.appCount || 0;
            return what + " " + (n === 1 ? qsTr("1 app available in Applications.") : qsTr("%n apps available in Applications.", "", n));
        }

        // Its server answered, with something Basecamp won't read: it was
        // reached.
        readonly property bool answeredButUnread: ["http", "too_large", "redirect", "not_https"].indexOf((root.linkState && root.linkState.reason) || "") >= 0

        // Why the repository couldn't be read, from the backend's reason.
        function problemText() {
            const reason = (root.linkState && root.linkState.reason) || "";
            const detail = (root.linkState && root.linkState.detail) || "";
            const url = d.repository.url || "";
            let what = root.phase === "invalid" ? qsTr("%1 isn't a Basecamp repository.").arg(url) : (d.answeredButUnread ? qsTr("Basecamp couldn't read %1.") : qsTr("Basecamp couldn't reach %1.")).arg(url);
            let why = "";
            switch (reason) {
            case "timeout":
                why = qsTr("It took too long to answer.");
                break;
            case "too_large":
                why = qsTr("It's too large to open from a link.");
                break;
            case "http":
                why = detail !== "" ? qsTr("It answered with HTTP status %1.").arg(detail) : qsTr("It answered with an HTTP error.");
                break;
            case "redirect":
                why = qsTr("It redirects too often, or to an address that isn't secure (https).");
                break;
            case "network":
                why = qsTr("The connection failed.") + d.sentence(detail);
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

        // Why the repository wasn't added, from the backend's reason.
        function repositoryErrorText() {
            const detail = d.progress.repositoryErrorDetail || "";
            if (detail === "" && d.progress.repositoryError === "timeout")
                return qsTr("It took too long.");
            return d.sentence(detail).trim();
        }

        function appByName(name) {
            for (let i = 0; i < d.apps.length; ++i)
                if (d.apps[i].name === name)
                    return d.apps[i];
            return {};
        }

        function resetChecks() {
            const c = {};
            for (let i = 0; i < d.apps.length; ++i)
                c[d.apps[i].name] = d.apps[i].checked === true;
            d.checks = c;
        }

        function toggle(name) {
            const c = Object.assign({}, d.checks);
            c[name] = !c[name];
            d.checks = c;
        }

        function openDrill(what) {
            d.drill = what;
            stack.push(what === "source" ? sourcePage : appPage, {
                appName: what
            });
        }

        function back() {
            d.drill = "";
            stack.pop();
        }

        function backToList() {
            d.drill = "";
            if (stack.depth > 1)
                stack.pop(null, StackView.Immediate);
        }

        // " <Reason>." from a reason that may or may not end in a stop.
        function sentence(text) {
            const t = (text || "").trim();
            if (t === "")
                return "";
            return " " + t.charAt(0).toUpperCase() + t.slice(1) + (/[.!?]$/.test(t) ? "" : ".");
        }

        // What a row says of its app: why Basecamp can't plan it, or who
        // signed it, in Applications' words (Trust.js); "" when neither is
        // known to anyone (installed, or not in the repository).
        function rowWords(app) {
            if (app.problem)
                return d.unplannedWords(app.problem);
            if (!app.trust)
                return "";
            return app.trust.pending ? qsTr("Checking who signed it…") : Trust.description(app.trust);
        }

        function unplannedWords(problem) {
            return problem === "too_large" ? qsTr("Needs more packages than a link can install") : qsTr("Basecamp can't read what it needs");
        }

        // Section titles: "App" or "Apps" by how many the part lists.
        function appsTitle(n) {
            return n === 1 ? qsTr("App") : qsTr("Apps");
        }
        // On the results, only where both parts show.
        readonly property bool resultsTitled: root.phase === "results" && d.headline !== "" && d.items.length > 0

        // A row's grey and red words on the design system's hover (palette.hover)
        // fall to about 2:1. While a row is hovered or focused (and
        // not ticked or pressed, which have their own colours) its words are
        // Theme.palette.text (6.7:1); otherwise their own colour.
        function onRow(delegate, own) {
            return !delegate.pressed && !delegate.highlighted && (delegate.hovered || delegate.visualFocus) ? Theme.palette.text : own;
        }

        // Every status that keeps an app from being installed from this
        // link (not in the repository, not an app, no build for this system,
        // blocked) reads as a problem; Installed does not.
        function statusIsProblem(status) {
            return status === "not_found" || status === "not_app" || status === "no_build" || status === "blocked";
        }

        function statusText(status) {
            switch (status) {
            case "installed":
                return Stages.stageWord(Types.InstallStage.Installed);
            case "no_build":
                return qsTr("No build for this system");
            case "not_found":
                return qsTr("Not in this repository");
            case "not_app":
                return qsTr("Not an app");
            case "blocked":
                return qsTr("Blocked");
            default:
                return "";
            }
        }

        // An item's pill, in Applications' words and colours (App Manager's
        // install badge): queued and in flight in the warning colour, with
        // the bytes while they move.
        function pillText(item) {
            switch (item.state) {
            case "waiting":
                return Stages.stageWord(Types.InstallStage.Queued);
            case "installing":
                return Stages.progressWord({
                    queued: false,
                    transport: "http",
                    received: item.received || 0,
                    total: item.total || 0
                });
            case "installed":
                return Stages.stageWord(Types.InstallStage.Installed);
            case "failed":
                return Stages.stageWord(Types.InstallStage.Failed);
            }
            return qsTr("Skipped");
        }

        function pillColor(item) {
            switch (item.state) {
            case "waiting":
            case "installing":
                return Theme.palette.warning;
            case "installed":
                return Theme.palette.success;
            case "failed":
                return Theme.palette.error;
            }
            return Theme.palette.textTertiary;
        }

        // The line under an item's name: what it is, or why it isn't there.
        function itemLine(item) {
            switch (item.state) {
            case "skipped":
                return qsTr("Skipped: %1").arg(d.skippedWords(item.reason));
            case "failed":
                return d.failedLine(item);
            }
            return [item.version ? "v" + item.version : "", item.name].filter(s => s !== "").join(" · ");
        }

        // U7: a failed row's one line, a few plain words that fit at 390. No
        // package id and no raw message (those are behind Details). Only a
        // kind Basecamp knows gets its own words; anything else gets the
        // generic line, not a guess (G8).
        function failedLine(item) {
            switch (item.reason) {
            case "error":
                // The downloader's own message: "[<name>: ]download failed for ...".
                return /^(?:[A-Za-z0-9_.-]+:\s*)?download failed\b/i.test((item.error || "").trim()) ? qsTr("Download failed") : qsTr("Couldn't install");
            case "repository":
                return qsTr("Repository not added");
            case "not_listed":
                return qsTr("Repository didn't list it");
            case "unavailable":
                return qsTr("Can't install on this system");
            }
            return qsTr("Couldn't install");
        }

        // What Details shows: the longer reason, then the raw message as it
        // came, unchanged.
        function failedDetails(item) {
            const raw = (item.error || "").trim();
            let why = "";
            switch (item.reason) {
            case "repository":
                why = qsTr("The repository wasn't added.");
                break;
            case "not_listed":
                why = qsTr("The repository didn't list it after it was added.");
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

        function skippedWords(reason) {
            switch (reason) {
            case "cancelled":
                return qsTr("cancelled in Applications");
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

        function finish() {
            d.answered = true;
            root.close();
            root.dismissed();
        }
    }

    Component {
        id: mainPage

        ColumnLayout {
            spacing: Theme.spacing.medium

            // A second link arrived while this one is up: it wasn't opened,
            // so the button under the pointer still means this repository
            // (G10), and the person is told why, here where they look.
            LogosNotice {
                objectName: "linkInstallAnotherLink"
                Layout.fillWidth: true
                shown: !!root.linkState.anotherLink && root.phase !== "unreachable" && root.phase !== "invalid"
                severity: LogosNotice.Warning
                message: {
                    switch (root.phase) {
                    case "results":
                        return qsTr("Another link came in while this was installing. Open that link again to use it.");
                    case "working":
                        return qsTr("Another link came in. Open that link again when this install is done.");
                    }
                    return qsTr("Another link came in. Open that link again when you're done here.");
                }
            }

            // Where it came from (G1): all there is to say about a link's author.
            LogosText {
                objectName: "linkInstallProvenance"
                Layout.fillWidth: true
                visible: root.phase === "loading" || root.phase === "ready"
                text: qsTr("This comes from a link on a web page or in another app. Basecamp can't tell who made the link, so it checks each app itself.")
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }

            // ── Loading, or why not ────────────────────────────────────────
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.small
                visible: root.phase === "loading"

                LogosSpinner {
                    objectName: "linkInstallSpinner"
                    Layout.preferredWidth: Theme.size.iconMedium
                    Layout.preferredHeight: Theme.size.iconMedium
                    running: root.phase === "loading"
                }
                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Reading %1…").arg(d.repository.host || qsTr("the repository"))
                    font.pixelSize: Theme.typography.primaryText
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }
            }

            LogosNotice {
                objectName: "linkInstallProblem"
                Layout.fillWidth: true
                shown: root.phase === "unreachable" || root.phase === "invalid"
                severity: LogosNotice.Error
                message: d.problemText()
            }

            // ── The source ─────────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                visible: root.phase === "ready"
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "linkInstallRepositoryTitle"
                    Layout.fillWidth: true
                    text: qsTr("Repository")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }

                Item {
                    Layout.fillWidth: true
                    visible: root.phase === "ready"
                    implicitHeight: source.implicitHeight

                    LogosFrame {
                        anchors.fill: parent
                        padding: 0
                    }

                    LogosItemDelegate {
                        id: source

                        objectName: "linkInstallSource"
                        anchors.fill: parent
                        // Its own paddings, so the space under the last line is the
                        // space above the title.
                        implicitHeight: Math.max(d.rowHeight, sourceRow.implicitHeight + source.topPadding + source.bottomPadding)
                        radius: Theme.spacing.radiusSmall
                        Accessible.name: qsTr("%1, details").arg(d.repoName)
                        onClicked: d.openDrill("source")

                        contentItem: RowLayout {
                            id: sourceRow

                            spacing: Theme.spacing.small

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                                spacing: Theme.spacing.tiny

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing.small

                                    // Elides before it pushes the badge out: the
                                    // layout may shrink it below its text, never
                                    // stretch it past.
                                    LogosText {
                                        objectName: "linkInstallSourceName"
                                        Layout.fillWidth: true
                                        Layout.maximumWidth: Math.ceil(implicitWidth)
                                        text: d.repoName
                                        font.pixelSize: Theme.typography.primaryText
                                        font.weight: Theme.typography.weightBold
                                        color: Theme.palette.text
                                        elide: Text.ElideRight
                                    }
                                    // Whether you have it: never added, disabled
                                    // (Settings' word), or one of yours, as the
                                    // dialog's other pills say a state.
                                    LogosBadge {
                                        objectName: "linkInstallSourceState"
                                        Layout.alignment: Qt.AlignVCenter
                                        text: !d.added ? qsTr("New repository") : !d.enabled ? qsTr("Disabled") : qsTr("In your repositories")
                                        color: !d.added ? Theme.palette.warning : !d.enabled ? Theme.palette.info : Theme.palette.textTertiary
                                        radius: Theme.spacing.radiusLarge
                                    }
                                    Item {
                                        Layout.fillWidth: true
                                    }
                                }

                                // The host only; the full address is behind the drill.
                                LogosText {
                                    objectName: "linkInstallSourceHost"
                                    Layout.fillWidth: true
                                    text: d.repository.host || ""
                                    font.pixelSize: Theme.typography.secondaryText
                                    color: d.onRow(source, Theme.palette.textSecondary)
                                    elide: Text.ElideMiddle
                                }
                            }

                            LogosIcon {
                                Layout.alignment: Qt.AlignVCenter
                                Layout.preferredWidth: Theme.size.iconMedium
                                Layout.preferredHeight: Theme.size.iconMedium
                                source: LogosIcons.arrowRight
                                // Lit, as InstallTrustMark draws its mark: the
                                // icon art is dark.
                                brightness: 1.0
                                color: d.onRow(source, Theme.palette.textSecondary)
                            }
                        }
                    }
                }
            }

            // Never behind the drill: what makes this one easy to mistake.
            LogosNotice {
                objectName: "linkInstallSameName"
                Layout.fillWidth: true
                shown: root.phase === "ready" && (d.repository.sameNameAs || "") !== ""
                severity: LogosNotice.Warning
                message: qsTr("Another repository you added is also called %1. Check the address before you add this one.").arg(d.repository.sameNameAs || "")
            }

            // What the person must read before an "anyway" button: above
            // the list, so it is in view without scrolling, at 390 too (G13).
            // The install dialog's warning, in its words, for what is ticked.
            InstallTrustNotice {
                objectName: "linkInstallTrustNotice"
                Layout.fillWidth: true
                trust: root.phase === "ready" ? d.notice : ({})
            }

            // Packages from elsewhere: the install dialog asks about them
            // after the click, and this says so before it.
            LogosNotice {
                objectName: "linkInstallOutside"
                Layout.fillWidth: true
                shown: root.phase === "ready" && d.outside.length > 0
                severity: LogosNotice.Warning
                message: d.neededWords(d.outside, qsTr("%1 needs %2, which isn't in this repository."), qsTr("%1 needs %2, which aren't in this repository."), qsTr("Basecamp asks before it installs anything from another repository."))
            }

            // An installed package the click would replace: asked about too.
            LogosNotice {
                objectName: "linkInstallReplaces"
                Layout.fillWidth: true
                shown: root.phase === "ready" && d.replaces.length > 0
                severity: LogosNotice.Warning
                message: d.neededWords(d.replaces, qsTr("%1 needs another version of %2 than the one you have."), qsTr("%1 needs other versions of %2 than the ones you have."), qsTr("Basecamp asks before it replaces anything."))
            }

            LogosNotice {
                objectName: "linkInstallTooMany"
                Layout.fillWidth: true
                shown: root.phase === "ready" && d.count > d.maxApps
                severity: LogosNotice.Error
                message: Stages.fill(qsTr("A link installs up to %1 apps at a time. Untick %2 to go on."), d.maxApps, d.count - d.maxApps)
            }

            // ── The apps ───────────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                visible: root.phase === "ready" && d.apps.length > 0
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "linkInstallAppsTitle"
                    Layout.fillWidth: true
                    text: d.appsTitle(d.apps.length)
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }

                LogosListView {
                    objectName: "linkInstallApps"
                    Layout.fillWidth: true
                    // Four and a half of its rows: a cut row says the list goes on.
                    Layout.preferredHeight: count > 0 ? Math.min(contentHeight, 4.5 * contentHeight / count) : 0
                    visible: root.phase === "ready"
                    model: d.apps
                    interactive: contentHeight > height
                    clip: true
                    spacing: Theme.spacing.small

                    // One card per app, as in IntentChooserDialog: the frame and
                    // the row share their corners, and the tick's tint stays
                    // inside them.
                    delegate: Item {
                        id: card

                        required property var modelData
                        required property int index

                        width: ListView.view.width
                        implicitHeight: row.implicitHeight

                        LogosFrame {
                            anchors.fill: parent
                            padding: 0
                        }

                        LogosItemDelegate {
                            id: row

                            readonly property var modelData: card.modelData
                            readonly property string appName: row.modelData.name
                            readonly property bool canCheck: row.modelData.status === "available"
                            readonly property bool hasDetails: row.modelData.status !== "not_found" && row.modelData.status !== "not_app"
                            readonly property var verdict: row.modelData.trust
                            readonly property string words: d.rowWords(row.modelData)
                            // A row a click does something with: a tick, or details.
                            readonly property bool acts: row.canCheck || row.hasDetails

                            objectName: "linkInstallApp_" + row.appName
                            anchors.fill: parent
                            implicitHeight: Math.max(d.rowHeight, rowContent.implicitHeight + row.topPadding + row.bottomPadding)
                            radius: Theme.spacing.radiusSmall
                            highlighted: row.canCheck && d.checks[row.appName] === true
                            // One tab stop per row: the row is the checkbox.
                            Accessible.role: row.canCheck ? Accessible.CheckBox : Accessible.ListItem
                            Accessible.name: row.modelData.displayName || row.appName
                            Accessible.checkable: row.canCheck
                            Accessible.checked: row.canCheck && d.checks[row.appName] === true
                            // A row that does nothing takes no focus and shows no hover.
                            Binding on hoverEnabled {
                                when: !row.acts
                                value: false
                            }
                            Binding on focusPolicy {
                                when: !row.acts
                                value: Qt.NoFocus
                            }
                            Binding on activeFocusOnTab {
                                when: !row.acts
                                value: false
                            }

                            onClicked: {
                                if (row.canCheck)
                                    d.toggle(row.appName);
                                else if (row.hasDetails)
                                    d.openDrill(row.appName);
                            }

                            contentItem: RowLayout {
                                id: rowContent

                                spacing: Theme.spacing.small

                                // The tick, or, where there is none, the app's icon
                                // in its place, so the names line up.
                                Item {
                                    id: slot

                                    Layout.alignment: Qt.AlignVCenter
                                    Layout.preferredWidth: Math.max(check.implicitWidth, Theme.touch ? Theme.size.touchTarget : 0)
                                    Layout.preferredHeight: Math.max(check.implicitHeight, Theme.touch ? Theme.size.touchTarget : 0)

                                    LogosCheckbox {
                                        id: check

                                        objectName: "linkInstallAppCheck_" + row.appName
                                        anchors.fill: parent
                                        visible: row.canCheck
                                        // The row is the tab stop and says its
                                        // state; this is the same tick drawn.
                                        focusPolicy: Qt.NoFocus
                                        Accessible.ignored: true
                                        checked: d.checks[row.appName] === true
                                        onClicked: {
                                            d.toggle(row.appName);
                                            check.checked = Qt.binding(() => d.checks[row.appName] === true);
                                        }
                                    }

                                    // Decoration only (G1): the installed copy's icon
                                    // (the shell sets none from the repository), or
                                    // the monogram. The name, version and trust line
                                    // say which app it is.
                                    LogosTile {
                                        objectName: "linkInstallAppIcon_" + row.appName
                                        anchors.centerIn: parent
                                        visible: !row.canCheck
                                        label: row.modelData.displayName || row.appName
                                        source: row.modelData.iconSource || ""
                                        tileSize: Math.min(slot.width, slot.height)
                                        interactive: false
                                        Accessible.ignored: true
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.alignment: Qt.AlignVCenter
                                    spacing: 0

                                    LogosText {
                                        Layout.fillWidth: true
                                        text: row.modelData.displayName || row.appName
                                        font.pixelSize: Theme.typography.primaryText
                                        color: row.canCheck ? Theme.palette.text : d.onRow(row, Theme.palette.textSecondary)
                                        elide: Text.ElideRight
                                    }
                                    // The package name always: a display name is
                                    // whatever its author typed.
                                    LogosText {
                                        objectName: "linkInstallAppSubtitle_" + row.appName
                                        Layout.fillWidth: true
                                        text: [row.modelData.version || "", row.appName].filter(s => s !== "").join(" · ")
                                        font.pixelSize: Theme.typography.secondaryText
                                        color: d.onRow(row, Theme.palette.textSubtle)
                                        elide: Text.ElideRight
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacing.tiny
                                        visible: row.words !== ""

                                        InstallTrustMark {
                                            Layout.alignment: Qt.AlignTop
                                            verdict: row.verdict
                                            showsTooltip: false
                                        }
                                        LogosText {
                                            objectName: "linkInstallAppTrust_" + row.appName
                                            Layout.fillWidth: true
                                            text: row.words
                                            font.pixelSize: Theme.typography.secondaryText
                                            color: d.onRow(row, Theme.palette.textSecondary)
                                            wrapMode: Text.Wrap
                                        }
                                    }
                                }

                                // A pill, as the install dialog's rows say a
                                // package's state (PackageRowDelegate).
                                LogosBadge {
                                    objectName: "linkInstallAppStatus_" + row.appName
                                    Layout.alignment: Qt.AlignVCenter
                                    visible: !row.canCheck
                                    text: d.statusText(row.modelData.status)
                                    color: d.statusIsProblem(row.modelData.status) ? Theme.palette.error : Theme.palette.textTertiary
                                    radius: Theme.spacing.radiusLarge
                                }

                                // The arrow's slot stays on rows without details, so
                                // every status ends at the same x.
                                Item {
                                    objectName: "linkInstallAppDrillSlot_" + row.appName
                                    Layout.alignment: Qt.AlignVCenter
                                    Layout.preferredWidth: drill.implicitWidth
                                    Layout.preferredHeight: drill.implicitHeight

                                    LogosIconButton {
                                        id: drill

                                        objectName: "linkInstallAppDrill_" + row.appName
                                        anchors.fill: parent
                                        visible: row.hasDetails
                                        flat: true
                                        // The button's tap target, its arrow lit (the icon
                                        // art is dark and the button only tints it).
                                        contentItem: Item {
                                            LogosIcon {
                                                anchors.centerIn: parent
                                                width: Theme.size.iconMedium
                                                height: Theme.size.iconMedium
                                                source: LogosIcons.arrowRight
                                                brightness: 1.0
                                                color: d.onRow(row, Theme.palette.textSecondary)
                                            }
                                        }
                                        Accessible.name: qsTr("%1, details").arg(row.modelData.displayName || row.appName)
                                        onClicked: d.openDrill(row.appName)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // A repository with more apps than the dialog lists: says so,
            // rather than leaving the rest out in silence.
            LogosText {
                objectName: "linkInstallUnlisted"
                Layout.fillWidth: true
                visible: root.phase === "ready" && (d.repository.unlisted || 0) > 0
                text: ((d.repository.unlisted || 0) === 1 ? qsTr("1 more app in this repository isn't listed here.") : qsTr("%n more apps in this repository aren't listed here.", "", d.repository.unlisted || 0)) + " " + qsTr("Applications lists every app from your repositories.")
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }

            // What the click installs, as the install dialog lists its
            // "Dependency changes": the action's pill, the package, where it
            // comes from, its version and who signed it.
            ColumnLayout {
                objectName: "linkInstallChanges"
                Layout.fillWidth: true
                visible: root.phase === "ready" && d.changes.length > 0
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("What changes")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }

                Rectangle {
                    Layout.fillWidth: true
                    color: Theme.palette.surfaceRecessed
                    radius: Theme.spacing.radiusSmall
                    border.color: Theme.palette.border
                    border.width: Theme.size.borderWidth
                    implicitHeight: changeList.implicitHeight + 2 * Theme.spacing.small

                    LogosListView {
                        id: changeList

                        anchors.fill: parent
                        anchors.margins: Theme.spacing.small
                        model: d.changes
                        spacing: Theme.spacing.tiny
                        clip: true
                        interactive: contentHeight > height
                        implicitHeight: Math.min(4.5 * (contentHeight / Math.max(1, count)), Math.max(contentHeight, 0))

                        delegate: ChangeRow {
                            width: ListView.view ? ListView.view.width : 0
                            repoName: d.repoName
                        }
                    }
                }
            }

            // What the click does, in one line.
            LogosText {
                objectName: "linkInstallSummary"
                Layout.fillWidth: true
                visible: root.phase === "ready" && !d.allInstalled && text !== ""
                text: d.summary
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }

            // ── Progress, then what happened ───────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                visible: (root.phase === "results" && d.headline !== "") || (root.phase === "working" && d.progress.step === "adding")
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "linkInstallResultRepositoryTitle"
                    Layout.fillWidth: true
                    visible: d.resultsTitled
                    text: qsTr("Repository")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }

                LogosText {
                    objectName: "linkInstallResultHeadline"
                    Layout.fillWidth: true
                    text: root.phase !== "working" ? d.headline : d.progress.enabled ? qsTr("Enabling the repository…") : qsTr("Adding the repository…")
                    font.pixelSize: Theme.typography.primaryText
                    color: Theme.palette.text
                    wrapMode: Text.Wrap
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: (root.phase === "working" || root.phase === "results") && d.items.length > 0
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "linkInstallResultAppsTitle"
                    Layout.fillWidth: true
                    visible: d.resultsTitled
                    text: d.appsTitle(d.items.length)
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }

                Repeater {
                    model: root.phase === "working" || root.phase === "results" ? d.items : []

                    // One card per app, as in the intent chooser: its icon
                    // (the installed copy's, else the monogram), its name and
                    // package, and its state as a pill, as Applications says it.
                    delegate: Item {
                        id: item

                        required property var modelData
                        readonly property string itemName: item.modelData.name
                        readonly property bool failed: item.modelData.state === "failed"
                        readonly property bool inFlight: item.modelData.state === "installing" || item.modelData.state === "waiting"
                        property bool expanded: false

                        objectName: "linkInstallItem_" + item.itemName
                        Layout.fillWidth: true
                        implicitHeight: itemContent.implicitHeight + 2 * Theme.spacing.small

                        LogosFrame {
                            anchors.fill: parent
                            padding: 0
                        }

                        ColumnLayout {
                            id: itemContent

                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.margins: Theme.spacing.small
                            spacing: Theme.spacing.tiny

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.minimumHeight: Theme.touch ? Theme.size.touchTarget : 0
                                spacing: Theme.spacing.small

                                // Decoration only (G1): the installed copy's icon, never
                                // one the repository names.
                                LogosTile {
                                    objectName: "linkInstallItemIcon_" + item.itemName
                                    Layout.preferredWidth: Theme.size.controlSmall
                                    Layout.preferredHeight: Theme.size.controlSmall
                                    Layout.alignment: Qt.AlignVCenter
                                    label: item.modelData.displayName || item.itemName
                                    source: item.modelData.iconSource || ""
                                    tileSize: Theme.size.controlSmall
                                    interactive: false
                                    Accessible.ignored: true
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.alignment: Qt.AlignVCenter
                                    spacing: 0

                                    LogosText {
                                        Layout.fillWidth: true
                                        text: item.modelData.displayName || item.itemName
                                        font.pixelSize: Theme.typography.primaryText
                                        color: Theme.palette.text
                                        elide: Text.ElideRight
                                    }
                                    // One short line; a failure's whole message is behind Details.
                                    LogosText {
                                        objectName: "linkInstallItemState_" + item.itemName
                                        Layout.fillWidth: true
                                        text: d.itemLine(item.modelData)
                                        font.pixelSize: Theme.typography.secondaryText
                                        color: item.failed ? Theme.palette.error : Theme.palette.textSubtle
                                        elide: Text.ElideRight
                                    }
                                }

                                LogosBadge {
                                    id: pill

                                    objectName: "linkInstallItemPill_" + item.itemName
                                    Layout.alignment: Qt.AlignVCenter
                                    // As wide as the widest count of bytes while it
                                    // installs, so the row doesn't jump as they move.
                                    Layout.preferredWidth: item.inFlight ? Math.ceil(widest.width) + leftPadding + rightPadding : implicitWidth
                                    text: d.pillText(item.modelData)
                                    color: d.pillColor(item.modelData)
                                    radius: Theme.spacing.radiusLarge

                                    TextMetrics {
                                        id: widest

                                        font: pill.labelItem.font
                                        text: Downloads.widestProgressLabel
                                    }

                                    LogosProgressBar {
                                        objectName: "linkInstallItemProgress_" + item.itemName
                                        visible: item.modelData.state === "installing"
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: pill.borderWidth + 1
                                        height: 3
                                        from: 0
                                        to: (item.modelData.total || 0) > 0 ? item.modelData.total : 1
                                        value: item.modelData.received || 0
                                        indeterminate: !Downloads.transferring(item.modelData.received || 0, item.modelData.total || 0)
                                        trackColor: "transparent"
                                        fillColor: Theme.colors.getColor(Theme.palette.warning, 0.95)
                                    }
                                }

                                LogosButton {
                                    objectName: "linkInstallItemDetails_" + item.itemName
                                    Layout.alignment: Qt.AlignVCenter
                                    compact: true
                                    // A failure always has more to read than its line.
                                    visible: item.failed && d.failedDetails(item.modelData) !== ""
                                    text: item.expanded ? qsTr("Hide details") : qsTr("Details")
                                    onClicked: item.expanded = !item.expanded
                                }
                                LogosButton {
                                    objectName: "linkInstallItemOpen_" + item.itemName
                                    Layout.alignment: Qt.AlignVCenter
                                    compact: true
                                    // One app: the footer's main button opens it.
                                    visible: item.modelData.state === "installed" && !d.openOnResults
                                    text: qsTr("Open")
                                    onClicked: root.openRequested(item.itemName)
                                }
                            }

                            LogosSelectableText {
                                objectName: "linkInstallItemError_" + item.itemName
                                Layout.fillWidth: true
                                visible: item.expanded
                                text: item.failed ? d.failedDetails(item.modelData) : ""
                                font.pixelSize: Theme.typography.secondaryText
                                color: Theme.palette.textSecondary
                                wrapMode: TextEdit.Wrap
                            }
                        }
                    }
                }
            }

            LogosText {
                Layout.fillWidth: true
                visible: root.phase === "working" && d.progress.step !== "adding"
                text: qsTr("You can hide this and carry on: Applications shows each install, and Basecamp tells you when they're done.")
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSubtle
                wrapMode: Text.Wrap
            }
        }
    }

    // ── The drills: Applications' Details sections, inside the dialog ──────
    component BackRow: RowLayout {
        id: backRow

        signal back

        Layout.fillWidth: true
        spacing: Theme.spacing.tiny

        LogosIconButton {
            objectName: "linkInstallBack"
            flat: true
            contentItem: Item {
                LogosIcon {
                    anchors.centerIn: parent
                    width: Theme.size.iconMedium
                    height: Theme.size.iconMedium
                    source: LogosIcons.back
                    brightness: 1.0
                    color: Theme.palette.textSecondary
                }
            }
            Accessible.name: qsTr("Back")
            onClicked: backRow.back()
        }
        LogosText {
            Layout.fillWidth: true
            text: qsTr("Back")
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSecondary

            TapHandler {
                onTapped: backRow.back()
            }
        }
    }

    // The repository's address, whole, with a copy button: the one thing a
    // person can check elsewhere.
    component AddressRow: ColumnLayout {
        id: addressRow

        property string url: ""

        Layout.fillWidth: true
        spacing: Theme.spacing.tiny

        LogosText {
            Layout.fillWidth: true
            text: qsTr("Repository address")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing.small

            LogosSelectableText {
                objectName: "linkInstallDetailsUrl"
                Layout.fillWidth: true
                text: addressRow.url
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.text
                wrapMode: TextEdit.WrapAnywhere
            }
            LogosCopyButton {
                objectName: "linkInstallDetailsCopy"
                Layout.alignment: Qt.AlignTop
                value: addressRow.url
                size: Theme.touch ? Theme.size.touchTarget : Theme.controls.copyButton.size
            }
        }
    }

    Component {
        id: sourcePage

        ColumnLayout {
            property string appName: ""

            objectName: "linkInstallDetailsSource"
            spacing: Theme.spacing.medium

            BackRow {
                onBack: d.back()
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.small

                LogosText {
                    objectName: "linkInstallDetailsSourceName"
                    Layout.fillWidth: true
                    Layout.maximumWidth: Math.ceil(implicitWidth)
                    text: d.repoName
                    font.pixelSize: Theme.typography.primaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.text
                    elide: Text.ElideRight
                }
                LogosBadge {
                    objectName: "linkInstallDetailsSourceNew"
                    Layout.alignment: Qt.AlignVCenter
                    visible: !d.added
                    text: qsTr("New")
                }
                Item {
                    Layout.fillWidth: true
                }
            }

            LogosText {
                Layout.fillWidth: true
                visible: text !== ""
                text: d.repository.description || ""
                font.pixelSize: Theme.typography.primaryText
                color: Theme.palette.text
                wrapMode: Text.Wrap
            }

            AddressRow {
                url: d.repository.url || ""
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny
                visible: (d.repository.homepage || "") !== ""

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Homepage")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosSelectableText {
                    objectName: "linkInstallDetailsHomepage"
                    Layout.fillWidth: true
                    text: d.repository.homepage || ""
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.text
                    wrapMode: TextEdit.WrapAnywhere
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("In your repositories")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosText {
                    objectName: "linkInstallDetailsYours"
                    Layout.fillWidth: true
                    text: !d.added ? qsTr("Not yet. Installing from it adds it, and Applications then lists its apps.") : d.enabled ? qsTr("Yes") : qsTr("Yes, but disabled. Installing from it enables it.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.text
                    wrapMode: Text.Wrap
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Apps")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosText {
                    Layout.fillWidth: true
                    text: (d.repository.appCount || 0) === 1 ? qsTr("1 app in this repository") : qsTr("%n apps in this repository", "", d.repository.appCount || 0)
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.text
                }
            }

            LogosNotice {
                Layout.fillWidth: true
                shown: (d.repository.sameNameAs || "") !== ""
                severity: LogosNotice.Warning
                message: qsTr("Another repository you added is also called %1.").arg(d.repository.sameNameAs || "")
            }
        }
    }

    Component {
        id: appPage

        ColumnLayout {
            id: page

            property string appName: ""
            readonly property var app: d.appByName(page.appName)
            readonly property bool canCheck: page.app.status === "available"
            readonly property var packages: page.app.packages || []

            objectName: "linkInstallDetailsApp"
            spacing: Theme.spacing.medium

            BackRow {
                onBack: d.back()
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.medium

                LogosTile {
                    Layout.preferredWidth: implicitWidth
                    Layout.preferredHeight: implicitHeight
                    Layout.alignment: Qt.AlignTop
                    label: page.app.displayName || page.appName
                    tileSize: Theme.size.controlLarge
                    interactive: false
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny

                    LogosText {
                        Layout.fillWidth: true
                        text: page.app.displayName || page.appName
                        font.pixelSize: Theme.typography.primaryText
                        font.weight: Theme.typography.weightBold
                        color: Theme.palette.text
                        elide: Text.ElideRight
                    }
                    LogosText {
                        Layout.fillWidth: true
                        text: page.appName
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textSubtle
                        elide: Text.ElideRight
                    }
                    InstallTrustLine {
                        Layout.fillWidth: true
                        visible: !!page.app.trust && !page.app.trust.pending && !!page.app.trust.status
                        verdict: page.app.trust
                    }
                    LogosText {
                        objectName: "linkInstallDetailsProblem"
                        Layout.fillWidth: true
                        visible: !!page.app.problem
                        text: page.app.problem ? d.unplannedWords(page.app.problem) : ""
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textSecondary
                        wrapMode: Text.Wrap
                    }
                    LogosText {
                        Layout.fillWidth: true
                        visible: !page.canCheck
                        text: d.statusText(page.app.status)
                        font.pixelSize: Theme.typography.secondaryText
                        color: d.statusIsProblem(page.app.status) ? Theme.palette.error : Theme.palette.textSecondary
                    }
                }

                // The same tick as the list's: one state, two places.
                LogosCheckbox {
                    id: detailsCheck

                    objectName: "linkInstallDetailsCheck"
                    Layout.alignment: Qt.AlignTop
                    Layout.minimumHeight: Theme.touch ? Theme.size.touchTarget : 0
                    visible: page.canCheck
                    text: Stages.actionWord(Types.RowAction.Install)
                    checked: d.checks[page.appName] === true
                    onClicked: {
                        d.toggle(page.appName);
                        detailsCheck.checked = Qt.binding(() => d.checks[page.appName] === true);
                    }
                }
            }

            LogosText {
                objectName: "linkInstallDetailsDescription"
                Layout.fillWidth: true
                visible: text !== ""
                text: page.app.description || ""
                font.pixelSize: Theme.typography.primaryText
                color: Theme.palette.text
                wrapMode: Text.Wrap
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Version")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosText {
                    Layout.fillWidth: true
                    text: [page.app.version || "", page.app.releasedAt ? qsTr("released %1").arg(page.app.releasedAt.slice(0, 10)) : "", page.app.downloadSize > 0 ? qsTr("%1 to download").arg(Downloads.bytes(page.app.downloadSize)) : ""].filter(s => s !== "").join(" · ")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.text
                    wrapMode: Text.Wrap
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Runs on")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosText {
                    objectName: "linkInstallDetailsPlatforms"
                    Layout.fillWidth: true
                    text: (page.app.platforms || []).length > 0 ? page.app.platforms.join(", ") : qsTr("Any system Basecamp runs on")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.text
                    wrapMode: Text.Wrap
                }
            }

            // Applications' "Required Packages", split by what the click does.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny
                visible: page.packages.length > 0

                LogosText {
                    Layout.fillWidth: true
                    visible: willInstall.count > 0
                    text: qsTr("Will install")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                Repeater {
                    id: willInstall

                    objectName: "linkInstallDetailsWillInstall"
                    model: page.packages.filter(d.downloads)
                    delegate: ChangeRow {
                        Layout.fillWidth: true
                        repoName: d.repoName
                    }
                }
                LogosText {
                    Layout.fillWidth: true
                    visible: have.count > 0
                    text: qsTr("Already have")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                Repeater {
                    id: have

                    objectName: "linkInstallDetailsHave"
                    model: page.packages.filter(p => p.state === "have")
                    delegate: PackageLine {}
                }
                LogosText {
                    Layout.fillWidth: true
                    visible: outside.count > 0
                    text: qsTr("From another repository")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosText {
                    Layout.fillWidth: true
                    visible: outside.count > 0
                    text: qsTr("Not in this repository. Basecamp asks before it takes them from one you added.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                    wrapMode: Text.Wrap
                }
                Repeater {
                    id: outside

                    objectName: "linkInstallDetailsOutside"
                    model: page.packages.filter(p => p.state === "outside")
                    delegate: PackageLine {}
                }
            }

            // A link takes nothing optional: that is a choice, made in
            // Applications.
            LogosText {
                objectName: "linkInstallDetailsOptional"
                Layout.fillWidth: true
                visible: (page.app.optional || []).length > 0
                text: Stages.fill(qsTr("Also works with %1. A link doesn't install them: add them in Applications."), (page.app.optional || []).join(", "))
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny
                visible: (page.app.homepage || "") !== ""

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Homepage")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }
                LogosSelectableText {
                    objectName: "linkInstallDetailsHomepage"
                    Layout.fillWidth: true
                    text: page.app.homepage || ""
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.text
                    wrapMode: TextEdit.WrapAnywhere
                }
            }

            AddressRow {
                url: d.repository.url || ""
            }
        }
    }

    // A row of the install dialog's "Dependency changes": the action's pill,
    // "name (repository)  vX", and who signed it.
    component ChangeRow: PackageChangeRow {
        id: change

        required property var modelData
        property string repoName: ""

        objectNamePrefix: "linkInstall."
        action: change.modelData.action || "install"
        name: change.modelData.name
        repository: change.repoName
        fromVersion: change.modelData.from || ""
        toVersion: change.modelData.version || ""
        verdict: change.modelData.trust
    }

    component PackageLine: LogosText {
        required property var modelData

        Layout.fillWidth: true
        text: [modelData.name, modelData.version || "", modelData.size > 0 ? Downloads.bytes(modelData.size) : ""].filter(s => s !== "").join(" · ")
        font.pixelSize: Theme.typography.secondaryText
        color: Theme.palette.text
        elide: Text.ElideRight
    }
}
