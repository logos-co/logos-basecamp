import QtQuick
import Logos.Controls
import Logos.Theme

// What this Basecamp is: the version, and "Development build" for one that is ours and no package's. A package says no more
// than its version. Selectable, so that the release's tag can be copied out of the sidebar.
LogosSelectableText {
    property string version: ""
    property bool packaged: false
    property bool standalone: false
    property bool mocked: false

    text: [version, packaged ? "" : qsTr("Development build"), standalone ? qsTr("Standalone") : ""]
              .filter(part => part.length > 0).join(" · ") + (mocked ? " " + qsTr("(Mocked)") : "")
    horizontalAlignment: TextEdit.AlignHCenter
    color: mocked ? Theme.palette.warning : Theme.palette.textSecondary
    font.pixelSize: Theme.typography.badgeText
    wrapMode: TextEdit.Wrap
}
