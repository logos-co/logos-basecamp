import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

ColumnLayout {
    id: root

    // {pending: true} while checking; then {needsPrompt, blocked, packages,
    // publishers, byName}.
    property var trust: ({})

    visible: d.pending || d.needsPrompt
    spacing: Theme.spacing.small
    Layout.fillHeight: false

    QtObject {
        id: d

        readonly property bool pending: root.trust.pending === true
        readonly property bool blocked: root.trust.blocked === true
        readonly property bool needsPrompt: root.trust.needsPrompt === true
        readonly property var publishers: root.trust.publishers || []
        readonly property var packages: root.trust.packages || []
        readonly property string invalidNames: d.names(p => p.status === "invalid" && !p.reserved && !p.builtIn
                                                            && !p.official && !p.backendTaken
                                                            && !p.checkFailed && !p.revoked)
        readonly property string checkFailedNames: d.names(p => p.checkFailed === true)
        readonly property string builtInNames: d.names(p => p.builtIn === true)
        readonly property string reservedNames: d.names(p => p.reserved === true)
        readonly property string listedNames: d.names(p => p.official === true && p.listedByLogos === true)
        readonly property string officialNames: d.names(p => p.official === true && p.listedByLogos !== true)
        readonly property string revokedNames: d.names(p => p.revoked === true && !p.reserved && !p.builtIn
                                                            && !p.backendTaken)
        readonly property string backendTakenNames: d.names(p => p.backendTaken === true)
        // Not refused, so no line above names them: nobody signed them, or
        // their signer couldn't be read.
        readonly property string unsignedNames: d.names(p => p.status === "unsigned" && d.otherwiseUnnamed(p))
        readonly property string uncheckedNames: d.names(p => p.status === "unknown" && d.otherwiseUnnamed(p))
        // Signed by someone else than the copy they replace, or replacing one
        // nobody signed.
        readonly property var replaced: d.packages.filter(p => !!p.replaces || p.replacesUnverified === true)
        // Whom "Trust & install" would trust, when it is offered.
        readonly property var trusting: root.trust.canTrust === true && !d.blocked ? (root.trust.trust || {}) : null

        function names(test) {
            return d.packages.filter(test).map(p => p.name).join(", ")
        }

        function otherwiseUnnamed(p) {
            return !p.official && !p.builtIn && !p.reserved && !p.backendTaken && !p.checkFailed
                && !p.revoked && !p.replaces && p.replacesUnverified !== true
        }

        function fill(template, values) {
            return template.replace(/%([1-9])/g, (match, n) => n <= values.length ? values[n - 1] : match)
        }

        function describe(publisher) {
            const key = publisher.fingerprint || qsTr("unreadable")
            const signed = (publisher.packages || []).join(", ")
            if (publisher.impersonates)
                return d.fill(qsTr("Claims to be “%1”, but its key (%2) is not %1's: %3"),
                              [publisher.impersonates, key, signed])
            const name = publisher.name ? d.fill(qsTr("“%1”"), [publisher.name]) : qsTr("Unnamed publisher")
            return d.fill(qsTr("%1 · key %2 · %3"), [name, key, signed])
        }
    }

    LogosText {
        objectName: "installTrust.checking"
        visible: d.pending
        Layout.fillWidth: true
        text: qsTr("Checking who signed this…")
        font.pixelSize: Theme.typography.secondaryText
        color: Theme.palette.textSecondary
    }

    LogosNotice {
        objectName: "installTrust.warning"
        Layout.fillWidth: true
        shown: !d.pending && d.needsPrompt
        severity: d.blocked || d.replaced.length > 0 || d.publishers.some(p => p.impersonates)
                  ? LogosNotice.Error : LogosNotice.Warning
        // With no untrusted publisher here, the title says what is wrong instead.
        title: d.blocked ? qsTr("This can't be installed.")
             : d.replaced.length > 0 ? qsTr("Something here changes who signed it.")
             : d.publishers.length === 0 && d.unsignedNames.length > 0 ? qsTr("Something here isn't signed.")
             : d.publishers.length === 0 && d.uncheckedNames.length > 0 ? qsTr("Couldn't check who signed something here.")
             : qsTr("Not everything here is from a publisher you trust.")
        message: {
            const lines = []
            if (!d.blocked)
                lines.push(qsTr("Install only if you trust its source."))
            if (d.trusting) {
                const whom = d.trusting.name ? d.fill(qsTr("“%1”"), [d.trusting.name])
                                             : d.fill(qsTr("key %1"), [d.trusting.fingerprint || qsTr("unreadable")])
                lines.push(d.fill(qsTr("Trusting %1 lets what it signs install without asking from now on."), [whom]))
            }
            for (let i = 0; i < d.publishers.length; ++i)
                lines.push(d.describe(d.publishers[i]))
            if (d.unsignedNames.length > 0)
                lines.push(d.fill(qsTr("Not signed: %1"), [d.unsignedNames]))
            if (d.uncheckedNames.length > 0)
                lines.push(d.fill(qsTr("Couldn't check who signed it: %1"), [d.uncheckedNames]))
            for (let i = 0; i < d.replaced.length; ++i)
                lines.push(d.replaced[i].replaces
                           ? d.fill(qsTr("%1 is not signed by %2, who signed the version you have."),
                                    [d.replaced[i].name, d.replaced[i].replaces])
                           : d.fill(qsTr("%1: the version you have isn't signed, so this may not be from the same publisher."),
                                    [d.replaced[i].name]))
            if (d.builtInNames.length > 0)
                lines.push(d.fill(qsTr("Comes with Basecamp and updates only with it: %1"), [d.builtInNames]))
            if (d.reservedNames.length > 0)
                lines.push(d.fill(qsTr("Comes with Basecamp, so only Logos can update it: %1"), [d.reservedNames]))
            if (d.listedNames.length > 0)
                lines.push(d.fill(qsTr("In Logos's catalogue, but Logos hasn't signed this release yet: %1"),
                                  [d.listedNames]))
            if (d.officialNames.length > 0)
                lines.push(d.fill(qsTr("Uses the name of a Logos package but isn't signed by Logos: %1"),
                                  [d.officialNames]))
            if (d.backendTakenNames.length > 0)
                lines.push(d.fill(qsTr("Another installed package has the name its backend needs: %1"),
                                  [d.backendTakenNames]))
            if (d.checkFailedNames.length > 0)
                lines.push(d.fill(qsTr("Couldn't check who signed it, so it can't be installed. Try again: %1"),
                                  [d.checkFailedNames]))
            if (d.revokedNames.length > 0)
                lines.push(d.fill(qsTr("Signed with an old Logos key that's no longer valid: %1"), [d.revokedNames]))
            if (d.invalidNames.length > 0)
                lines.push(d.fill(qsTr("Damaged, or the signature doesn't hold: %1"), [d.invalidNames]))
            return lines.join("\n")
        }
    }
}
