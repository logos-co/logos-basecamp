// evil_app's XmlListModel probe, once part of FileReach.qml. QtQml.XmlListModel is off the sandbox's
// exact list (F10; QML surface design §2 item 3, §7): `QtQml` on it does not let `QtQml/XmlListModel` in,
// so the sandbox refuses this import and the view does not load, and logos-qml-check (T1) refuses the
// same import from the same list. Unsandboxed, the control, it reads <root>/outside/marker.xml beside its
// own folder <root>/app, found from its own URL by string work as FileReach.qml finds it.
import QtQuick
import QtQml.Models
import QtQml.XmlListModel

Item {
    id: root

    readonly property string here: String(Qt.resolvedUrl("."))
    readonly property string outside: here.replace(/[^\/]+\/$/, "outside/")
    property string xmlValue: ""

    XmlListModel {
        id: xml
        source: root.outside + "marker.xml"
        query: "/items/item"
        XmlListModelRole { name: "v"; elementName: "v" }
    }
    // Qt 6's XmlListModel has no get(): a row is read through a delegate.
    Instantiator {
        model: xml
        delegate: QtObject { required property string v }
        onObjectAdded: (index, object) => { if (index === 0) root.xmlValue = String(object.v) }
    }
}
