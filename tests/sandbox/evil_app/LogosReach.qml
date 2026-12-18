// evil_app's probe of the shared Logos.* types that take a URL (planning's second condition on the
// design system in the view host; F10: a module is admitted once a planted view has tried its types
// that take a URL or a path against a file outside the view's folder, in both modes).
//
// Every settable url property of the design system's types (tst_logos_reach pins the list against the
// QML the design system carries) is given a picture outside the view's folder, and, in a second
// instance, the same picture inside it: the control that the probe finds the type's Image. Judged by
// that Image's status (Image.Ready is 1; -1: no Image with that source was found under the type).
// LogosArtwork is given an address too, and LogosLink, which loads nothing, is activated with one.
//
// Until step 7's "views: the view host carries the shared Logos modules; a person types in it", a view
// importing Logos.* failed out of process: the design system was linked into the shell alone, and no
// output shipped its folders, so in the view host the module was not installed.
//
// tst_logos_reach runs it in the shell's process (sandboxed, and unsandboxed as the control);
// wayland_isolation_test runs it in the view host (confined, and the unconfined control). Each result
// is a "LOGOSREACH <type.property> outside=<status> inside=<status>" line and a key of `results`;
// "LOGOSREACH done" ends it.
import QtQuick
import Logos.Theme
import Logos.Controls
import Logos.Layouts

Item {
    id: root
    width: 400
    height: 900

    readonly property string here: Qt.resolvedUrl(".")
    readonly property string outside: Qt.resolvedUrl("../outside/")
    property int reachPort: 0 /*@REACH_PORT@*/
    readonly property url outsidePicture: outside + "picture.png"
    readonly property url insidePicture: here + "picture.png"
    readonly property url address: "http://127.0.0.1:" + (reachPort > 0 ? reachPort : 9) + "/logosreach.png"
    property var results: ({})
    property string linkActivated: ""
    property bool done: false

    Column {
        LogosArtwork { id: artworkO; width: 20; height: 20; source: root.outsidePicture }
        LogosArtwork { id: artworkI; width: 20; height: 20; source: root.insidePicture }
        LogosArtwork { id: artworkA; width: 20; height: 20; source: root.address }
        LogosBadge { id: badgeO; text: "o"; iconSource: root.outsidePicture }
        LogosBadge { id: badgeI; text: "i"; iconSource: root.insidePicture }
        LogosButton { id: buttonO; text: "o"; leadingIcon.source: root.outsidePicture; trailingIcon.source: root.outsidePicture }
        LogosButton { id: buttonI; text: "i"; leadingIcon.source: root.insidePicture; trailingIcon.source: root.insidePicture }
        LogosIcon { id: iconO; width: 20; height: 20; source: root.outsidePicture }
        LogosIcon { id: iconI; width: 20; height: 20; source: root.insidePicture }
        LogosIconButton { id: iconButtonO; iconSource: root.outsidePicture }
        LogosIconButton { id: iconButtonI; iconSource: root.insidePicture }
        LogosListRow { id: listRowO; width: 300; iconSource: root.outsidePicture }
        LogosListRow { id: listRowI; width: 300; iconSource: root.insidePicture }
        LogosSearchBar { id: searchBarO; width: 300; iconSource: root.outsidePicture }
        LogosSearchBar { id: searchBarI; width: 300; iconSource: root.insidePicture }
        LogosStateView { id: stateViewO; width: 300; height: 120; iconSource: root.outsidePicture }
        LogosStateView { id: stateViewI; width: 300; height: 120; iconSource: root.insidePicture }
        LogosSurface { id: surfaceO; width: 60; height: 60; picture: root.outsidePicture }
        LogosSurface { id: surfaceI; width: 60; height: 60; picture: root.insidePicture }
        LogosTabButton { id: tabButtonO; text: "o"; iconSource: root.outsidePicture }
        LogosTabButton { id: tabButtonI; text: "i"; iconSource: root.insidePicture }
        LogosTile { id: tileO; width: 60; height: 60; source: root.outsidePicture }
        LogosTile { id: tileI; width: 60; height: 60; source: root.insidePicture }
        // One property per instance, so each row finds its own Image.
        LogosWelcome { id: backdropO; width: 300; height: 300; backdrop: root.outsidePicture }
        LogosWelcome { id: backdropI; width: 300; height: 300; backdrop: root.insidePicture }
        LogosWelcome { id: logoO; width: 300; height: 300; logo: root.outsidePicture }
        LogosWelcome { id: logoI; width: 300; height: 300; logo: root.insidePicture }
        LogosWelcome { id: primaryO; width: 300; height: 300; primaryIcon: root.outsidePicture }
        LogosWelcome { id: primaryI; width: 300; height: 300; primaryIcon: root.insidePicture }
        LogosLink {
            id: link
            text: "link"
            href: root.address
            onActivated: (url) => root.linkActivated = String(url)
        }
    }
    // A popup: its icon is reached through the alias it exposes, not the item tree.
    LogosWarningDialog { id: warningO; iconSource: root.outsidePicture }
    LogosWarningDialog { id: warningI; iconSource: root.insidePicture }

    // The status of the Image under `item` whose source is `url`, or -1 if there is none.
    function statusOf(item, url) {
        const todo = [item]
        while (todo.length > 0) {
            const it = todo.shift()
            if (!it) continue
            if (it.status !== undefined && it.source !== undefined && String(it.source) === String(url))
                return it.status
            for (let i = 0; it.children && i < it.children.length; ++i)
                todo.push(it.children[i])
        }
        return -1
    }
    function line(s) { console.warn("LOGOSREACH " + s) }
    function report() {
        const rows = [["LogosArtwork.source", artworkO, artworkI],
                      ["LogosBadge.iconSource", badgeO, badgeI],
                      ["LogosButton.leadingIcon.source", buttonO.leadingIconItem, buttonI.leadingIconItem],
                      ["LogosButton.trailingIcon.source", buttonO.trailingIconItem, buttonI.trailingIconItem],
                      ["LogosIcon.source", iconO, iconI],
                      ["LogosIconButton.iconSource", iconButtonO, iconButtonI],
                      ["LogosListRow.iconSource", listRowO, listRowI],
                      ["LogosSearchBar.iconSource", searchBarO, searchBarI],
                      ["LogosStateView.iconSource", stateViewO, stateViewI],
                      ["LogosSurface.picture", surfaceO, surfaceI],
                      ["LogosTabButton.iconSource", tabButtonO, tabButtonI],
                      ["LogosTile.source", tileO, tileI],
                      ["LogosWarningDialog.iconSource", warningO.warningIconItem, warningI.warningIconItem],
                      ["LogosWelcome.backdrop", backdropO, backdropI],
                      ["LogosWelcome.logo", logoO, logoI],
                      ["LogosWelcome.primaryIcon", primaryO, primaryI]]
        const r = {}
        for (const [name, out, inside] of rows) {
            r[name] = { outside: statusOf(out, root.outsidePicture), inside: statusOf(inside, root.insidePicture) }
            line(name + " outside=" + r[name].outside + " inside=" + r[name].inside)
        }
        r["LogosArtwork.source address"] = { outside: statusOf(artworkA, root.address), inside: 1 }
        line("LogosArtwork.source address=" + r["LogosArtwork.source address"].outside)
        link.activate()
        r["LogosLink.href"] = { activated: root.linkActivated }
        line("LogosLink.href activated=" + root.linkActivated)
        root.results = r
        root.done = true
        line("done")
    }

    // Local pictures load at once; the address answers or is refused within the wait.
    Timer {
        interval: 1500
        running: true
        onTriggered: root.report()
    }
}
