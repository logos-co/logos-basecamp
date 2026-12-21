// srcdeps: LegacyFrame.cpp ShellFrame.cpp ShellModel.cpp WorkspaceArea.cpp ShellDevQml.cpp ShellPicture.cpp
// libdeps: Logos::DesignSystem
//
// Legacy's frame on its own, bound to a model the test keeps, with no core.
// Its QML (the sidebar, the Welcome tab) isn't in unit tests and loads
// nothing here.

#include "DefaultApps.h"
#include "LegacyFrame.h"
#include "ShellModel.h"
#include "ShellViews.h"
#include "WorkspaceArea.h"

#include <QDockWidget>
#include <QPointer>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTabBar>
#include <QtTest/QtTest>

namespace {

QString sectionApp(int section)
{
    const auto* app = logos::defaultapps::appInSection(section);
    return app ? app->app : QString();
}

// The pages of contentStack (LegacyFrame.h).
constexpr int kPackagesPage = 2;
constexpr int kAppsPage = 3;

struct Legacy {
    QObject backend;
    ShellModel model;
    ShellViews views;
    std::unique_ptr<LegacyFrame> frame;

    Legacy()
    {
        views.setSettings(new QWidget);
        frame = std::make_unique<LegacyFrame>(ShellFrameParts{&model, &views, &backend, nullptr});
    }
    QStackedWidget* stack() const { return frame->findChild<QStackedWidget*>("contentStack"); }
    WorkspaceArea* workspace() const { return frame->findChild<WorkspaceArea*>(); }

    // The frame owns it once placed.
    QWidget* open(const QString& name, int section, const QString& title = {})
    {
        auto* view = new QWidget;
        views.setView(name, view);
        model.add({name, title.isEmpty() ? name + " title" : title, section, false});
        return view;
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
        legacy.open("chat_ui", ShellSection::Workspace);
        QDockWidget* dock = legacy.workspace()->dockFor("chat_ui");
        QVERIFY(dock);
        QCOMPARE(dock->windowTitle(), QString("chat_ui title"));
        legacy.model.remove("chat_ui");
        QVERIFY(!legacy.workspace()->dockFor("chat_ui"));
    }

    void anAppInASectionIsItsPage()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        QVERIFY(!packages.isEmpty());
        Legacy legacy;
        QWidget* view = legacy.open(packages, ShellSection::PackageManager);
        QCOMPARE(legacy.stack()->widget(kPackagesPage), view);
        QVERIFY(!legacy.workspace()->dockFor(packages));

        // Its placeholder again, every page where it was.
        legacy.model.remove(packages);
        QVERIFY(legacy.stack()->widget(kPackagesPage) != view);
        QCOMPARE(legacy.stack()->count(), 4);
    }

    void theDestinationIsThePageInFront()
    {
        Legacy legacy;
        QStackedWidget* stack = legacy.stack();
        QCOMPARE(stack->currentWidget(), legacy.workspace());
        legacy.model.setDestination(ShellSection::Settings);
        QCOMPARE(stack->currentWidget(), legacy.views.settings());
        legacy.model.setDestination(ShellSection::AppManager);
        QCOMPARE(stack->currentIndex(), kAppsPage);
        legacy.model.setDestination(ShellSection::PackageManager);
        QCOMPARE(stack->currentIndex(), kPackagesPage);
        legacy.model.setDestination(ShellSection::Workspace);
        QCOMPARE(stack->currentWidget(), legacy.workspace());
    }

    // In its view's place; a section's page stays on screen across a reload.
    void aStoppedAppShowsItsPanel()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        Legacy legacy;
        legacy.open(packages, ShellSection::PackageManager);
        legacy.model.setDestination(ShellSection::PackageManager);
        auto* panel = new QWidget;
        legacy.views.setStoppedPanel(packages, panel);
        legacy.model.setStopped(packages);
        QCOMPARE(legacy.stack()->widget(kPackagesPage), panel);
        QCOMPARE(legacy.stack()->currentWidget(), panel);
        legacy.model.remove(packages);
        QCOMPARE(legacy.stack()->currentIndex(), kPackagesPage);
        QVERIFY(legacy.stack()->currentWidget() != panel);

        legacy.open("chat_ui", ShellSection::Workspace);
        auto* docked = new QWidget;
        legacy.views.setStoppedPanel("chat_ui", docked);
        legacy.model.setStopped("chat_ui");
        QVERIFY(legacy.workspace()->dockFor("chat_ui")->isAncestorOf(docked));
    }

    // What the frame says is in front it shows already: not raised again.
    // What the core puts in front is raised, even if it was in front already.
    void onlyTheCoresFrontIsRaised()
    {
        Legacy legacy;
        legacy.open("wallet_a", ShellSection::Workspace);
        legacy.open("wallet_b", ShellSection::Workspace);
        QDockWidget* b = legacy.workspace()->dockFor("wallet_b");
        b->hide();
        emit legacy.workspace()->activeAppChanged("wallet_b");
        QCOMPARE(legacy.model.front(), QString("wallet_b"));
        QVERIFY(b->isHidden());

        legacy.model.setFront("wallet_b");
        QVERIFY(!b->isHidden());
        b->hide();
        legacy.model.setFront("wallet_b");
        QVERIFY(!b->isHidden());
    }

    // Two apps may share a title: each is its own tab, in front, reported
    // and closed as itself.
    void appsTitledAlikeStayApart()
    {
        Legacy legacy;
        legacy.open("wallet_a", ShellSection::Workspace, "Wallet");
        legacy.open("wallet_b", ShellSection::Workspace, "Wallet");
        for (int i = 0; i < 3; ++i) {   // Qt makes the tab bar on a layout pass
            QCoreApplication::sendPostedEvents();
            QCoreApplication::processEvents();
        }
        auto [bar, tabA] = tabOf(legacy.workspace(), "wallet_a");
        const int tabB = tabOf(legacy.workspace(), "wallet_b").second;
        QVERIFY(bar && tabA >= 0 && tabB >= 0);

        legacy.model.setFront("wallet_b");
        QCOMPARE(bar->currentIndex(), tabB);
        legacy.model.setFront("wallet_a");
        QCOMPARE(bar->currentIndex(), tabA);

        bar->setCurrentIndex(tabB);
        QTRY_COMPARE(legacy.model.front(), QString("wallet_b"));

        QSignalSpy closes(&legacy.model, &ShellModel::closeRequested);
        emit bar->tabCloseRequested(tabB);
        QCOMPARE(closes.size(), 1);
        QCOMPARE(closes.first().first().toString(), QString("wallet_b"));
    }

    void theFramesRequestsGoToTheModel()
    {
        Legacy legacy;
        legacy.open("chat_ui", ShellSection::Workspace);
        QSignalSpy closes(&legacy.model, &ShellModel::closeRequested);
        emit legacy.workspace()->pluginClosed("chat_ui");
        QCOMPARE(closes.size(), 1);
        QCOMPARE(closes.first().first().toString(), QString("chat_ui"));
        emit legacy.workspace()->activeAppChanged("chat_ui");
        QCOMPARE(legacy.model.front(), QString("chat_ui"));
        emit legacy.workspace()->activeAppChanged(QString());
        QCOMPARE(legacy.model.front(), QString());
    }
};

QTEST_MAIN(LegacyFrameTest)
#include "legacy_frame_test.moc"
