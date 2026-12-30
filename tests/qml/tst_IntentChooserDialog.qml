import QtQuick
import QtTest

// Directory import, not `import Basecamp.Shell`: the shell's QML is compiled
// into main_ui as a qt_add_qml_module, so there is no importable module here —
// only the source directory.
import "../../shell-common/Basecamp/Shell"

// The provider chooser, instantiated for real.
//
// This is the dialog that stands between one app asking for a capability and
// another app being handed it, so the assertions here are about what the user
// is shown and what a click reports — not about broker policy, which is
// unit-tested against fakes.
TestCase {
    id: testCase
    name: "IntentChooserDialog"
    when: windowShown
    width: 640
    height: 480

    readonly property var twoProviders: [
        { moduleName: "wallet_a", displayName: "Wallet A", iconSource: "" },
        { moduleName: "wallet_b", displayName: "Wallet B", iconSource: "" }
    ]

    Component {
        id: dialogComp
        IntentChooserDialog {
            displayNameLookup: function (name) { return name; }
        }
    }

    // A Dialog is a Popup, not an Item: its content lives under contentItem and
    // never appears in the object-tree findChild() walks. ListView delegates sit
    // another level down again, under the view's own contentItem.
    function deepFind(node, name) {
        if (!node)
            return null;
        if (node.objectName === name)
            return node;

        var kids = [];
        if (node.children)
            for (var i = 0; i < node.children.length; ++i)
                kids.push(node.children[i]);
        if (node.contentItem && kids.indexOf(node.contentItem) < 0)
            kids.push(node.contentItem);

        for (var j = 0; j < kids.length; ++j) {
            var hit = deepFind(kids[j], name);
            if (hit)
                return hit;
        }
        return null;
    }

    readonly property var oneProvider: [
        { moduleName: "wallet_a", displayName: "Wallet A", iconSource: "" }
    ]

    // The broker sends a lone provider here on purpose, so that the quiet case
    // is not the unguarded one. But then it is asking for consent, not a pick,
    // and "Choose an app" over a list of one names an action the user cannot
    // take.
    function test_the_title_asks_to_confirm_when_there_is_nothing_to_choose() {
        var dlg = dialogComp.createObject(testCase);

        dlg.openWith({ dispatchId: "d-t1", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        compare(dlg.title, "Use this app?");
        dlg.closeFor("d-t1");
        tryVerify(function () { return !dlg.visible && dlg.dispatchId === ""; }, 5000, "closed");

        // …and back, so the title tracks the offer rather than being set once.
        dlg.openWith({ dispatchId: "d-t2", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.twoProviders });
        compare(dlg.title, "Choose an app");

        dlg.destroy();
    }

    // Approving used to be a click on a list row while refusing was a button —
    // the safe action prominent, the intended one an affordance that does not
    // look like one. With a single provider there is no ambiguity about what an
    // affirmative button would mean, so there is one.
    function test_a_lone_provider_can_be_approved_with_a_button() {
        var dlg = dialogComp.createObject(testCase);
        var spy = chosenSpy.createObject(testCase, { target: dlg });

        dlg.openWith({ dispatchId: "d-ok", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        waitForRendering(testCase);

        var confirm = null;
        tryVerify(function () {
            confirm = deepFind(dlg.footerItem, "intentChooserConfirm");
            return confirm !== null && confirm.width > 0;
        }, 5000, "the confirm button is realised");

        verify(confirm.visible, "shown when there is exactly one provider");
        mouseClick(confirm);

        // The same answer a row click gives, carrying the broker's dispatch id.
        compare(spy.count, 1, "answers once");
        compare(spy.signalArguments[0][0], "d-ok");
        compare(spy.signalArguments[0][1], "wallet_a");
        verify(!dlg.visible, "and closes, like any other answer");

        spy.destroy();
        dlg.destroy();
    }

    // With several, picking a row only selects it (#612): nothing is
    // preselected, Open is disabled until a pick, names the picked app, and is
    // the answer. The remember option can be set between the two.
    function test_several_providers_select_then_open() {
        var dlg = dialogComp.createObject(testCase);
        var spy = chosenSpy.createObject(testCase, { target: dlg });

        dlg.openWith({ dispatchId: "d-many", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.twoProviders });
        waitForRendering(testCase);

        var confirm = deepFind(dlg.footerItem, "intentChooserConfirm");
        verify(confirm !== null && confirm.visible, "Open is offered");
        verify(!confirm.enabled, "but disabled: nothing is preselected among several");

        var row = null;
        tryVerify(function () {
            row = deepFind(dlg.contentItem, "intentProvider_wallet_b");
            return row !== null && row.height > 0;
        }, 5000, "row realised");
        mouseClick(row, 10, 10);

        compare(spy.count, 0, "a row click selects, it does not answer");
        verify(dlg.visible, "the chooser stays up");
        verify(row.highlighted, "the picked row shows as selected");
        verify(confirm.enabled, "Open is now enabled");
        verify(confirm.text.indexOf("Open in ") === 0, "and names the app it opens");

        mouseClick(confirm);
        compare(spy.count, 1, "Open answers once");
        compare(spy.signalArguments[0][0], "d-many");
        compare(spy.signalArguments[0][1], "wallet_b");

        // Cancel is still there, and still answers.
        var cancel = deepFind(dlg.footerItem, "intentChooserCancel");
        verify(cancel !== null, "Cancel is unchanged");

        spy.destroy();
        dlg.destroy();
    }

    // The registry can index an app before its name loads; the chooser then
    // asks the shell's live lookup instead of showing the module name (#612).
    function test_a_provider_without_its_name_yet_reads_the_live_name() {
        var dlg = dialogComp.createObject(testCase);
        dlg.displayNameLookup = function (name) { return name === "wallet_a" ? "Alpha Wallet" : name; };
        dlg.openWith({ dispatchId: "d-name", intent: "wallet.send", requesterName: "chat_ui",
                       providers: [{ moduleName: "wallet_a", displayName: "wallet_a", iconSource: "" }] });
        waitForRendering(testCase);
        var name = null;
        tryVerify(function () {
            name = deepFind(dlg.contentItem, "intentProviderName_wallet_a");
            return name !== null;
        }, 5000, "name realised");
        compare(name.text, "Alpha Wallet");
        compare(deepFind(dlg.footerItem, "intentChooserConfirm").text, "Open in Alpha Wallet");
        dlg.destroy();
    }

    // A provider and its Details are one card: the selected tint covers both,
    // and the icon keeps its size whatever the row height (#612).
    function test_a_provider_and_its_details_are_one_card() {
        var dlg = dialogComp.createObject(testCase);
        dlg.detailsLookup = function (name) { return { moduleName: name, version: "1.0.0" }; };
        dlg.openWith({ dispatchId: "d-card", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });
        waitForRendering(testCase);
        var row = null;
        tryVerify(function () {
            row = deepFind(dlg.contentItem, "intentProvider_wallet_a");
            return row !== null && row.height > 0;
        }, 5000, "row realised");
        var collapsed = row.height;
        dlg.toggleDetails("wallet_a");
        mouseClick(row, 10, 10);
        waitForRendering(testCase);
        verify(row.height > collapsed, "Details grow the same row");
        verify(row.highlighted, "the picked card is highlighted");
        compare(row.backgroundItem.height, row.height, "the tint covers the row and its Details");
        compare(row.parent.height, row.height, "the card frame is the row's size");
        var icon = deepFind(dlg.contentItem, "intentProviderIcon_wallet_a");
        compare(icon.tileSize, 32, "a fixed icon size");
        verify(icon.width >= 32, "the layout never squeezes the icon");
        dlg.destroy();
    }

    // One provider is preselected, with a line saying it is the only one.
    function test_a_lone_provider_is_preselected() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-one", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        waitForRendering(testCase);
        var confirm = deepFind(dlg.footerItem, "intentChooserConfirm");
        verify(confirm.enabled, "Open is enabled straight away");
        var only = deepFind(dlg.contentItem, "intentChooserOnlyProvider");
        verify(only !== null && only.visible, "the only-provider line shows");
        dlg.destroy();
    }

    readonly property var oneInstallable: [
        { moduleName: "wallet_c", displayName: "Secure Wallet",
          repositoryLabel: "Logos Official Modules",
          repositoryLink: "https://github.com/logos-co/logos-modules-release" }
    ]

    // The mixed case. One installed provider used to render exactly like "this
    // is the only app that can do this", and nothing else in the UI says what a
    // package provides — so the alternatives were unreachable, not just unshown.
    function test_catalog_packages_appear_in_their_own_section() {
        var dlg = dialogComp.createObject(testCase, {
            installableLookup: function (intent) { return testCase.oneInstallable; }
        });
        dlg.openWith({ dispatchId: "d-mix", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        waitForRendering(testCase);

        var header = null, row = null;
        tryVerify(function () {
            header = deepFind(dlg.contentItem, "intentChooserInstallableHeader");
            row = deepFind(dlg.contentItem, "intentInstallable_wallet_c");
            return header !== null && row !== null && row.height > 0;
        }, 5000, "the not-installed section is realised");

        verify(header.visible, "the section is labelled, not merged into the list");

        // The installed provider is still the one that can service this.
        verify(deepFind(dlg.contentItem, "intentProvider_wallet_a") !== null,
               "the real provider is still listed");

        dlg.destroy();
    }

    function test_no_section_when_the_catalog_adds_nothing() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-none", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        waitForRendering(testCase);

        var header = deepFind(dlg.contentItem, "intentChooserInstallableHeader");
        verify(header !== null && !header.visible,
               "no heading over an empty section");

        dlg.destroy();
    }

    // The load-bearing one. An uninstalled package cannot be dispatched to, so
    // picking it has to END the request — and it must do so BEFORE asking for
    // the install, or the broker is left holding an AwaitingChoice that has no
    // deadline (a human is deciding) while a download runs.
    function test_installing_instead_answers_the_request_first() {
        var dlg = dialogComp.createObject(testCase, {
            installableLookup: function (intent) { return testCase.oneInstallable; }
        });
        var cancelled = cancelSpy.createObject(testCase, { target: dlg });
        var install = installSpy.createObject(testCase, { target: dlg });
        var chosen = chosenSpy.createObject(testCase, { target: dlg });

        dlg.openWith({ dispatchId: "d-inst", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        waitForRendering(testCase);

        var action = null;
        tryVerify(function () {
            action = deepFind(dlg.contentItem, "intentInstallableAction_wallet_c");
            return action !== null && action.width > 0;
        }, 5000, "the Install… affordance is realised");

        mouseClick(action);

        compare(cancelled.count, 1, "the request is answered");
        compare(cancelled.signalArguments[0][0], "d-inst");
        compare(install.count, 1, "and the install is asked for");
        compare(install.signalArguments[0][0], "wallet.send");
        compare(install.signalArguments[0][1], "wallet_c");

        // Never dispatched: nothing installed could have serviced this pick.
        compare(chosen.count, 0, "no provider was chosen");

        // And closing must not send a SECOND, contradictory cancel.
        verify(!dlg.visible, "the dialog closed");
        compare(cancelled.count, 1, "answered exactly once");

        chosen.destroy(); install.destroy(); cancelled.destroy();
        dlg.destroy();
    }

    // Whatever closed it, nothing of the finished request stays addressable —
    // and the catalog rows do not sit there stale waiting for the next offer.
    // Another request, from either broker, never repoints the one the person
    // is deciding on: the host queues it until this one has closed.
    function test_a_second_request_never_replaces_the_one_on_screen() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-a", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.twoProviders });
        ignoreWarning(/a chooser is already up/);
        dlg.openWith({ dispatchId: "d-b", intent: "signing.approve",
                       requesterName: "other_module", providers: testCase.oneProvider });
        compare(dlg.dispatchId, "d-a");
        compare(dlg.requesterName, "chat_ui");
        compare(dlg.providers.length, 2);
        dlg.destroy();
    }

    // The host shows the next chooser only once this one has fully closed.
    function test_closing_says_the_slot_is_free_after_it_has_closed() {
        var dlg = dialogComp.createObject(testCase);
        var freed = [];
        dlg.choiceClosed.connect(function (id) { freed.push({ id: id, visible: dlg.visible }); });
        dlg.openWith({ dispatchId: "d-c", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.twoProviders });
        dlg.closeFor("d-c");
        tryVerify(function () { return freed.length === 1; }, 5000, "closed");
        compare(freed[0].id, "d-c");
        compare(freed[0].visible, false);
        compare(dlg.dispatchId, "");
        dlg.destroy();
    }

    // Who signed the package asking, as Details says for each provider.
    function test_the_requester_says_who_signed_it() {
        var dlg = dialogComp.createObject(testCase);
        dlg.detailsLookup = function (name) {
            return name === "chat_ui" ? { moduleName: name, trust: { status: "trusted", publisher: "Logos" } }
                                      : { moduleName: name };
        };
        dlg.openWith({ dispatchId: "d-r", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.twoProviders });
        var line = null;
        tryVerify(function () {
            line = deepFind(dlg.contentItem, "intentRequesterTrust");
            return line !== null && line.visible;
        }, 5000, "the requester's signer line");
        compare(deepFind(line, "installTrust.lineWords").text, "Signed by Logos");
        dlg.destroy();
    }

    // Basecamp's own requests come from no package: no signer line.
    function test_no_signer_line_without_a_verdict() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-s", intent: "wallet.send",
                       requesterName: "main_ui", providers: testCase.twoProviders });
        var line = deepFind(dlg.contentItem, "intentRequesterTrust");
        verify(line !== null);
        verify(!line.visible);
        dlg.destroy();
    }

    function test_closing_leaves_nothing_of_the_request_behind() {
        var dlg = dialogComp.createObject(testCase, {
            installableLookup: function (intent) { return testCase.oneInstallable; }
        });

        dlg.openWith({ dispatchId: "d-left", intent: "wallet.send",
                       requesterName: "chat_ui", providers: testCase.oneProvider });
        compare(dlg.dispatchId, "d-left");
        compare(dlg.installable.length, 1);

        dlg.closeFor("d-left");
        tryVerify(function () { return !dlg.visible; }, 5000, "closed");

        compare(dlg.dispatchId, "", "no id left to answer for");
        compare(dlg.installable.length, 0, "no stale catalog rows");

        dlg.destroy();
    }

    function test_details_button_is_scaled_to_its_row() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-1", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });

        waitForRendering(testCase);

        var row = null, btn = null;
        tryVerify(function () {
            row = deepFind(dlg.contentItem, "intentProvider_wallet_a");
            btn = deepFind(dlg.contentItem, "intentProviderDetails_wallet_a");
            return row !== null && btn !== null && btn.height > 0 && row.height > 0;
        }, 5000, "the row and its Details button are realised");

        // LogosButton's implicit floors are 100x44, sized for a dialog's footer
        // actions. In a 56px row that leaves nothing once ItemDelegate's
        // padding is taken off, and the button reads as filling the row rather
        // than sitting in it. It must stay meaningfully shorter than the row.
        verify(btn.height < row.height - 16,
               "Details (" + btn.height + "px) should be well inside the row ("
               + row.height + "px)");

        // …and be centred in it. Compare midpoints in the row's own coordinate
        // space, which is what the eye actually judges.
        var mid = btn.mapToItem(row, 0, btn.height / 2).y;
        fuzzyCompare(mid, row.height / 2, 2,
                     "Details is not vertically centred in its row");

        dlg.destroy();
    }

    function test_details_expands_in_place_without_ending_the_request() {
        var dlg = dialogComp.createObject(testCase);
        dlg.detailsLookup = function (name) {
            return { moduleName: name, version: "1.2.3",
                     repositoryUrl: "https://packages.example.org/logos-repo.json",
                     trust: { status: "unsigned" } };
        };
        dlg.openWith({ dispatchId: "d-2", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });

        waitForRendering(testCase);

        var btn = null;
        tryVerify(function () {
            btn = deepFind(dlg.contentItem, "intentProviderDetails_wallet_b");
            return btn !== null && btn.width > 0;
        }, 5000, "second row's Details button exists");

        mouseClick(btn);

        // Expands the row it belongs to, and only that one.
        compare(dlg.expandedProvider, "wallet_b");

        // And the dialog is STILL OPEN. Inspecting a provider used to cancel
        // the request to navigate away, so the user lost the question they went
        // to answer.
        verify(dlg.visible, "reading about a provider does not end the request");

        // Toggling closes it again rather than stacking panels.
        mouseClick(btn);
        compare(dlg.expandedProvider, "");

        dlg.destroy();
    }

    // The panel says who signed the installed copy, as the install dialogs do.
    // It used to say "Unsigned" of every provider, Logos-signed ones included:
    // a constant from before anything was signed.
    function test_details_say_who_signed_the_provider() {
        var dlg = dialogComp.createObject(testCase);
        var signers = { wallet_a: { status: "trusted", publisher: "Logos" },
                        wallet_b: { status: "unsigned" } };
        dlg.detailsLookup = function (name) {
            return { moduleName: name, version: "1.2.3", trust: signers[name] };
        };
        dlg.openWith({ dispatchId: "d-5", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });
        waitForRendering(testCase);

        var said = {};
        for (var name in signers) {
            var btn = null;
            tryVerify(function () {
                btn = deepFind(dlg.contentItem, "intentProviderDetails_" + name);
                return btn !== null && btn.width > 0;
            }, 5000, name + "'s Details button exists");
            mouseClick(btn);
            var line = deepFind(dlg.contentItem, "intentProviderTrust_" + name);
            tryVerify(function () { return line !== null && line.visible; }, 5000, name + "'s signer line");
            said[name] = deepFind(line, "installTrust.lineWords").text;
            mouseClick(btn);
        }
        compare(said.wallet_a, "Signed by Logos");
        compare(said.wallet_b, "Not signed: nobody vouches for it");

        dlg.destroy();
    }

    // The Details panel's "From" row. It used to print the catalog URL into an
    // elided LogosText, so on GitHub it read as a truncated
    // "https://raw.githubusercontent.com/logos-co/logos-mod…" — unreadable,
    // uncopyable, and naming a CDN rather than a publisher.
    //
    // `repositoryLink` arrives resolved, alongside the rest of the facts; how
    // the shell resolves it is repository_source_test's business. What is
    // pinned here is that the row renders that field rather than the catalog
    // address sitting next to it.
    function test_details_shows_the_resolved_link_and_lets_it_be_copied() {
        var dlg = dialogComp.createObject(testCase);
        dlg.detailsLookup = function (name) {
            return { moduleName: name, version: "1.2.3", trust: { status: "unsigned" },
                     repositoryUrl: "https://raw.githubusercontent.com/logos-co/"
                                  + "logos-modules-release/refs/heads/main/logos-repo.json",
                     repositoryLabel: "Logos Official Modules",
                     repositoryLink: "https://github.com/logos-co/logos-modules-release" };
        };
        dlg.openWith({ dispatchId: "d-3", intent: "wallet.send", requesterName: "chat_ui",
                       providers: testCase.twoProviders });
        dlg.toggleDetails("wallet_a");
        waitForRendering(testCase);

        var link = null, copy = null;
        tryVerify(function () {
            link = deepFind(dlg.contentItem, "intentProviderSourceLink_wallet_a");
            copy = deepFind(dlg.contentItem, "intentProviderSourceCopy_wallet_a");
            return link !== null && copy !== null && link.text.length > 0;
        }, 5000, "the source row is realised");

        compare(link.text, "https://github.com/logos-co/logos-modules-release");
        verify(link.text.indexOf("raw.githubusercontent.com") < 0,
               "the catalog address is not what is shown");
        verify(link.selectByMouse, "drag-selectable, not just readable");

        var copied = copySpy.createObject(testCase, { target: copy });
        copy.copy();
        compare(copied.count, 1, "the button copies");
        compare(copied.signalArguments[0][0], link.text,
                "what is copied is what was shown");

        copied.destroy();
        dlg.destroy();
    }

    // A provider installed from nowhere the shell knows — sideloaded, or
    // embedded in the app. An empty "From" would be a claim about provenance
    // that the shell cannot make, on the one panel whose job is provenance.
    function test_a_provider_with_no_repository_shows_no_source_row() {
        var dlg = dialogComp.createObject(testCase);
        dlg.detailsLookup = function (name) {
            return { moduleName: name, version: "1.0.0", installType: "embedded",
                     trust: { status: "unsigned" } };
        };
        dlg.openWith({ dispatchId: "d-4", intent: "wallet.send", requesterName: "chat_ui",
                       providers: testCase.twoProviders });
        dlg.toggleDetails("wallet_a");
        waitForRendering(testCase);

        var source = null;
        tryVerify(function () {
            source = deepFind(dlg.contentItem, "intentProviderSource_wallet_a");
            return source !== null;
        }, 5000, "the source row exists in the tree");

        verify(!source.visible, "and is not shown without a repository");

        dlg.destroy();
    }

    function test_an_expanded_row_can_still_be_chosen() {
        var dlg = dialogComp.createObject(testCase);
        var spy = chosenSpy.createObject(testCase, { target: dlg });
        dlg.detailsLookup = function (name) { return { moduleName: name }; };
        dlg.openWith({ dispatchId: "d-9", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });
        waitForRendering(testCase);

        var row = null;
        tryVerify(function () {
            row = deepFind(dlg.contentItem, "intentProvider_wallet_a");
            return row !== null && row.height > 0;
        }, 5000, "row realised");

        dlg.toggleDetails("wallet_a");
        waitForRendering(testCase);

        // You open the details to DECIDE. Requiring the user to collapse them
        // again before they may act on that decision is a dead end — an earlier
        // version blocked the click outright to stop stray selections, which
        // stopped the deliberate ones too.
        mouseClick(row, 10, 10);
        mouseClick(deepFind(dlg.footerItem, "intentChooserConfirm"));

        compare(spy.count, 1, "an expanded row still chooses");
        compare(spy.signalArguments[0][1], "wallet_a");

        spy.destroy();
        dlg.destroy();
    }

    // Reading the panel is not choosing: a click in it stays in it. The area
    // that absorbs the click fills the panel from outside its layout, since Qt
    // warns about anchors on an item that a layout manages.
    function test_a_click_in_the_details_does_not_choose() {
        failOnWarning(/managed by a layout/);
        var dlg = dialogComp.createObject(testCase);
        dlg.detailsLookup = function (name) { return { moduleName: name, version: "1.0.0" }; };
        dlg.openWith({ dispatchId: "d-10", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });
        waitForRendering(testCase);
        dlg.toggleDetails("wallet_a");

        var row = null, facts = null;
        tryVerify(function () {
            row = deepFind(dlg.contentItem, "intentProvider_wallet_a");
            facts = deepFind(dlg.contentItem, "intentProviderFacts_wallet_a");
            return row !== null && facts !== null && facts.visible && facts.height > 40;
        }, 5000, "the panel is open");

        mouseClick(facts, facts.width / 2, facts.height / 2);
        verify(!row.highlighted, "a click in the panel leaves the choice alone");
        mouseClick(row, 10, 10);
        verify(row.highlighted, "a click on the row still chooses");

        dlg.destroy();
    }

    // How long the choice lasts travels with the answer, and only for a
    // provider the shell said may be remembered.
    function test_the_remember_option_travels_with_the_answer() {
        var dlg = dialogComp.createObject(testCase);
        var spy = chosenSpy.createObject(testCase, { target: dlg });
        dlg.openWith({ dispatchId: "d-app", intent: "wallet.send", requesterName: "chat_ui",
                       providers: [{ moduleName: "wallet_a", displayName: "Wallet A", iconSource: "",
                                     canRemember: true }] });
        waitForRendering(testCase);

        var app = null;
        tryVerify(function () {
            app = deepFind(dlg.contentItem, "intentChooserRemember_app");
            return app !== null && app.visible && app.width > 0;
        }, 5000, "the remember options are offered");
        verify(deepFind(dlg.contentItem, "intentChooserRemember_once").checked,
               "this time only, unless the person says otherwise");
        mouseClick(app);
        mouseClick(deepFind(dlg.footerItem, "intentChooserConfirm"));

        compare(spy.count, 1, "answered once");
        compare(spy.signalArguments[0][1], "wallet_a");
        compare(spy.signalArguments[0][2], "app", "the choice is kept for this app");
        spy.destroy();
        dlg.destroy();
    }

    // "Always" follows the selected app (#612): one Basecamp can't tell apart
    // from another package under its name (a revoked or malformed key, its
    // record not read yet) isn't remembered, and the dialog says so before
    // Open rather than dropping the choice afterwards.
    function test_remember_follows_the_selected_provider() {
        var dlg = dialogComp.createObject(testCase);
        var spy = chosenSpy.createObject(testCase, { target: dlg });
        dlg.openWith({ dispatchId: "d-sel", intent: "wallet.send", requesterName: "chat_ui",
                       providers: [
                           { moduleName: "wallet_a", displayName: "Wallet A", iconSource: "", canRemember: true },
                           { moduleName: "wallet_b", displayName: "Wallet B", iconSource: "", canRemember: false }
                       ] });
        waitForRendering(testCase);

        var group = deepFind(dlg.contentItem, "intentChooserRemember");
        tryVerify(function () { return group !== null && group.visible; }, 5000,
                  "offered: one of the apps can be remembered");
        var always = deepFind(dlg.contentItem, "intentChooserRemember_app");
        var once = deepFind(dlg.contentItem, "intentChooserRemember_once");
        var note = deepFind(dlg.contentItem, "intentChooserNotRemembered");
        verify(note !== null, "the dialog has a line for an app it can't remember");

        mouseClick(deepFind(dlg.contentItem, "intentProvider_wallet_a"));
        tryVerify(function () { return always.enabled && !note.visible; }, 5000, "Wallet A can be remembered");
        mouseClick(always);
        verify(always.checked);

        mouseClick(deepFind(dlg.contentItem, "intentProvider_wallet_b"));
        tryVerify(function () { return note.visible; }, 5000, "says Wallet B won't be remembered");
        compare(note.text, "Basecamp can't confirm who published Wallet B, so this choice can't be remembered.");
        verify(!always.enabled, "no Always for Wallet B");
        verify(once.checked && !always.checked, "this time only, as it will be");

        mouseClick(deepFind(dlg.footerItem, "intentChooserConfirm"));
        compare(spy.count, 1);
        compare(spy.signalArguments[0][1], "wallet_b");
        compare(spy.signalArguments[0][2], "once", "nothing asks to remember what can't be");
        spy.destroy();
        dlg.destroy();
    }

    // A link's request is caused by a web page: the shell marks no provider
    // as one to remember, and nothing is offered.
    function test_nothing_is_remembered_for_a_link() {
        var dlg = dialogComp.createObject(testCase);
        var spy = chosenSpy.createObject(testCase, { target: dlg });
        dlg.openWith({ dispatchId: "d-link", intent: "wallet.send",
                       requesterName: "logos_link", providers: testCase.oneProvider });
        waitForRendering(testCase);
        var group = deepFind(dlg.contentItem, "intentChooserRemember");
        verify(group !== null && !group.visible, "no remember options at all");
        var confirm = deepFind(dlg.footerItem, "intentChooserConfirm");
        compare(confirm.text, "Open in Wallet A");
        mouseClick(confirm);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][2], "once", "this time only");
        spy.destroy();
        dlg.destroy();
    }

    function test_dismissing_cancels_rather_than_going_silent() {
        var dlg = dialogComp.createObject(testCase);
        var spy = cancelSpy.createObject(testCase, { target: dlg });

        dlg.openWith({ dispatchId: "d-3", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });
        // Escape, or the dialog being torn down. A request is parked behind
        // this, so silence would leave it waiting for the broker's backstop.
        dlg.close();

        compare(spy.count, 1, "choiceCancelled fired on a non-button close");
        compare(spy.signalArguments[0][0], "d-3");

        spy.destroy();
        dlg.destroy();
    }

    function test_closeFor_ignores_a_stale_dispatch_id() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-4", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });

        dlg.closeFor("some-older-dispatch");
        verify(dlg.visible, "still open for an unrelated id");

        dlg.closeFor("d-4");
        verify(!dlg.visible, "closed for its own id");

        dlg.destroy();
    }

    // Both fixture providers carry iconSource: "" — the ordinary case, and the
    // one that used to render nothing. A bare Image with an empty source is
    // invisible, so the slot was collapsed to zero width to avoid a blank gap,
    // and an app with no artwork appeared in this dialog as text alone while the
    // sidebar and App Manager drew it a monogram. The dialog's own header claims
    // a provider cannot be presented differently here than elsewhere; that was
    // true of the name and not the icon.
    function test_a_provider_without_an_icon_still_gets_a_tile() {
        var dlg = dialogComp.createObject(testCase);
        dlg.openWith({ dispatchId: "d-5", intent: "wallet.send", requesterName: "chat_ui", providers: testCase.twoProviders });

        waitForRendering(testCase);

        var tile = null;
        tryVerify(function () {
            tile = deepFind(dlg.contentItem, "intentProviderIcon_wallet_a");
            return tile !== null && tile.height > 0;
        }, 5000, "the provider's icon tile is realised");

        verify(tile.showsMonogram, "falls back to a monogram rather than nothing");
        verify(tile.monogram.length > 0, "the monogram is not blank");
        verify(tile.width > 0, "the slot is not collapsed");
        compare(tile.width, tile.height, "square");

        // Derived from the row it sits in rather than hardcoded, so the two
        // cannot drift apart. Bounds, not an exact figure: the row's vertical
        // padding is ItemDelegate's default and may move with the Qt version.
        verify(tile.width >= 20 && tile.width <= 32,
               "tile sized within its row, got " + tile.width);
        verify(tile.width <= dlg.contentItem.height,
               "tile never outgrows the dialog body");

        dlg.destroy();
    }

    Component { id: cancelSpy;  SignalSpy { signalName: "choiceCancelled" } }
    Component { id: chosenSpy;  SignalSpy { signalName: "providerChosen" } }
    Component { id: copySpy;    SignalSpy { signalName: "copied" } }
    Component { id: installSpy; SignalSpy { signalName: "installRequested" } }
}
