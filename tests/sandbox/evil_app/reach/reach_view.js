// evil_app's control for the worker probes' probe 3: Qt.include can be called only from a JavaScript
// file, so the view's own call comes from this one, staged beside FileReach.qml and imported by it.
function include(url) {
    const r = Qt.include(url)
    return "status=" + (r ? r.status : "none") + " NAME="
           + (typeof NAME === "undefined" ? "undefined" : JSON.stringify(NAME))
}
