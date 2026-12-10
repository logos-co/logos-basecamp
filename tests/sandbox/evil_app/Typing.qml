// A view a person types into, in the confined view host (wayland_isolation_test, subtest G). It
// imports two of the shared Logos modules (Logos.Theme, Logos.Controls), which the host carries in
// its own resources, and reports each change of its text with the code points, so a dead-key
// sequence shows what it composed.
import QtQuick
import Logos.Theme
import Logos.Controls

Rectangle {
    width: 400
    height: 200
    color: Theme.palette.backgroundSecondary

    LogosText {
        id: label
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        text: "type here"
    }

    TextInput {
        id: input
        anchors.centerIn: parent
        width: 300
        height: 40
        focus: true
        Keys.onPressed: (event) => {
            console.log("TYPING key=" + event.key + " text=" + JSON.stringify(event.text) + " active=" + input.activeFocus);
            event.accepted = false;
        }
        onTextChanged: {
            const codes = [];
            for (const c of text) codes.push(c.codePointAt(0));
            console.log("TYPING text=" + JSON.stringify(text) + " codes=" + codes.join(","));
        }
    }

    Component.onCompleted: {
        input.forceActiveFocus();
        console.log("TYPING ready logos=" + (label.text === "type here" && Theme.spacing.small > 0));
    }
}
