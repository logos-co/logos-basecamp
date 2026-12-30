// srcdeps: LegacyFrame.cpp ShellFrame.cpp FrameClient.cpp FrameService.cpp OpenAppsStore.cpp WorkspaceArea.cpp ShellDevQml.cpp ShellPicture.cpp
// libdeps: Logos::DesignSystem
//
// Legacy's frame on its own, bound to Basecamp's frame service (a real
// FrameService on a fake host), with no core. Its QML (the sidebar, the
// Welcome tab) isn't in unit tests and loads nothing here.

#include "FrameClient.h"
#include "LegacyFrame.h"
#include "ShellViews.h"
#include "WorkspaceArea.h"
#include "fake_frame_host.h"

#include <QDockWidget>
#include <QPointer>
#include <QQuickWidget>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTabBar>
#include <QtTest/QtTest>

namespace {

// The pages of contentStack (LegacyFrame.h).
constexpr int kPackagesPage = 2;
constexpr int kAppsPage = 3;

struct Legacy {
    QObject backend;
    TestFrame basecamp;
    FrameClient api{basecamp.service.get()};
    ShellViews views;
    std::unique_ptr<LegacyFrame> frame;

    Legacy()
    {
        views.setSettings(new QWidget);
        frame = std::make_unique<LegacyFrame>(ShellFrameParts{&api, &views, &backend, nullptr});
    }
    FrameService& service() { return *basecamp.service; }
    QStackedWidget* stack() const { return frame->findChild<QStackedWidget*>("contentStack"); }
    WorkspaceArea* workspace() const { return frame->findChild<WorkspaceArea*>(); }

    // As the host has it: the view, then its row. The frame owns the view
    // once placed. Its section is Basecamp's to say.
    QWidget* open(const QString& name, const QString& title = {})
    {
        auto* view = new QWidget;
        views.setView(name, view);
        basecamp.host->titles.insert(name, title.isEmpty() ? name + " title" : title);
        service().appOpened(name);
        return view;
    }
    void stop(const QString& name, QWidget* panel)
    {
        views.setStoppedPanel(name, panel);
        service().appStopped(name);
    }
};

// The workspace's tab for `name`'s dock, by the dock Qt keeps in its data.
std::pair<QTabBar*, int> tabOf(WorkspaceArea* workspace, const QString& name)
{
    const auto id = reinterpret_cast<quintptr>(workspace->dockFor(name));
    for (QTabBar* bar : workspace->findChildren<QTabBar*>())
        for (int i = 0; i < bar->count(); ++i)
            if (qvariant_cast<quintptr>(bar->tabData(i)) == id) return {bar, i};
    return {nullptr, -1};
}

} // namespace

class LegacyFrameTest : public QObject {
    Q_OBJECT

private slots:
    void anAppInTheWorkspaceIsADock()
    {
        Legacy legacy;
        legacy.open("chat_ui");
        QDockWidget* dock = legacy.workspace()->dockFor("chat_ui");
        QVERIFY(dock);
        QCOMPARE(dock->windowTitle(), QString("chat_ui title"));
        legacy.service().appClosed("chat_ui");
        QVERIFY(!legacy.workspace()->dockFor("chat_ui"));
    }

    void anAppInASectionIsItsPage()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        QVERIFY(!packages.isEmpty());
        Legacy legacy;
        QWidget* view = legacy.open(packages);
        QCOMPARE(legacy.stack()->widget(kPackagesPage), view);
        QVERIFY(!legacy.workspace()->dockFor(packages));

        // Its placeholder again, every page where it was.
        legacy.service().appClosed(packages);
        QVERIFY(legacy.stack()->widget(kPackagesPage) != view);
        QCOMPARE(legacy.stack()->count(), 4);
    }

    void theSectionShownIsThePageInFront()
    {
        Legacy legacy;
        QStackedWidget* stack = legacy.stack();
        QCOMPARE(stack->currentWidget(), legacy.workspace());
        legacy.service().goTo(ShellSection::Settings);
        QCOMPARE(stack->currentWidget(), legacy.views.settings());
        legacy.service().goTo(ShellSection::AppManager);
        QCOMPARE(stack->currentIndex(), kAppsPage);
        legacy.service().goTo(ShellSection::PackageManager);
        QCOMPARE(stack->currentIndex(), kPackagesPage);
        legacy.service().goTo(ShellSection::Workspace);
        QCOMPARE(stack->currentWidget(), legacy.workspace());
    }

    // Pressing the sidebar leaves the keyboard where it was: home's icon, on
    // home, or typing there would stop until a click. Tab still reaches it.
    void theSidebarTakesNoKeyboardFromAPress()
    {
        Legacy legacy;
        QWidget* app = legacy.open("chat");
        app->setFocusPolicy(Qt::StrongFocus);
        legacy.frame->resize(1000, 700);
        legacy.frame->show();
        QVERIFY(QTest::qWaitForWindowExposed(legacy.frame.get()));
        app->setFocus();
        QCOMPARE(legacy.frame->focusWidget(), app);

        auto* sidebar = legacy.frame->findChild<QQuickWidget*>(Qt::FindDirectChildrenOnly);
        QVERIFY(sidebar);
        QTest::mouseClick(sidebar, Qt::LeftButton);
        QCOMPARE(legacy.frame->focusWidget(), app);
        QVERIFY(sidebar->focusPolicy() & Qt::TabFocus);
    }

    // A frame made while Basecamp is elsewhere starts there.
    void itStartsWhereBasecampIs()
    {
        TestFrame basecamp;
        basecamp.service->goTo(ShellSection::Settings);
        FrameClient api(basecamp.service.get());
        ShellViews views;
        views.setSettings(new QWidget);
        QObject backend;
        LegacyFrame frame(ShellFrameParts{&api, &views, &backend, nullptr});
        QCOMPARE(frame.findChild<QStackedWidget*>("contentStack")->currentWidget(), views.settings());
    }

    // In its view's place; a section's page stays on screen across a reload.
    void aStoppedAppShowsItsPanel()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        Legacy legacy;
        legacy.open(packages);
        legacy.service().goTo(ShellSection::PackageManager);
        auto* panel = new QWidget;
        legacy.stop(packages, panel);
        QCOMPARE(legacy.stack()->widget(kPackagesPage), panel);
        QCOMPARE(legacy.stack()->currentWidget(), panel);
        legacy.service().appClosed(packages);
        QCOMPARE(legacy.stack()->currentIndex(), kPackagesPage);
        QVERIFY(legacy.stack()->currentWidget() != panel);

        legacy.open("chat_ui");
        auto* docked = new QWidget;
        legacy.stop("chat_ui", docked);
        QVERIFY(legacy.workspace()->dockFor("chat_ui")->isAncestorOf(docked));
    }

    // What the frame says is in front it shows already: not raised again.
    // What Basecamp puts in front is raised, even if it was in front already.
    void onlyBasecampsFrontIsRaised()
    {
        Legacy legacy;
        legacy.open("wallet_a");
        legacy.open("wallet_b");
        legacy.service().bringToFront("wallet_a");
        QDockWidget* b = legacy.workspace()->dockFor("wallet_b");
        b->hide();
        emit legacy.workspace()->activeAppChanged("wallet_b");
        QCOMPARE(legacy.service().front(), QString("wallet_b"));
        QVERIFY(b->isHidden());

        legacy.service().present("wallet_b");
        QVERIFY(!b->isHidden());
        b->hide();
        legacy.service().present("wallet_b");
        QVERIFY(!b->isHidden());
    }

    // Two apps may share a title: each is its own tab, in front, reported
    // and closed as itself.
    void appsTitledAlikeStayApart()
    {
        Legacy legacy;
        legacy.open("wallet_a", "Wallet");
        legacy.open("wallet_b", "Wallet");
        for (int i = 0; i < 3; ++i) {   // Qt makes the tab bar on a layout pass
            QCoreApplication::sendPostedEvents();
            QCoreApplication::processEvents();
        }
        auto [bar, tabA] = tabOf(legacy.workspace(), "wallet_a");
        const int tabB = tabOf(legacy.workspace(), "wallet_b").second;
        QVERIFY(bar && tabA >= 0 && tabB >= 0);

        legacy.service().present("wallet_b");
        QCOMPARE(bar->currentIndex(), tabB);
        legacy.service().present("wallet_a");
        QCOMPARE(bar->currentIndex(), tabA);

        bar->setCurrentIndex(tabB);
        QTRY_COMPARE(legacy.service().front(), QString("wallet_b"));

        emit bar->tabCloseRequested(tabB);
        QCOMPARE(legacy.basecamp.host->calls, QStringList{"unload wallet_b"});
    }

    // Legacy shows the Welcome tab a turn after the last tab goes; an app
    // still loading stays in front, and the Welcome tab is if it fails.
    void itsHomeAfterAnAppWentLeavesTheAppOnItsWay()
    {
        Legacy legacy;
        legacy.open("chat_ui");
        legacy.service().open("wallet_ui");
        legacy.service().appClosed("chat_ui");
        legacy.views.remove("chat_ui");
        emit legacy.workspace()->activeAppChanged(QString());
        QCOMPARE(legacy.service().front(), QString("wallet_ui"));

        legacy.service().appFailed("wallet_ui");
        QCOMPARE(legacy.service().front(), QString());
    }

    // An app that doesn't come gives the front back to the one still shown.
    void aFailedAppLeavesTheAppShownInFront()
    {
        Legacy legacy;
        legacy.open("chat_ui");
        legacy.open("notes_ui");
        QCOMPARE(legacy.service().front(), QString("notes_ui"));
        legacy.service().open("wallet_ui");
        QCOMPARE(legacy.service().front(), QString("wallet_ui"));
        legacy.service().appFailed("wallet_ui");
        QCOMPARE(legacy.service().front(), QString("notes_ui"));
        QVERIFY(legacy.service().isOnScreen("notes_ui"));
    }

    void theFramesRequestsGoToBasecamp()
    {
        Legacy legacy;
        legacy.open("chat_ui");
        legacy.open("notes_ui");
        emit legacy.workspace()->pluginClosed("chat_ui");
        QCOMPARE(legacy.basecamp.host->calls, QStringList{"unload chat_ui"});
        emit legacy.workspace()->activeAppChanged("chat_ui");
        QCOMPARE(legacy.service().front(), QString("chat_ui"));
        emit legacy.workspace()->activeAppChanged(QString());
        QCOMPARE(legacy.service().front(), QString());
    }
};

QTEST_MAIN(LegacyFrameTest)
#include "legacy_frame_test.moc"
