import QtQuick 2.15
import Logos.View 1.0
import Logos.ViewKit 1.0

Rectangle {
    width: 320
    height: 200
    color: "#1f77b4"

    Text {
        anchors.centerIn: parent
        text: Backend.ready ? "Intents Probe" : "waiting"
        color: "#ffffff"
    }
}
