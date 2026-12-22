import QtQuick
import QtQuick.Controls
import QtTest

import Logos.Theme
import Basecamp.Backend 1.0

// Directory import, not `import Basecamp.Shell` — see tst_IntentInstallDialog.
import "../../shell-common/Basecamp/Shell"

// The confirmations Basecamp shows before a change, in a window as wide as a
// desktop's but short, as a window tiled to half the screen is: the dialog
// keeps to the window, its buttons stay in it, and a body taller than the room
// left scrolls. Centred by hand, they kept their full height, ran off the
// bottom with their buttons, and had nothing to scroll.
TestCase {
    id: testCase
    name: "DialogsInAShortWindow"
    width: 900
    height: 360
    // Input reaches nothing in an invisible TestCase, the default.
    visible: true
    when: windowShown

    Component { id: confirmationComp; ConfirmationDialog {} }
    Component { id: uninstallComp; UninstallDialog {} }

    // Enough rows that the install gate is taller than the window.
    function changes() {
        const rows = []
        for (let i = 0; i < 8; ++i)
            rows.push({ name: "module_" + i, action: "install", toVersion: "1." + i + ".0",
                        repository: "Logos Official" })
        rows.push({ name: "storage_module", action: "upgrade", fromVersion: "0.2.0", toVersion: "0.3.0",
                    repository: "Logos Official", closes: ["storage_module"] })
        rows.push({ name: "libp2p", displayName: "libp2p Network", optional: true, version: "1.1.1",
                    action: "install", description: "Libp2p network protocol",
                    versions: [{ manifest: { version: "1.1.1" }, rootHash: "aa", action: "install" }] })
        return rows
    }

    function open(mode) {
        let dlg
        if (mode === "uninstall") {
            dlg = createTemporaryObject(uninstallComp, testCase)
            const batch = []
            for (let i = 0; i < 12; ++i) batch.push("module_" + i)
            dlg.openWithPlan({ kind: "packages", batch: batch })
        } else {
            dlg = createTemporaryObject(confirmationComp, testCase)
            if (mode === "installGate")
                dlg.openWithInstallGate("forumer", "0.3.0", changes(), "app_manager_ui", true)
            else
                dlg.openWithUpgrade("forumer", "0.3.0", 0, ["chat_ui"], ["chat_ui", "storage_ui"],
                                    changes(), "app_manager_ui", true)
        }
        tryCompare(dlg, "opened", true)
        waitForRendering(testCase)
        return dlg
    }

    function test_it_keeps_to_the_window_data() {
        return ["installGate", "upgradeCascade", "uninstall"].map(mode => ({ tag: mode, mode: mode }))
    }

    function test_it_keeps_to_the_window(data) {
        const dlg = open(data.mode)
        verify(!dlg.sheet, "a desktop-wide window gets a dialog, not a sheet")
        compare(dlg.width, 560)
        const top = dlg.parent.mapToItem(testCase, 0, dlg.y).y
        verify(top >= 0, "its top is at " + top)
        verify(top + dlg.height <= testCase.height + 0.5,
               "its bottom is at " + (top + dlg.height) + " in a window " + testCase.height + " high")
        // Its buttons are in the window, every one of them.
        const footerBottom = dlg.footer.mapToItem(testCase, 0, dlg.footer.height).y
        verify(footerBottom <= testCase.height + 0.5, "the buttons end at " + footerBottom)
    }

    // The install gate is taller than the window: its body scrolls, by the
    // wheel too, and the buttons stay where they are.
    function test_a_tall_body_scrolls_by_the_wheel() {
        const dlg = open("installGate")
        const scroller = dlg.scrollViewItem
        verify(scroller.contentHeight > scroller.height,
               "the body is " + scroller.contentHeight + " high in " + scroller.height)
        const flick = scroller.contentItem
        compare(flick.contentY, 0)
        const confirm = findChild(dlg.footer, "confirmationDialog.installGate.confirm")
        const buttonY = confirm.mapToItem(testCase, 0, 0).y
        // Over the sentence at the top, not a list of its own that scrolls.
        mouseWheel(scroller, scroller.width / 2, 8, 0, -120)
        tryVerify(() => flick.contentY > 0, 2000, "the wheel scrolls the body")
        compare(confirm.mapToItem(testCase, 0, 0).y, buttonY)
    }

    // In a window tall enough it is as before: 560 wide, its whole height,
    // nothing to scroll.
    function test_in_a_tall_window_nothing_scrolls() {
        testCase.height = 1400
        try {
            const dlg = open("installGate")
            compare(dlg.width, 560)
            compare(dlg.height, dlg.implicitHeight)
            verify(dlg.scrollViewItem.contentHeight <= dlg.scrollViewItem.height + 0.5)
        } finally {
            testCase.height = 360
        }
    }
}
