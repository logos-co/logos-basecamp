pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Logos.Controls
import Logos.Icons
import Logos.Theme
import Basecamp.Common
import Basecamp.Installer

import "LinkInstallWords.js" as Words

// "Install these apps from this repository?", for a `basecamp://` link
// (#626).
//
// Two layers. On top: what you get, who signed it, what blocks, what the click
// does. Behind a row's ›: LinkInstallAppPage, with the sections of the app's
// Details panel in Applications, or LinkInstallSourcePage. The drill slides in
// inside the dialog, and the ticks stay where they were.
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
// "idle" and closes when it goes back. It decides nothing: the button sends
// the ticked names, and the flow checks them again against what it offered.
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

        readonly property var repository: (root.linkState && root.linkState.repository) || ({})
        readonly property var apps: (root.linkState && root.linkState.apps) || []
        readonly property var progress: root.progress || ({})
        readonly property var items: d.progress.items || []
        readonly property bool hidden: !!d.progress.hidden
        readonly property bool added: !!d.repository.added
        readonly property bool enabled: !!d.repository.enabled
        readonly property string repoName: d.repository.displayName || d.repository.host || ""
        readonly property int maxApps: 20
        // What a row on its way out shows: the list it is in is shorter now.
        readonly property var none: ({
                name: ""
            })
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
        // each app, then each package it brings that installs, once. All of
        // what the click approves: two releases of one package, needed by two
        // apps, are two rows (G10).
        readonly property var changes: {
            const seen = {};
            const out = [];
            const add = function (row) {
                const release = [row.name, row.version || "", row.rootHash || ""].join("\n");
                if (seen[release])
                    return;
                seen[release] = true;
                out.push(row);
            };
            for (let i = 0; i < d.checkedApps.length; ++i) {
                const a = d.checkedApps[i];
                add({
                    name: a.name,
                    version: a.version,
                    rootHash: a.rootHash,
                    size: a.size,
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
                // The notice names packages, not versions: another release
                // of one adds to it only what is said of that one alone.
                const said = p => JSON.stringify(Object.assign({}, p, {
                        version: ""
                    }));
                const pkgs = n.packages || [];
                for (let j = 0; j < pkgs.length; ++j)
                    if (!packages.some(p => said(p) === said(pkgs[j])))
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

        // What the click downloads: every row of `changes`, of which the
        // ticked apps are one each.
        readonly property var download: ({
                packages: d.changes.length - d.count,
                size: d.changes.reduce((sum, row) => sum + (row.size || 0), 0)
            })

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
            case "invalid":
                return Words.problemTitle(root.phase, root.linkState.reason);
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
                return [d.progress.enabled ? qsTr("Basecamp couldn't enable the repository.") : qsTr("Basecamp couldn't add the repository."), Words.repositoryError(d.progress), qsTr("Nothing was installed.")].filter(t => t !== "").join(" ");
            const what = d.progress.added ? qsTr("%1 was added to your repositories.").arg(d.repoName) : d.progress.enabled ? qsTr("%1 is enabled.").arg(d.repoName) : "";
            if (!d.progress.repositoryOnly)
                return what;
            const n = d.repository.appCount || 0;
            return what + " " + (n === 1 ? qsTr("1 app available in Applications.") : qsTr("%n apps available in Applications.", "", n));
        }

        function appByName(name) {
            for (let i = 0; i < d.apps.length; ++i)
                if (d.apps[i].name === name)
                    return d.apps[i];
            return {
                name: name
            };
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
            if (what === "source")
                stack.push(sourcePage);
            else
                stack.push(appPage, {
                    appName: what
                });
        }

        function back() {
            d.drill = "";
            stack.pop();
        }

        function backToList() {
            d.drill = "";
            if (stack.depth > 1) {
                stack.pop(null, StackView.Immediate);
                // It slid out for the details, and a pop in a dialog that is
                // already closed doesn't put it back.
                stack.currentItem.x = 0;
            }
        }

        // On the results, only where both parts show.
        readonly property bool resultsTitled: root.phase === "results" && d.headline !== "" && d.items.length > 0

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
                message: Words.problem(root.phase, root.linkState.reason, root.linkState.detail, d.repository.url || "")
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

                        // As on the app rows (LinkInstallAppRow).
                        readonly property bool lit: !source.pressed && (source.hovered || source.visualFocus)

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
                                    color: source.lit ? Theme.palette.text : Theme.palette.textSecondary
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
                                color: source.lit ? Theme.palette.text : Theme.palette.textSecondary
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
                    text: Words.appsTitle(d.apps.length)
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
                    // How many, not the apps: each check's answer is a new
                    // list, and it would build every row again, under the
                    // pointer and back at the top.
                    model: d.apps.length
                    interactive: contentHeight > height
                    clip: true
                    spacing: Theme.spacing.small

                    delegate: LinkInstallAppRow {
                        required property int index

                        width: ListView.view.width
                        app: d.apps[index] || d.none
                        ticked: d.checks[app.name] === true
                        minimumRowHeight: d.rowHeight
                        onToggled: d.toggle(app.name)
                        onDetailsRequested: d.openDrill(app.name)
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

                        delegate: PackageChangeRow {
                            required property var modelData

                            width: ListView.view ? ListView.view.width : 0
                            objectNamePrefix: "linkInstall."
                            action: modelData.action || "install"
                            name: modelData.name
                            repository: d.repoName
                            fromVersion: modelData.from || ""
                            toVersion: modelData.version || ""
                            verdict: modelData.trust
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
                    text: Words.appsTitle(d.items.length)
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.textSecondary
                    elide: Text.ElideRight
                }

                Repeater {
                    // As the apps above: a download's bytes are a new list,
                    // many times a second.
                    model: root.phase === "working" || root.phase === "results" ? d.items.length : 0

                    delegate: LinkInstallResultCard {
                        required property int index

                        Layout.fillWidth: true
                        item: d.items[index] || d.none
                        // One app: the footer's main button opens it.
                        showsOpen: !d.openOnResults
                        onOpenRequested: root.openRequested(item.name)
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

    // ── The drills ─────────────────────────────────────────────────────────
    Component {
        id: sourcePage

        LinkInstallSourcePage {
            repository: d.repository
            repositoryName: d.repoName
            onBack: d.back()
        }
    }

    Component {
        id: appPage

        LinkInstallAppPage {
            property string appName: ""

            app: d.appByName(appName)
            ticked: d.checks[appName] === true
            repository: d.repository
            repositoryName: d.repoName
            onBack: d.back()
            onToggled: d.toggle(appName)
        }
    }
}
