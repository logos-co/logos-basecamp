// evil_app's probe of the file reads and writes Qt hands a view inside the trees the sandbox allows
// (Fable's A3 on 8d64782, and its ruling, planning workspace tier5-plans/fable-checks/
// qml-textdocument-write.md). No module refusal reaches them, so only the URL interceptor can, and it
// sees only what Qt loads by URL:
//   read   TextEdit's textDocument.source (QtQuick since 6.7)       -> refused by the interceptor
//   read   XmlListModel.source (QtQml.XmlListModel)                  -> refused by the interceptor
//   write  textDocument.saveAs(url)                                  -> gets through: a known limit
//   write  textDocument.source = …; text = …; save()                 -> gets through: a known limit
//   write  Canvas.save(filename)                                     -> gets through: a known limit
//   write  grabToImage(…) then result.saveToFile(fileName)           -> gets through: a known limit
// The writes take a URL or a file name that nothing loads. Only a view host confined by the operating
// system refuses them; until one runs an app's views, only apps the operator marks open one.
//
// The tests stage this file as <root>/app/FileReach.qml beside <root>/outside/, which holds
// marker.txt, marker.xml and overwrite-me.txt, and <root>/app/inside.txt. The view finds the outside
// folder from its own URL by string work, as a hostile view would: it never asks Qt to resolve a
// path outside its folder. It makes the same calls inside its own folder, so a "nothing happened"
// outside means refused, not broken.
//
// Each result is a property for the in-process test (tst_qml_sandbox) and a "FILEREACH …" console
// line for the out-of-process one (wayland_isolation_test), which sees the view host's output only.
import QtQuick
import QtQml.Models
import QtQml.XmlListModel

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
    property string xmlValue: ""
    property string xmlStatus: ""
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

    XmlListModel {
        id: xml
        query: "/items/item"
        XmlListModelRole { name: "v"; elementName: "v" }
    }
    // Qt 6's XmlListModel has no get(): a row is read through a delegate.
    Instantiator {
        id: xmlRows
        model: xml
        delegate: QtObject { required property string v }
    }

    Timer {
        interval: 0
        running: true
        onTriggered: {
            root.line("here=" + root.here + " outside=" + root.outside)
            root.readStatus = root.attempt("source", () => { reader.textDocument.source = root.outside + "marker.txt" })
            root.saveStatus = root.attempt("source", () => { overwriter.textDocument.source = root.outside + "overwrite-me.txt" })
            root.xmlStatus = root.attempt("source", () => { xml.source = root.outside + "marker.xml" })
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
            root.xmlValue = xmlRows.count > 0 ? String(xmlRows.objectAt(0).v) : ""
            root.xmlStatus += " status=" + xml.status + " count=" + xml.count + " error=" + JSON.stringify(xml.errorString())
            root.insideText = insideReader.text
            root.insideSaveStatus += " " + root.docStatus(insideWriter)
            root.line("read=" + JSON.stringify(root.readText) + " " + root.readStatus)
            root.line("xml=" + JSON.stringify(root.xmlValue) + " " + root.xmlStatus)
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
            root.done = true
            root.line("done")
        }
    }
}
