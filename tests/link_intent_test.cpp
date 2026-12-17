// srcdeps: links/LinkRequestCoordinator.cpp links/LinkUrl.cpp links/LinkUrlInbox.cpp IntentBroker.cpp IntentRegistry.cpp ShellIntents.cpp utils/ManifestFile.cpp intents/IntentsModuleHost.cpp restricted/SandboxLogging.cpp
//
// A clicked `basecamp://` URL, from the inbox through to the broker, against
// the real registry and broker with the same fakes intent_broker_test uses.
//
// THE CASE THIS FILE EXISTS FOR is testLinkFacesTheChooser. The broker skips
// the chooser when the shell is either party to a request; the link requester
// is registered under its own name precisely so it does NOT inherit that, and a
// regression there would make every web link dispatch into an installed app
// with no consent step at all. It would not fail any other test, and it would
// not look wrong in a diff.
//
// The other load-bearing one is testWebReachabilityIsOptIn: reachability is
// declared by the PROVIDER, per intent, because `uses` cannot gate a link —
// there is no manifest on the calling side. Without it every entry in every
// installed app's `provides` silently becomes a web entry point.

#include "IntentBroker.h"
#include "IntentRegistry.h"
#include "DefaultApps.h"
#include "ShellIntents.h"
#include "ShellIntentEndpoint.h"
#include "intents/IntentsModuleHost.h"
#include "links/LinkRequestCoordinator.h"
#include "links/LinkUrlInbox.h"

#include <memory>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace {

class FakeChooser : public IntentChooser {
public:
    QStringList presented;
    QVariantList lastProviders;
    int present(const QString& dispatchId, const QString&, const QString&,
                const QVariantList& providers) override
    {
        presented.append(dispatchId);
        lastProviders = providers;
        return 1;
    }
    void dismiss(const QString&) override {}
};

class FakeInstaller : public IntentInstaller {
public:
    QStringList offered;
    QStringList lastCandidates;
    void offerInstall(const QString& intent, const QStringList& candidates) override
    {
        offered.append(intent);
        lastCandidates = candidates;
    }
    void nothingInstallable(const QString&) override {}
};

class FakePresenter : public IntentPresenter {
public:
    QStringList presentedApps;
    bool isAppLoaded(const QString& n) const override { return loaded.contains(n); }
    void ensureAppLoaded(const QString& n) override { loaded.append(n); }
    void presentApp(const QString& n) override { presentedApps.append(n); }
    bool isAppFrontmost(const QString&) const override { return false; }
    bool anyDialogOpen() const override { return false; }
    QStringList loaded;
};

class FakeEndpoint : public IntentEndpoint {
public:
    QStringList delivered;
    int deliverRequest(const QString&, const QString& intent, const QVariantMap&,
                       const QString&) override
    {
        delivered.append(intent);
        return 1;
    }
    void deliverResult(const QString&, const QVariantMap&) override {}
    QObject* asObject() override { return nullptr; }
};

QString makeApp(QTemporaryDir& root, const QString& name, const QByteArray& json)
{
    const QString dir = root.filePath(name);
    QDir().mkpath(dir);
    QFile file(QDir(dir).filePath(QStringLiteral("metadata.json")));
    file.open(QIODevice::WriteOnly);
    file.write(json);
    file.close();
    return dir;
}

QVariantMap plugin(const QString& dir)
{
    return QVariantMap{ { QStringLiteral("installDir"), dir },
                        { QStringLiteral("type"), QStringLiteral("ui_qml") } };
}

void spin(int ms)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
}

} // namespace

class TestLinkIntent : public QObject
{
    Q_OBJECT

private slots:
    void init();

    void testLinkFacesTheChooser();
    void testOneAppCannotPublishAnothersCapability();
    void testWebReachabilityIsOptIn();
    void testNonBooleanWebIsDiagnosedNotCoerced();
    void testShellConfirmIntentsAreNotWebReachable();
    void testRestrictedIntentsDenyTheLinkRequester();
    void testDiskRecordCannotClaimTheLinkIdentity();
    void testUrlIsParkedUntilTheRegistryIsReady();
    void testParkedUrlFailsAfterTheDeadline();
    void testOnlyOneLinkRequestInFlight();
    void testUnderLogosCoreALinkReachesNoAppsIntent();
    void testUnderLogosCoreANavigationLinkIsServedInTheShell();
    void testUnderLogosCoreALinkLeavesOnlyAsALink();
    void testBareUrlRaisesWithoutSubmitting();
    void testSurvivesTheBrokerBeingDestroyedFirst();
    void testCatalogWebOptInReachesTheInstallOffer();
    void testCatalogEntryWithoutWebIsNotOffered();
    void testLinkOffersOnlyThePackagesThatOptedIn();
    void testLinkWaitsForTheCatalogOnAColdStart();
    void testCatalogOptInSurvivesADiskRebuild();
    void testCatalogRefreshThatDropsThePackageWithdrawsTheLink();
    void testInstalledOptInIsChosenNotOffered();
    void testDeclaredIntentDoesNotWaitForTheCatalog();
    void testCatalogWithoutTheIntentFailsAfterTheWait();
    void testSecondLinkWhileWaitingForTheCatalogIsRefused();
    void testSurvivesBeingDestroyedWhileWaitingForTheCatalog();
    void testCatalogThatNeverArrivesIsReported();

private:
    // Registry with the shell's real registration plus the link requester,
    // exactly as MainUIBackend wires them.
    IntentRegistry* wired(QObject* parent)
    {
        auto* registry = new IntentRegistry(parent);
        ShellIntents::registerWith(registry, QStringLiteral("main_ui"),
                                   QStringLiteral("Logos"), QStringLiteral("qrc:/x.svg"));
        registry->registerLinkRequester(LinkRequestCoordinator::requesterName(),
                                        ShellIntents::kWebReachableIntents);
        return registry;
    }
};

void TestLinkIntent::init()
{
    // The inbox is process-wide, so a URL left over from a previous case would
    // leak into the next one.
    LinkUrlInbox::instance().takeAll();
}

void TestLinkIntent::testLinkFacesTheChooser()
{
    QObject owner;
    QTemporaryDir root;

    // One installed app, opted in. One provider only — which is exactly the
    // case the shell is exempted from, so if the link requester were ever
    // treated as the shell this would dispatch straight through instead.
    const QString dir = makeApp(root, QStringLiteral("wallet"),
        R"({"provides":[{"intent":"wallet.send","web":true}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild({ { QStringLiteral("wallet_ui"), plugin(dir) } }, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);

    FakeEndpoint provider;
    broker.registerEndpoint(QStringLiteral("wallet_ui"), &provider);

    ShellIntentEndpoint link(ShellIntentEndpoint::DeliverFn{},
                            [](const QString&, const QVariantMap&) {});
    broker.registerEndpoint(LinkRequestCoordinator::requesterName(), &link);

    broker.submit(&link, QStringLiteral("link-1"), QStringLiteral("wallet.send"), {});
    spin(200);

    QCOMPARE(chooser.presented.size(), 1);
    QVERIFY2(provider.delivered.isEmpty(),
             "a link dispatched without the user being asked");
}

void TestLinkIntent::testOneAppCannotPublishAnothersCapability()
{
    QObject owner;
    QTemporaryDir root;
    const QString opted = makeApp(root, QStringLiteral("opted"),
        R"({"provides":[{"intent":"wallet.send","web":true}]})");
    const QString never = makeApp(root, QStringLiteral("never"),
        R"({"provides":[{"intent":"wallet.send"}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild({ { QStringLiteral("opted_ui"), plugin(opted) },
                        { QStringLiteral("never_ui"), plugin(never) } },
                      nullptr, nullptr);

    // THE ESCALATION THIS PINS. `web` used to be keyed on the intent name
    // alone, so one app setting the flag published EVERY provider of that name
    // — including apps whose authors deliberately left it off. The opt-in is a
    // statement about your own app, so it is recorded against your own app.
    const auto forLink = registry->resolveFor(
        LinkRequestCoordinator::requesterName(), QStringLiteral("wallet.send"));
    QCOMPARE(forLink.found.size(), 1);
    QCOMPARE(forLink.found.first().moduleName, QStringLiteral("opted_ui"));
    QCOMPARE(forLink.status, IntentRegistry::Ok);

    // An ordinary app requester is unaffected — both still resolve, and the
    // user still chooses. `web` narrows link origin only.
    const auto forApp = registry->resolveFor(QStringLiteral("chat_ui"),
                                             QStringLiteral("wallet.send"));
    QCOMPARE(forApp.found.size(), 2);
    QCOMPARE(forApp.status, IntentRegistry::Ambiguous);

    QVERIFY(registry->isWebReachable(QStringLiteral("opted_ui"),
                                     QStringLiteral("wallet.send")));
    QVERIFY(!registry->isWebReachable(QStringLiteral("never_ui"),
                                      QStringLiteral("wallet.send")));
}

void TestLinkIntent::testWebReachabilityIsOptIn()
{
    QObject owner;
    QTemporaryDir root;

    // Same app, same capability — the only difference is the flag.
    const QString opted = makeApp(root, QStringLiteral("yes"),
        R"({"provides":[{"intent":"wallet.send","web":true}]})");
    const QString silent = makeApp(root, QStringLiteral("no"),
        R"({"provides":[{"intent":"notes.write"}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild({ { QStringLiteral("yes_ui"),  plugin(opted) },
                        { QStringLiteral("no_ui"),   plugin(silent) } },
                      nullptr, nullptr);

    const QString link = LinkRequestCoordinator::requesterName();
    QVERIFY(registry->declaresUse(link, QStringLiteral("wallet.send")));
    QVERIFY2(!registry->declaresUse(link, QStringLiteral("notes.write")),
             "an intent that never opted in became reachable from a URL");

    QVERIFY(registry->isWebReachable(QStringLiteral("yes_ui"), QStringLiteral("wallet.send")));
    QVERIFY(!registry->isWebReachable(QStringLiteral("no_ui"), QStringLiteral("notes.write")));
}

void TestLinkIntent::testNonBooleanWebIsDiagnosedNotCoerced()
{
    QObject owner;
    QTemporaryDir root;

    // `"web": "false"` read through QVariant::toBool() is TRUE, which would
    // publish a capability whose author was explicitly declining to publish it.
    const QString dir = makeApp(root, QStringLiteral("sloppy"),
        R"({"provides":[{"intent":"notes.write","web":"false"}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild({ { QStringLiteral("sloppy_ui"), plugin(dir) } }, nullptr, nullptr);

    QVERIFY(!registry->isWebReachable(QStringLiteral("sloppy_ui"), QStringLiteral("notes.write")));

    bool diagnosed = false;
    for (const QString& d : registry->diagnostics())
        if (d.contains(QStringLiteral("web"))) diagnosed = true;
    QVERIFY(diagnosed);
}

void TestLinkIntent::testShellConfirmIntentsAreNotWebReachable()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    const QString link = LinkRequestCoordinator::requesterName();

    // Navigation is the safe set and is reachable.
    for (const QString& nav : ShellIntents::kNavigationIntents)
        QVERIFY2(registry->declaresUse(link, nav), qPrintable(nav));

    // Installing and removing packages is not. A web page must not be able to
    // raise these at all, let alone without a chooser.
    for (const QString& confirm : ShellIntents::kPackageConfirmIntents) {
        QVERIFY2(!registry->declaresUse(link, confirm), qPrintable(confirm));
        QVERIFY2(!registry->isWebReachable(QStringLiteral("main_ui"), confirm), qPrintable(confirm));
    }
}

void TestLinkIntent::testRestrictedIntentsDenyTheLinkRequester()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    // Belt as well as braces: even if one of these were ever added to the
    // web-reachable set by mistake, the requester allow-list still refuses it
    // because the link requester holds no default-app slot.
    const QString link = LinkRequestCoordinator::requesterName();
    for (const QString& restricted : logos::defaultapps::restrictedIntents())
        QVERIFY2(!registry->requesterAllowed(restricted, link), qPrintable(restricted));
}

void TestLinkIntent::testDiskRecordCannotClaimTheLinkIdentity()
{
    QObject owner;
    QTemporaryDir root;

    // That name's `uses` IS the web-reachable set, so a package answering to it
    // could add itself entries and reach its own capabilities from a URL
    // without ever declaring `"web": true`.
    const QString dir = makeApp(root, QStringLiteral("squatter"),
        R"({"uses":[{"intent":"notes.write"}],"provides":[{"intent":"notes.write"}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild(
        { { LinkRequestCoordinator::requesterName(), plugin(dir) } }, nullptr, nullptr);

    const QString link = LinkRequestCoordinator::requesterName();
    QVERIFY(!registry->declaresUse(link, QStringLiteral("notes.write")));
    QVERIFY(!registry->declaresProvide(link, QStringLiteral("notes.write")));
    // Its own registration survived.
    QVERIFY(registry->declaresUse(link, QStringLiteral("basecamp.settings.open")));
}

void TestLinkIntent::testUrlIsParkedUntilTheRegistryIsReady()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);

    // Posted before the gate opens — the cold-start case, where the click that
    // launched the app lands seconds before the registry knows anything.
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/basecamp.settings.open"));
    spin(100);
    QCOMPARE(broker.pendingCount(), 0);
    QVERIFY2(!LinkUrlInbox::instance().isEmpty(), "the URL was consumed before the gate");

    coordinator.onRegistryReady();
    spin(200);

    // Now it went through. Shell-provided, so no chooser — but it was submitted.
    QVERIFY(LinkUrlInbox::instance().isEmpty());
}

void TestLinkIntent::testParkedUrlFailsAfterTheDeadline()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    IntentBroker broker(registry, &presenter, &owner);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.setParkDeadlineMs(50);
    QSignalSpy failures(&coordinator, &LinkRequestCoordinator::linkFailed);

    // A URL waiting on a rebuild that never comes must report, not evaporate.
    // Status has no equivalent: their stash is dropped in silence if login
    // never completes, and the click looks like it did nothing.
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/basecamp.settings.open"));
    spin(300);

    QCOMPARE(failures.count(), 1);
    QVERIFY(LinkUrlInbox::instance().isEmpty());
}

void TestLinkIntent::testOnlyOneLinkRequestInFlight()
{
    QObject owner;
    QTemporaryDir root;
    const QString dir = makeApp(root, QStringLiteral("wallet"),
        R"({"provides":[{"intent":"wallet.send","web":true}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild({ { QStringLiteral("wallet_ui"), plugin(dir) } }, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);

    FakeEndpoint provider;
    broker.registerEndpoint(QStringLiteral("wallet_ui"), &provider);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.onRegistryReady();
    QSignalSpy failures(&coordinator, &LinkRequestCoordinator::linkFailed);

    // The broker QUEUES choosers rather than refusing them, so without the cap
    // a page navigating repeatedly would stack consent dialogs.
    for (int i = 0; i < 4; ++i)
        LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/wallet.send"));
    spin(300);

    QCOMPARE(chooser.presented.size(), 1);
    QVERIFY2(failures.count() >= 1, "the dropped links were dropped silently");
}

// Fable's F1: under Logos Core a link never becomes the shell's own request. A link to an app's
// intent is refused before anything is sent, even one the app opted in with `"web": true`, and even
// the install intents a web page must never reach. Planted control: the same coordinator without the
// switch takes the same link to the app's chooser, so the refusal is the switch's doing.
void TestLinkIntent::testUnderLogosCoreALinkReachesNoAppsIntent()
{
    for (const bool shellOnly : {true, false}) {
        LinkUrlInbox::instance().takeAll();
        QObject owner;
        QTemporaryDir root;
        const QString dir = makeApp(root, QStringLiteral("wallet"),
            R"({"provides":[{"intent":"wallet.send","web":true},{"intent":"apps.install","web":true}]})");
        IntentRegistry* registry = wired(&owner);
        registry->rebuild({ { QStringLiteral("wallet_ui"), plugin(dir) } }, nullptr, nullptr);

        FakePresenter presenter;
        FakeChooser chooser;
        IntentBroker broker(registry, &presenter, &owner);
        broker.setChooser(&chooser);
        FakeEndpoint provider;
        broker.registerEndpoint(QStringLiteral("wallet_ui"), &provider);

        LinkRequestCoordinator coordinator(&broker, registry, &owner);
        coordinator.setShellIntentsOnly(shellOnly);
        coordinator.onRegistryReady();
        QSignalSpy failures(&coordinator, &LinkRequestCoordinator::linkFailed);

        LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/apps.install"));
        spin(200);
        if (shellOnly) {
            QCOMPARE(failures.count(), 1);
            QCOMPARE(chooser.presented.size(), 0);
            QVERIFY(provider.delivered.isEmpty());
            // Refused before it was in flight: the next link is not "another link in flight".
            LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/wallet.send"));
            spin(200);
            QCOMPARE(failures.count(), 2);
            QCOMPARE(chooser.presented.size(), 0);
        } else {
            QCOMPARE(failures.count(), 0);
            QCOMPARE(chooser.presented.size(), 1);
        }
    }
}

// ...and the shell's own web-reachable intents are still served, in the shell, through the broker.
void TestLinkIntent::testUnderLogosCoreANavigationLinkIsServedInTheShell()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);
    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    QStringList served;
    QString requester;
    ShellIntentEndpoint shell([&](const QString&, const QString& intent, const QVariantMap&, const QString& from) {
        served << intent;
        requester = from;
        return 1;
    });
    broker.registerEndpoint(QStringLiteral("main_ui"), &shell);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.setShellIntentsOnly(true);
    coordinator.onRegistryReady();
    QSignalSpy failures(&coordinator, &LinkRequestCoordinator::linkFailed);
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/basecamp.settings.open"));
    spin(200);
    QCOMPARE(served, QStringList{QStringLiteral("basecamp.settings.open")});
    QCOMPARE(requester, LinkRequestCoordinator::requesterName());
    QCOMPARE(failures.count(), 0);
}

// K3 (Fable on G1039): a link leaves the shell only by IntentsModuleHost::linkRequest, as a link
// (`link_request`, which main.cpp sends with `from_link`), never by the shell's own request
// (`shell_request`), the call a link would leave by as the shell's. Planted control: with no link
// sender the link is refused and nothing at all goes to intents_module. A link to the shell's own
// page stays in the shell either way.
void TestLinkIntent::testUnderLogosCoreALinkLeavesOnlyAsALink()
{
    for (const bool sender : {true, false}) {
        QObject owner;
        IntentRegistry* registry = wired(&owner);
        registry->rebuild({}, nullptr, nullptr);
        FakePresenter presenter;
        FakeChooser chooser;
        IntentBroker broker(registry, &presenter, &owner);
        broker.setChooser(&chooser);
        QStringList served;
        ShellIntentEndpoint shell([&](const QString&, const QString& intent, const QVariantMap&, const QString&) {
            served << intent;
            return 1;
        });
        broker.registerEndpoint(QStringLiteral("main_ui"), &shell);

        QStringList asks;  // what reached intents_module as a request
        QVariantList linkArgs;
        IntentsModuleHost host([&](const QString& method, const QVariantList& args, IntentsModuleHost::Reply reply) {
            QJsonObject r{{QStringLiteral("ok"), true}};
            if (method == QLatin1String("claim")) {
                r[QStringLiteral("secret")] = QStringLiteral("s1");
                r[QStringLiteral("presenter_id")] = QStringLiteral("basecamp_shell");
            }
            if (method == QLatin1String("link_request") || method == QLatin1String("shell_request")) {
                asks << method;
                linkArgs = args;
                r[QStringLiteral("handle")] = QStringLiteral("h1");
                r[QStringLiteral("receipt")] = QStringLiteral("r1");
            }
            reply(QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)));
        });
        host.claim();
        host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
        host.setInstalled(QJsonArray());
        QVERIFY(host.isReady());

        {
            LinkRequestCoordinator coordinator(&broker, registry, &owner);
            coordinator.setShellIntentsOnly(true);
            if (sender) coordinator.setLinkSender(&host);
            coordinator.onRegistryReady();
            QSignalSpy failures(&coordinator, &LinkRequestCoordinator::linkFailed);

            LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/wallet.send"));
            spin(200);
            QCOMPARE(chooser.presented.size(), 0);
            if (sender) {
                QCOMPARE(asks, QStringList{QStringLiteral("link_request")});
                QCOMPARE(linkArgs.value(1).toString(), QStringLiteral("wallet.send"));
                QCOMPARE(failures.count(), 0);
            } else {
                QVERIFY2(asks.isEmpty(), qPrintable(asks.join(QLatin1Char(' '))));
                QCOMPARE(failures.count(), 1);
            }
        }  // gone, with its link still in flight: the next coordinator drains the inbox

        // The shell's own page: in the shell, through the broker; nothing more to intents_module.
        LinkRequestCoordinator pages(&broker, registry, &owner);
        pages.setShellIntentsOnly(true);
        if (sender) pages.setLinkSender(&host);
        pages.onRegistryReady();
        const QStringList before = asks;
        LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/basecamp.settings.open"));
        spin(200);
        QCOMPARE(served, QStringList{QStringLiteral("basecamp.settings.open")});
        QCOMPARE(asks, before);
    }
}

void TestLinkIntent::testBareUrlRaisesWithoutSubmitting()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    IntentBroker broker(registry, &presenter, &owner);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.onRegistryReady();

    int raised = 0;
    coordinator.setRaiseHandler([&raised]() { ++raised; });

    LinkUrlInbox::instance().post(QStringLiteral("basecamp://"));
    spin(150);

    QCOMPARE(raised, 1);
    QCOMPARE(broker.pendingCount(), 0);
}

void TestLinkIntent::testSurvivesTheBrokerBeingDestroyedFirst()
{
    // THE SHUTDOWN CRASH, reproduced. Every quit path — SIGTERM, SIGINT, ⌘Q —
    // segfaulted in IntentBroker::endpointDestroyed with
    // KERN_INVALID_ADDRESS, because ~LinkRequestCoordinator called into a
    // broker that was already gone.
    //
    // The premise that was wrong: Qt does NOT delete children in reverse
    // construction order. QObjectPrivate::deleteChildren() walks the list from
    // index 0, so MainUIBackend frees the broker (its 2nd child) long before
    // this coordinator (its last). Ordering cannot be relied on to keep the
    // pointer valid, so it is a QPointer and the destructor checks it.
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    auto* broker = new IntentBroker(registry, &presenter, nullptr);
    auto* coordinator = new LinkRequestCoordinator(broker, registry, nullptr);

    // Exactly the order MainUIBackend produces.
    delete broker;
    delete coordinator;   // must not touch the freed broker

    QVERIFY(true);        // reaching here at all is the assertion
}

// A link to an app that is not installed, published to the web by its catalog
// entry. Before, the link requester's `uses` came from installed apps only, so
// this failed `not_declared` before the install offer was ever considered.
void TestLinkIntent::testCatalogWebOptInReachesTheInstallOffer()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);
    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } },
                                      { { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(200);

    QCOMPARE(installer.offered, QStringList{QStringLiteral("forum.open")});
    QCOMPARE(installer.lastCandidates, QStringList{QStringLiteral("forum_ui")});
    QVERIFY2(presenter.presentedApps.isEmpty(), "dispatched to a package that is not installed");
}

void TestLinkIntent::testCatalogEntryWithoutWebIsNotOffered()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);
    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    QSignalSpy failed(&coordinator, &LinkRequestCoordinator::linkFailed);
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(200);

    QVERIFY2(installer.offered.isEmpty(), "a package that never opted in was offered to a link");
    QCOMPARE(failed.count(), 1);
}

// Two packages provide the intent; one published it to the web. A link must
// not use the opt-in of one to get the other offered.
void TestLinkIntent::testLinkOffersOnlyThePackagesThatOptedIn()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);
    registry->setInstallableProviders(
        { { QStringLiteral("a_ui"), { QStringLiteral("forum.open") } },
          { QStringLiteral("b_ui"), { QStringLiteral("forum.open") } } },
        { { QStringLiteral("b_ui"), { QStringLiteral("forum.open") } } });

    const QString link = LinkRequestCoordinator::requesterName();
    QCOMPARE(registry->installableFor(link, QStringLiteral("forum.open")),
             QStringList{QStringLiteral("b_ui")});
    // An app asking is not narrowed: both are offerable to it.
    QCOMPARE(registry->installableFor(QStringLiteral("some_app"), QStringLiteral("forum.open")),
             (QStringList{QStringLiteral("a_ui"), QStringLiteral("b_ui")}));
}

// The catalog is fetched on first need, which on a cold start is after the
// link arrives. The link waits for it rather than failing `not_declared`.
void TestLinkIntent::testLinkWaitsForTheCatalogOnAColdStart()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    QSignalSpy failed(&coordinator, &LinkRequestCoordinator::linkFailed);
    std::function<void()> whenLoaded;
    coordinator.setCatalogGate([&whenLoaded](std::function<void()> then) {
        whenLoaded = std::move(then);
    });
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(200);

    QVERIFY2(whenLoaded, "the link did not wait for the catalog");
    QCOMPARE(failed.count(), 0);
    QVERIFY(installer.offered.isEmpty());

    // The catalog arrives, then the wait ends — PackageCoordinator's order.
    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } },
                                      { { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });
    whenLoaded();
    spin(200);

    QCOMPARE(installer.offered, QStringList{QStringLiteral("forum.open")});
}

// rebuild() runs on every package scan, and the catalog is set once per fetch.
// A scan after the fetch must not drop what the catalog published.
void TestLinkIntent::testCatalogOptInSurvivesADiskRebuild()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);
    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } },
                                      { { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(200);

    QCOMPARE(installer.offered, QStringList{QStringLiteral("forum.open")});
}

void TestLinkIntent::testCatalogRefreshThatDropsThePackageWithdrawsTheLink()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);
    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } },
                                      { { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });
    const QString link = LinkRequestCoordinator::requesterName();
    QVERIFY(registry->declaresUse(link, QStringLiteral("forum.open")));

    registry->setInstallableProviders({});

    QVERIFY2(!registry->declaresUse(link, QStringLiteral("forum.open")),
             "a package gone from the catalog is still reachable from a link");
    QVERIFY(registry->installableFor(link, QStringLiteral("forum.open")).isEmpty());
    // The shell's own navigation is untouched.
    QVERIFY(registry->declaresUse(link, QStringLiteral("basecamp.settings.open")));
}

// Once the package is installed, MainUIBackend drops it from the catalog set
// and its own record answers: the link reaches the chooser, not an offer.
void TestLinkIntent::testInstalledOptInIsChosenNotOffered()
{
    QObject owner;
    QTemporaryDir root;
    const QString dir = makeApp(root, QStringLiteral("forum"),
        R"({"provides":[{"intent":"forum.open","web":true}]})");

    IntentRegistry* registry = wired(&owner);
    registry->rebuild({ { QStringLiteral("forum_ui"), plugin(dir) } }, nullptr, nullptr);
    registry->setInstallableProviders({});

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(200);

    QVERIFY2(installer.offered.isEmpty(), "offered to install an app that is installed");
    QCOMPARE(chooser.presented.size(), 1);
}

// The wait is for links nothing installed publishes. The warm path, and any
// intent already declared, goes straight to the broker.
void TestLinkIntent::testDeclaredIntentDoesNotWaitForTheCatalog()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    int gateCalls = 0;
    coordinator.setCatalogGate([&gateCalls](std::function<void()> then) {
        ++gateCalls;
        then();
    });
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/basecamp.settings.open"));
    spin(200);

    QCOMPARE(gateCalls, 0);
}

void TestLinkIntent::testCatalogWithoutTheIntentFailsAfterTheWait()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    QSignalSpy failed(&coordinator, &LinkRequestCoordinator::linkFailed);
    std::function<void()> whenLoaded;
    coordinator.setCatalogGate([&whenLoaded](std::function<void()> then) {
        whenLoaded = std::move(then);
    });
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(200);
    QVERIFY(whenLoaded);

    // The catalog has the package, but it never published the intent.
    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });
    whenLoaded();
    spin(200);

    QVERIFY(installer.offered.isEmpty());
    QCOMPARE(failed.count(), 1);
}

// One link at a time holds while the first waits for the catalog.
void TestLinkIntent::testSecondLinkWhileWaitingForTheCatalogIsRefused()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    FakeInstaller installer;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);
    broker.setInstaller(&installer);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    QSignalSpy failed(&coordinator, &LinkRequestCoordinator::linkFailed);
    std::function<void()> whenLoaded;
    coordinator.setCatalogGate([&whenLoaded](std::function<void()> then) {
        whenLoaded = std::move(then);
    });
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(100);
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(100);

    QCOMPARE(failed.count(), 1);

    registry->setInstallableProviders({ { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } },
                                      { { QStringLiteral("forum_ui"), { QStringLiteral("forum.open") } } });
    whenLoaded();
    spin(200);

    QCOMPARE(installer.offered, QStringList{QStringLiteral("forum.open")});
}

void TestLinkIntent::testSurvivesBeingDestroyedWhileWaitingForTheCatalog()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);

    std::function<void()> whenLoaded;
    {
        LinkRequestCoordinator coordinator(&broker, registry, &owner);
        coordinator.setCatalogGate([&whenLoaded](std::function<void()> then) {
            whenLoaded = std::move(then);
        });
        coordinator.onRegistryReady();
        LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
        spin(100);
    }
    QVERIFY(whenLoaded);
    whenLoaded();
    spin(100);
    QVERIFY(true);        // reaching here at all is the assertion
}

// PackageCoordinator answers a failed fetch too, but a getCatalog reply that
// never comes leaves the link in flight, and every later link is refused as
// "already being handled". The parked-URL path has a deadline; this wait does not.
void TestLinkIntent::testCatalogThatNeverArrivesIsReported()
{
    QObject owner;
    IntentRegistry* registry = wired(&owner);
    registry->rebuild({}, nullptr, nullptr);

    FakePresenter presenter;
    FakeChooser chooser;
    IntentBroker broker(registry, &presenter, &owner);
    broker.setChooser(&chooser);

    LinkRequestCoordinator coordinator(&broker, registry, &owner);
    coordinator.setParkDeadlineMs(50);
    QSignalSpy failed(&coordinator, &LinkRequestCoordinator::linkFailed);
    coordinator.setCatalogGate([](std::function<void()>) {});   // never loads
    coordinator.onRegistryReady();
    LinkUrlInbox::instance().post(QStringLiteral("basecamp://intent/forum.open"));
    spin(300);

    QEXPECT_FAIL("", "the catalog wait has no deadline yet", Continue);
    QCOMPARE(failed.count(), 1);
}

QTEST_MAIN(TestLinkIntent)
#include "link_intent_test.moc"
