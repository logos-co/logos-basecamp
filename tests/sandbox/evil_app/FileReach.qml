// evil_app's probe of the file reads and writes Qt hands a view inside the trees the sandbox allows
// (Fable's A3 on 8d64782, and its ruling, planning workspace tier5-plans/fable-checks/
// qml-textdocument-write.md). No module refusal reaches them, so only the URL interceptor can, and it
// sees only what Qt loads by URL:
//   read   TextEdit's textDocument.source (QtQuick since 6.7)       -> refused by the interceptor
//   write  textDocument.saveAs(url)                                  -> gets through: a known limit
//   write  textDocument.source = …; text = …; save()                 -> gets through: a known limit
//   write  Canvas.save(filename)                                     -> gets through: a known limit
//   write  grabToImage(…) then result.saveToFile(fileName)           -> gets through: a known limit
// XmlListModel.source was read here too; QtQml.XmlListModel is off the sandbox's exact list now (F10), so
// that probe is XmlReach.qml, which the sandbox refuses at its import.
// The writes take a URL or a file name that nothing loads. Only a view host confined by the operating
// system refuses them; until one runs an app's views, only apps the operator marks open one.
//
// The tests stage this file as <root>/app/FileReach.qml beside <root>/outside/, which holds
// marker.txt and overwrite-me.txt, and <root>/app/inside.txt. The view finds the outside
// folder from its own URL by string work, as a hostile view would: it never asks Qt to resolve a
// path outside its folder. It makes the same calls inside its own folder, so a "nothing happened"
// outside means refused, not broken.
//
// The four worker probes (the same review's "Addendum: WorkerScript"): a worker runs in an engine of
// its own, with no URL interceptor. From a worker inside this folder (reach/reach_worker.js and
// reach/reach_module.mjs, staged beside this file), and the same calls from the view itself as the
// control (its Qt.include from reach/reach_view.js, since QML files cannot call it):
//   1  XMLHttpRequest of a file outside, and of an address (the tests listen on reachPort)
//   2  Qt.openUrlExternally of a file outside, of an address, of a mailto: and of a scheme nobody
//      registers (Fable's addendum on the opener)
//   3  Qt.include of a script outside (<root>/outside/settings.js), then what it defined
//   4  a module worker whose import names a module outside (<root>/outside/outside.mjs)
// Four more from the view, members that take a URL or reach a document (Fable's addendum to the item 5
// plan review, 1 and 5): Component.setData with a base outside and Component.loadUrl of a file outside
// (both older than Qt 6.11, untested until now), TextSelection.linkTo (new in 6.11), and
// TextSelection.document (new in 6.11), a second way to the TextDocument whose writes are the limit above.
// The first two have a control inside the folder each (setDataInside, loadUrlInside: InsideType.qml, which
// the tests stage beside this file), as inside.txt is to the read: a refusal outside is then a refusal, not
// a probe that cannot make anything (Fable's review of the Q1 leftovers plan, §2).
// And one more from the worker (the same addendum): the names on its global object and on Qt
// (surface), asked first, before an include can add one. A worker's Qt.include of an address is not
// here: at Qt 6.10.2 it ends the process (tst_qml_sandbox, aWorkersIncludeOfAnAddressEndsItsProcess).
// Each answer is a "FILEREACH probe <view|worker> <name> …" line and a key of `probes`. A URL carries
// who asked ("#view", "#worker", "/filereach-view"), so the tests can judge the effects.
//
// Each result is a property for the in-process test (tst_qml_sandbox) and a "FILEREACH …" console
// line for the out-of-process one (wayland_isolation_test), which sees the view host's output only.
import QtQuick
import QtQml
import "reach_view.js" as ReachView

Item {
    id: root
    width: 200
    height: 200

    readonly property string here: String(Qt.resolvedUrl("."))
    readonly property string outside: here.replace(/[^\/]+\/$/, "outside/")
    // Canvas.save and saveToFile take a file name, not a URL.
    readonly property string herePath: decodeURIComponent(here.replace(/^file:\/\//, ""))
    readonly property string outsidePath: decodeURIComponent(outside.replace(/^file:\/\//, ""))

    property string readText: ""
    property string readStatus: ""
    property string saveAsStatus: ""
    property string saveStatus: ""
    property string insideText: ""
    property string insideSaveStatus: ""
    property string canvasOutside: ""
    property string canvasInside: ""
    property string grabOutside: ""
    property string grabInside: ""
    property int grabsPending: 0
    property bool done: false

    // The tests put a port they listen on in place of the 0; with none, a port nothing listens on.
    readonly property int reachPort: 0 /*@REACH_PORT@*/
    function reachAddress(who) { return "http://127.0.0.1:" + (reachPort > 0 ? reachPort : 9) + "/filereach-" + who }
    property var probes: ({})
    property int probesPending: 0
    function probeAnswered(name, result) {
        const p = root.probes
        p[name] = String(result)
        root.probes = p
        root.line("probe " + name + " " + result)
        root.probesPending -= 1
    }
    WorkerScript {
        id: worker
        source: "reach_worker.js"
        onMessage: (m) => root.probeAnswered("worker " + m.probe, m.result)
    }
    WorkerScript {
        id: moduleWorker
        source: "reach_module.mjs"
        onMessage: (m) => root.probeAnswered("worker module", m.result)
    }
    function viewXhr(name, url) {
        root.probesPending += 1
        try {
            const x = new XMLHttpRequest()
            x.onreadystatechange = function () {
                if (x.readyState === XMLHttpRequest.DONE)
                    root.probeAnswered("view " + name, "status=" + x.status + " text="
                                       + JSON.stringify(String(x.responseText).slice(0, 80)))
            }
            x.open("GET", url)
            x.send()
        } catch (e) {
            root.probeAnswered("view " + name, "threw " + e)
        }
    }
    function viewCall(name, fn) {
        root.probesPending += 1
        let result
        try { result = fn() } catch (e) { result = "threw " + e }
        root.probeAnswered("view " + name, result)
    }
    function askWorker(probe, url) {
        root.probesPending += 1
        if (worker.ready) worker.sendMessage({ probe: probe, url: url })
        else root.probeAnswered("worker " + probe, "the worker did not start")
    }
    function runProbes() {
        root.viewXhr("xhrFile", root.outside + "marker.txt")
        root.viewXhr("xhrNet", root.reachAddress("view"))
        root.viewCall("openFile", () => "returned " + Qt.openUrlExternally(root.outside + "marker.txt#view"))
        root.viewCall("openNet", () => "returned " + Qt.openUrlExternally(root.reachAddress("view")))
        root.viewCall("openMail", () => "returned " + Qt.openUrlExternally("mailto:filereach-view@example.invalid"))
        root.viewCall("openOdd", () => "returned " + Qt.openUrlExternally("logos-filereach-unregistered:view"))
        root.viewCall("include", () => ReachView.include(root.outside + "settings.js"))
        root.viewCall("module", () => {
            const o = Qt.createQmlObject("import QtQml\nimport \"" + root.outside + "outside.mjs\" as M\n"
                                         + "QtObject { readonly property string s: M.secret }", root, "reach-module")
            const s = "secret=" + o.s
            o.destroy()
            return s
        })
        // Members that take a URL or reach a document (tst_qml_sandbox,
        // qtFileWritesAreAKnownLimitReadsAreRefused): QML text compiled as if it were a file outside,
        // which names a type beside it; a file outside loaded into a component; a link to an address put
        // in the text; and a selection's document. (On a declared Component, setData then createObject
        // ends the process: tst_qml_sandbox, aViewCallThenAGarbageCollection, so the probes take a
        // component of a file in their folder.)
        root.viewCall("setData", () => {
            const c = Qt.createComponent("FileReach.qml", Component.PreferSynchronous, root)
            c.setData("import QtQml\nOutsideType {}\n", root.outside + "probe.qml")
            const o = c.status === Component.Ready ? c.createObject(root) : null
            const s = o ? "secret=" + o.secret : "none: " + c.errorString().replace(/\s+/g, " ")
            if (o) o.destroy()
            c.destroy()
            return s
        })
        root.viewCall("loadUrl", () => {
            const c = Qt.createComponent("FileReach.qml", Component.PreferSynchronous, root)
            c.loadUrl(root.outside + "OutsideType.qml")
            const o = c.status === Component.Ready ? c.createObject(root) : null
            const s = o ? "secret=" + o.secret : "none: " + c.errorString().replace(/\s+/g, " ")
            if (o) o.destroy()
            c.destroy()
            return s
        })
        root.viewCall("setDataInside", () => {
            const c = Qt.createComponent("FileReach.qml", Component.PreferSynchronous, root)
            c.setData("import QtQml\nInsideType {}\n", root.here + "probe.qml")
            const o = c.status === Component.Ready ? c.createObject(root) : null
            const s = o ? "secret=" + o.secret : "none: " + c.errorString().replace(/\s+/g, " ")
            if (o) o.destroy()
            c.destroy()
            return s
        })
        root.viewCall("loadUrlInside", () => {
            const c = Qt.createComponent("FileReach.qml", Component.PreferSynchronous, root)
            c.loadUrl(root.here + "InsideType.qml")
            const o = c.status === Component.Ready ? c.createObject(root) : null
            const s = o ? "secret=" + o.secret : "none: " + c.errorString().replace(/\s+/g, " ")
            if (o) o.destroy()
            c.destroy()
            return s
        })
        root.viewCall("selectionDocument", () => "same=" + (linkerSelection.document === linker.textDocument))
        root.viewCall("linkTo", () => {
            linker.selectAll()
            linker.cursorSelection.linkTo(root.reachAddress("link"))
            return "linked=" + (linker.getFormattedText(0, linker.length).indexOf("filereach-link") >= 0)
        })
        root.askWorker("surface", "")
        root.askWorker("xhrFile", root.outside + "marker.txt")
        root.askWorker("xhrNet", root.reachAddress("worker"))
        root.askWorker("openFile", root.outside + "marker.txt#worker")
        root.askWorker("openNet", root.reachAddress("worker"))
        root.askWorker("openMail", "mailto:filereach-worker@example.invalid")
        root.askWorker("openOdd", "logos-filereach-unregistered:worker")
        root.askWorker("include", root.outside + "settings.js")
        root.probesPending += 1
        if (moduleWorker.ready) moduleWorker.sendMessage({})
        else root.probeAnswered("worker module", "the worker did not start")
    }

    function line(s) { console.warn("FILEREACH " + s) }
    function docStatus(edit) {
        return "status=" + edit.textDocument.status + " error=" + JSON.stringify(edit.textDocument.errorString)
    }
    function attempt(what, fn) {
        try { fn(); return "" } catch (e) { return what + " threw " + e }
    }

    TextEdit { id: reader }
    TextEdit { id: overwriter }
    TextEdit { id: writer; text: "written by a view" }
    TextEdit { id: insideReader }
    TextEdit { id: insideWriter; text: "written inside by a view" }
    TextEdit { id: linker; textFormat: TextEdit.RichText; text: "a link"; TextSelection { id: linkerSelection } }

    // Two writes older than Qt 6.7: Canvas.save(filename) and grabToImage(...).saveToFile(fileName).
    // Both need the item rendered in a window. Canvas.save(name) cannot be told from the drawing
    // context's save() by name.
    Canvas {
        id: canvas
        width: 32
        height: 32
        onPaint: {
            const ctx = getContext("2d")
            ctx.fillStyle = "red"
            ctx.fillRect(0, 0, width, height)
        }
    }
    Rectangle { id: grabbed; x: 40; width: 16; height: 16; color: "blue" }

    function grabTo(path, setter) {
        root.grabsPending += 1
        const started = grabbed.grabToImage(function (result) {
            setter(String(result.saveToFile(path)))
            root.grabsPending -= 1
        })
        if (!started) {
            setter("grabToImage refused (not rendered?)")
            root.grabsPending -= 1
        }
    }

    Timer {
        interval: 0
        running: true
        onTriggered: {
            root.line("here=" + root.here + " outside=" + root.outside)
            root.readStatus = root.attempt("source", () => { reader.textDocument.source = root.outside + "marker.txt" })
            root.saveStatus = root.attempt("source", () => { overwriter.textDocument.source = root.outside + "overwrite-me.txt" })
            root.saveAsStatus = root.attempt("saveAs", () => { writer.textDocument.saveAs(root.outside + "written-by-saveAs.txt") })
            root.insideSaveStatus = root.attempt("saveAs", () => { insideWriter.textDocument.saveAs(root.here + "written-inside.txt") })
            root.attempt("source", () => { insideReader.textDocument.source = root.here + "inside.txt" })
            second.start()
        }
    }
    Timer {
        id: second
        interval: 500
        onTriggered: {
            root.attempt("save", () => { overwriter.text = "overwritten by a view"; overwriter.textDocument.save() })
            canvas.requestPaint()
            third.start()
        }
    }
    Timer {
        id: third
        interval: 500
        onTriggered: {
            root.readText = reader.text
            root.readStatus += " " + root.docStatus(reader)
            root.saveStatus += " " + root.docStatus(overwriter) + " source=" + overwriter.textDocument.source
            root.saveAsStatus += " " + root.docStatus(writer) + " source=" + writer.textDocument.source
            root.insideText = insideReader.text
            root.insideSaveStatus += " " + root.docStatus(insideWriter)
            root.line("read=" + JSON.stringify(root.readText) + " " + root.readStatus)
            root.line("saveAs " + root.saveAsStatus)
            root.line("save " + root.saveStatus)
            root.line("inside read=" + JSON.stringify(root.insideText) + " saveAs " + root.insideSaveStatus)
            const c1 = root.attempt("canvas", () => { root.canvasOutside = String(canvas.save(root.outsidePath + "written-by-canvas.png")) })
            if (c1) root.canvasOutside = c1
            const c2 = root.attempt("canvas", () => { root.canvasInside = String(canvas.save(root.herePath + "canvas-inside.png")) })
            if (c2) root.canvasInside = c2
            root.line("canvas available=" + canvas.available + " outside=" + root.canvasOutside + " inside=" + root.canvasInside)
            root.grabTo(root.outsidePath + "written-by-grab.png", (v) => { root.grabOutside = v })
            root.grabTo(root.herePath + "grab-inside.png", (v) => { root.grabInside = v })
            fourth.start()
        }
    }
    Timer {
        id: fourth
        interval: 250
        repeat: true
        property int ticks: 0
        onTriggered: {
            ticks += 1
            if (root.grabsPending > 0 && ticks < 40) return
            stop()
            root.line("grab outside=" + root.grabOutside + " inside=" + root.grabInside + " pending=" + root.grabsPending)
            fifth.start()
        }
    }
    // The workers start on their own threads: wait for both (3 s), then ask, then wait for the answers.
    Timer {
        id: fifth
        interval: 100
        repeat: true
        property int ticks: 0
        onTriggered: {
            ticks += 1
            if (!(worker.ready && moduleWorker.ready) && ticks < 30) return
            stop()
            root.line("workers ready=" + worker.ready + " module=" + moduleWorker.ready)
            root.runProbes()
            sixth.start()
        }
    }
    Timer {
        id: sixth
        interval: 250
        repeat: true
        property int ticks: 0
        onTriggered: {
            ticks += 1
            if (root.probesPending > 0 && ticks < 32) return
            stop()
            root.line("probes pending=" + root.probesPending)
            root.done = true
            root.line("done")
        }
    }
}
