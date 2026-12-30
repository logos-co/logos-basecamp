import QtQuick

import Logos.Theme

// On an app that waits for the person's answer (CONSENT-PROMPT.md §2.4). It is in the corner that BrokenAppMarker leaves free, and has a
// rim, since the button behind it can be of the same colour.
Rectangle {
    objectName: "sidebar.marker.waiting"
    width: 12
    height: 12
    radius: width / 2
    color: Theme.palette.accentOrange
    border.color: Theme.palette.background
    border.width: 2
}
