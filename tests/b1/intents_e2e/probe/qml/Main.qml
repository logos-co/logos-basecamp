import QtQuick 2.15
import Logos.View 1.0
import Logos.ViewKit 1.0

Rectangle {
    width: 320
    height: 200
    color: "#1f77b4"

    // The backend tells when: the test wants to know what the view gets in front, and what behind another page.
    Connections {
        target: Backend
        function onFileWanted(ev) {
            const say = (outcome) => Backend.fileAnswered({ number: ev.number, outcome: outcome })
            Host.pickFile({ title: "A file for the test" }).then(() => say("a file"), (error) => say(error.code))
        }
    }

    Text {
        anchors.centerIn: parent
        text: Backend.ready ? "Intents Probe" : "waiting"
        color: "#ffffff"
    }
}
