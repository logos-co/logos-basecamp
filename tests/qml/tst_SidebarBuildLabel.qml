import QtQuick
import QtTest

import "../../src/Basecamp/Sidebar"

// The line below the sidebar: a package says its version and nothing about how it was built, and our own build says that it is one.
TestCase {
    id: root
    name: "SidebarBuildLabel"

    Component { id: label; BuildLabel { width: 70 } }

    function test_theText_data() {
        return [{tag: "package", more: {version: "0.5.0", packaged: true}, text: "0.5.0"},
                {tag: "package without a version", more: {packaged: true}, text: ""},
                {tag: "our own", more: {version: "0.0.0-dev"}, text: "0.0.0-dev · Development build"},
                {tag: "our own without a version", more: {}, text: "Development build"},
                {tag: "an app's own host", more: {version: "0.0.0-dev", standalone: true}, text: "0.0.0-dev · Development build · Standalone"},
                {tag: "without a node", more: {version: "0.5.0", packaged: true, mocked: true}, text: "0.5.0 (Mocked)"}]
    }
    function test_theText(data) {
        compare(createTemporaryObject(label, root, data.more).text, data.text)
    }

    function test_noWordIsCut() {
        const item = createTemporaryObject(label, root, {version: "0.0.0-dev"})
        compare(item.positionToRectangle(item.text.indexOf("Development")).y,
                item.positionToRectangle(item.text.indexOf("Development") + "Development".length).y)
    }
}
