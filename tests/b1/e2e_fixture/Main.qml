import QtQuick 2.15
import Logos.View 1.0
import Logos.ViewKit 1.0

Rectangle {
    id: root
    width: 320
    height: 200
    color: "#1f77b4"

    property string replyText: "waiting"

    function runPing() {
        if (!Backend.ready) return;
        Backend.ping({ echo: "form-a" }).then(function(res) {
            if (res && res.reply) {
                root.replyText = res.reply;
                console.log("B1_PROBE_PONG:" + res.reply);
            }
        });
    }

    Connections {
        target: Backend
        function onReadyChanged() {
            if (Backend.ready) root.runPing();
        }
    }

    Component.onCompleted: {
        if (Backend.ready) root.runPing();
    }

    Column {
        anchors.centerIn: parent
        spacing: 8

        Text {
            text: "B1 Probe: " + root.replyText
            color: "#ffffff"
        }

        ViewTextField {
            width: 220
            placeholderText: "Sandboxed Q5 input"
        }
    }
}
