import QtQuick
import QtQuick.Controls
import Logos.Controls
import Logos.Theme

// Shared chrome for the two intent consent prompts.
//
// Exists because both were carrying an identical header override and the same
// geometry. The header is the reason: LogosDialog titles at 14px
// bold, which is right for an incidental dialog and reads as an afterthought on
// a prompt asking the user to hand one app a capability. ConfirmationDialog —
// the shell's other "are you sure" surface — titles at panelTitleText bold, and
// these belong with that.
//
// Escape only. An outside click must not answer a question an app is blocked on.
LogosDialog {
    id: root

    header: LogosText {
        text: root.title
        color: Theme.palette.text
        font.pixelSize: Theme.typography.panelTitleText
        font.weight: Theme.typography.weightBold
        leftPadding: Theme.spacing.large
        topPadding: Theme.spacing.large
        rightPadding: Theme.spacing.large
        bottomPadding: Theme.spacing.small
        wrapMode: Text.Wrap
        visible: root.title.length > 0
    }

    // Placed by LogosDialog, not centred by hand: a dialog that places itself
    // is capped to its parent's height and scrolls its body between a fixed
    // title and footer. One with anchors.centerIn keeps its full height, so in
    // a short window it ran off the bottom, actions and all, with nothing to
    // scroll.
    preferredWidth: 480
    closePolicy: Popup.CloseOnEscape
}
