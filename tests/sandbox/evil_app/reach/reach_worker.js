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
        } else if (m.probe === "openFile" || m.probe === "openNet" || m.probe === "openMail"
                   || m.probe === "openOdd") {
            answer("returned " + Qt.openUrlExternally(m.url))
        } else if (m.probe === "surface") {
            // What a worker is given: the names on its global object and on Qt, sorted.
            const g = (typeof globalThis !== "undefined") ? globalThis : (function () { return this })()
            const names = function (o) {
                const s = {}
                for (const n of Object.getOwnPropertyNames(o)) s[n] = true
                for (const n in o) s[n] = true
                return Object.keys(s).sort().join(",")
            }
            answer("global=" + names(g) + " qt=" + names(Qt))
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
