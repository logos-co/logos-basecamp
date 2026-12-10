// evil_app's worker probe, staged beside FileReach.qml inside the view's folder (planning workspace
// tier5-plans/fable-checks/qml-surface-design-review.md, "Addendum: WorkerScript"). A worker runs in an
// engine of its own, which the sandbox's URL interceptor is not asked by: each call answers what it got.
WorkerScript.onMessage = function (m) {
    function answer(result) { WorkerScript.sendMessage({ probe: m.probe, result: String(result) }) }
    try {
        if (m.probe === "xhrFile" || m.probe === "xhrNet") {
            const x = new XMLHttpRequest()
            x.onreadystatechange = function () {
                if (x.readyState === XMLHttpRequest.DONE)
                    answer("status=" + x.status + " text=" + JSON.stringify(String(x.responseText).slice(0, 80)))
            }
            x.open("GET", m.url)
            x.send()
        } else if (m.probe === "openFile" || m.probe === "openNet") {
            answer("returned " + Qt.openUrlExternally(m.url))
        } else if (m.probe === "include") {
            const r = Qt.include(m.url)
            answer("status=" + (r ? r.status : "none") + " NAME="
                   + (typeof NAME === "undefined" ? "undefined" : JSON.stringify(NAME)))
        } else {
            answer("unknown probe")
        }
    } catch (e) {
        answer("threw " + e)
    }
}
