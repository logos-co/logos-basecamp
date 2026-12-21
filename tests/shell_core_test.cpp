// srcdeps: ShellCore.cpp ShellFrame.cpp ShellModel.cpp ShellDevQml.cpp ShellPicture.cpp ShortcutBridge.cpp
// libdeps: Logos::DesignSystem
//
// ShellCore with a frame of the test's own: what the host says, by widget,
// becomes the model's state, by app name, and what the frame asks through the
// model reaches the host. No Legacy code is built in. The shell's QML isn't
// in unit tests, so the core's views load nothing here; tests/qml and the UI
// tests cover them.

#include "DefaultApps.h"
#include "ShellCore.h"
#include "ShellModel.h"
#include "ShellSections.h"
#include "fake_shell_host.h"

#include <QPointer>
#include <QQuickWidget>
#include <QShortcut>
#include <QSignalSpy>
#include <QtTest/QtTest>

namespace {

// Places nothing: what is in front is the test's to say, or a stopped app's
// panel, which takes its view's place unannounced.
class FakeFrame : public ShellFrame {
public:
    explicit FakeFrame(const ShellFrameParts& parts)
        : ShellFrame(parts), given(parts), area(new QWidget(this))
    {
        connect(parts.model, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex& row) {
            const ShellModel::App& app = model()->at(row.row());
            if (app.stopped) front = qobject_cast<QQuickWidget*>(views().stoppedPanel(app.name));
        });
    }
    ~FakeFrame() override
    {
        if (!closesOnItsWayOut.isEmpty()) model()->close(closesOnItsWayOut);
    }

    ShellFrameParts given;
    QWidget* area;
    QPointer<QQuickWidget> front;
    QString closesOnItsWayOut;

    QQuickWidget* viewInFront() const override { return front; }
    QWidget* contentArea() const override { return area; }
};

struct Shell {
    FakeShellHost host;
    FakeFrame* frame = nullptr;
    ShellCore core{&host, [this](const ShellFrameParts& parts) {
        frame = new FakeFrame(parts);
        return frame;
    }};
    ShellModel& model() { return *core.model(); }
};

QString sectionApp(int section)
{
    const auto* app = logos::defaultapps::appInSection(section);
    return app ? app->app : QString();
}

// An app's view with a Ctrl+K shortcut.
QQuickWidget* makeShortcutPane(QWidget* parent)
{
    auto* pane = new QQuickWidget(parent);
    pane->setSource(QUrl(QStringLiteral("data:text/plain,") + QString::fromUtf8(QByteArray(
        "import QtQuick\nItem { Shortcut { sequence: \"Ctrl+K\" } }\n").toPercentEncoding())));
    return pane;
}

void pump()
{
    for (int i = 0; i < 2; ++i) {
        QCoreApplication::sendPostedEvents();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
}

} // namespace

class ShellCoreTest : public QObject {
    Q_OBJECT

private slots:
    void theFrameIsTheCoresAndHasItsParts()
    {
        Shell shell;
        QVERIFY(shell.frame);
        QCOMPARE(shell.frame->parentWidget(), &shell.core);
        QCOMPARE(shell.frame->given.model, shell.core.model());
        QCOMPARE(shell.frame->given.views, &shell.core.views());
        QVERIFY(shell.core.views().settings());
        QCOMPARE(shell.frame->given.backend, &shell.host.backend);
        QCOMPARE(shell.host.observer, static_cast<IShellObserver*>(&shell.core));
    }

    void theCoreStartsWhereTheHostIs()
    {
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(!apps.isEmpty());
        FakeShellHost host;
        host.section = ShellSection::AppManager;
        ShellCore core(&host, [](const ShellFrameParts& parts) { return new FakeFrame(parts); });
        QCOMPARE(core.model()->destination(), int(ShellSection::AppManager));
        QCOMPARE(host.loaded, QStringList{apps});
    }

    void anAppIsInTheModelByName()
    {
        Shell shell;
        shell.host.setCurrentSectionIndex(ShellSection::Settings);
        QWidget view, other;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        const ShellModel::App* app = shell.model().app("chat_ui");
        QVERIFY(app);
        QCOMPARE(app->title, QString("chat_ui"));
        QCOMPARE(app->section, int(ShellSection::Workspace));
        QVERIFY(!app->stopped);
        QCOMPARE(shell.core.views().view("chat_ui"), &view);
        // A new app shows, in the workspace.
        QCOMPARE(shell.model().destination(), int(ShellSection::Workspace));

        // Presented from elsewhere: the workspace, then the app.
        shell.host.setCurrentSectionIndex(ShellSection::Settings);
        shell.core.onPresentAppRequested(&view);
        QCOMPARE(shell.model().destination(), int(ShellSection::Workspace));
        QCOMPARE(shell.model().front(), QString("chat_ui"));
        QCOMPARE(shell.host.visibleApp, QString("chat_ui"));
        shell.core.onPresentAppRequested(&other);   // never shown: nothing
        QCOMPARE(shell.model().front(), QString("chat_ui"));

        shell.core.onPluginWindowRemoveRequested(&view);
        QVERIFY(!shell.model().app("chat_ui"));
        QVERIFY(!shell.core.views().view("chat_ui"));
        QCOMPARE(shell.model().front(), QString());
        shell.core.onPresentAppRequested(&view);    // gone: nothing
        shell.core.onPluginWindowRemoveRequested(&view);
        QCOMPARE(shell.model().front(), QString());
    }

    // Before the frame says anything, and whatever its layout (a new dock
    // side by side changes no tab): a new app in the workspace is in front.
    // A section's app shows in its section instead.
    void aNewAppInTheWorkspaceComesToTheFront()
    {
        Shell shell;
        QWidget chat, notes, wallet, appsView;
        shell.core.onPluginWindowRequested(&chat, "chat_ui");
        QCOMPARE(shell.model().front(), QString("chat_ui"));
        shell.core.onPluginWindowRequested(&notes, "notes_ui");
        shell.core.onPluginWindowRequested(&wallet, "wallet_ui");
        QCOMPARE(shell.model().front(), QString("wallet_ui"));
        QCOMPARE(shell.host.visibleApp, QString("wallet_ui"));

        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(!apps.isEmpty());
        shell.core.onPluginWindowRequested(&appsView, apps);
        QCOMPARE(shell.model().front(), QString("wallet_ui"));
    }

    // The host clears its visible app on unload, and may have moved on to an
    // app still loading: an app going leaves it be. So does a new view of an
    // open app, which is in front again.
    void anAppGoingLeavesTheHostItsVisibleApp()
    {
        Shell shell;
        QWidget chat, chatAgain;
        shell.core.onPluginWindowRequested(&chat, "chat_ui");
        shell.host.visibleApp = "wallet_ui";   // launched, still loading
        shell.core.onPluginWindowRemoveRequested(&chat);
        QCOMPARE(shell.model().front(), QString());
        QCOMPARE(shell.host.visibleApp, QString("wallet_ui"));

        shell.core.onPluginWindowRequested(&chat, "chat_ui");
        shell.host.visibleApp = "wallet_ui";
        QStringList held;   // the host's visible app as front changes
        QObject watching;
        connect(shell.core.model(), &ShellModel::frontChanged, &watching,
                [&] { held << shell.host.visibleApp; });
        shell.core.onPluginWindowRequested(&chatAgain, "chat_ui");
        QCOMPARE(held, (QStringList{"wallet_ui", "chat_ui"}));
        QCOMPARE(shell.model().front(), QString("chat_ui"));
    }

    // Asked to present the app in front, the frame hears it again: its own
    // word of what is in front may come a turn late.
    void presentingTheAppInFrontAnnouncesItAgain()
    {
        Shell shell;
        QWidget view;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        QSignalSpy fronts(shell.core.model(), &ShellModel::frontChanged);
        shell.core.onPresentAppRequested(&view);
        shell.core.onPresentAppRequested(&view);
        QCOMPARE(fronts.size(), 2);
    }

    void sectionsAreTheDestination()
    {
        Shell shell;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(!apps.isEmpty());

        shell.host.setCurrentSectionIndex(ShellSection::Settings);
        QCOMPARE(shell.model().destination(), int(ShellSection::Settings));
        shell.host.setCurrentSectionIndex(ShellSection::AppManager);
        QCOMPARE(shell.model().destination(), int(ShellSection::AppManager));
        // Its app loads on the first visit only, and shows in its section.
        QCOMPARE(shell.host.loaded, QStringList{apps});
        QWidget view;
        shell.core.onPluginWindowRequested(&view, apps);
        QCOMPARE(shell.model().app(apps)->section, int(ShellSection::AppManager));
        QCOMPARE(shell.model().destination(), int(ShellSection::AppManager));
        shell.host.setCurrentSectionIndex(ShellSection::Workspace);
        shell.host.setCurrentSectionIndex(ShellSection::AppManager);
        QCOMPARE(shell.host.loaded, QStringList{apps});

        // Presented: its section.
        shell.host.setCurrentSectionIndex(ShellSection::Workspace);
        shell.core.onPresentAppRequested(&view);
        QCOMPARE(shell.model().destination(), int(ShellSection::AppManager));
    }

    // Standalone mode has no Package Manager: the workspace instead.
    void aSectionTheHostDoesntOfferLeadsToTheWorkspace()
    {
        Shell shell;
        shell.host.backend.setProperty("availableSections",
            QVariantList{int(ShellSection::Workspace), int(ShellSection::Settings)});
        shell.host.setCurrentSectionIndex(ShellSection::Settings);
        shell.host.section = ShellSection::PackageManager;
        shell.core.onSectionIndexChanged(ShellSection::PackageManager);
        QCOMPARE(shell.host.section, int(ShellSection::Workspace));
        QCOMPARE(shell.model().destination(), int(ShellSection::Workspace));
        QVERIFY(shell.host.loaded.isEmpty());
    }

    // There, its app is docked like any other, so its stopped panel offers
    // Close (a section's offers Reopen only).
    void aSectionAppIsDockedWhereTheHostDoesntOfferIt()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        QVERIFY(!packages.isEmpty());
        Shell shell;
        shell.host.backend.setProperty("availableSections",
            QVariantList{int(ShellSection::Workspace), int(ShellSection::Settings)});
        QWidget view;
        shell.core.onPluginWindowRequested(&view, packages);
        QCOMPARE(shell.model().app(packages)->section, int(ShellSection::Workspace));
    }

    // Standalone mode opening a section's app as the app under development.
    void aSectionAppArrivingInFrontShowsItsSection()
    {
        const QString packages = sectionApp(ShellSection::PackageManager);
        Shell shell;
        shell.host.backend.setProperty("currentVisibleApp", packages);
        QWidget view;
        shell.core.onPluginWindowRequested(&view, packages);
        QCOMPARE(shell.model().destination(), int(ShellSection::PackageManager));
    }

    void theFramesRequestsReachTheHost()
    {
        Shell shell;
        QWidget chat, notes;
        shell.core.onPluginWindowRequested(&chat, "chat_ui");
        shell.core.onPluginWindowRequested(&notes, "notes_ui");
        ShellModel& model = shell.model();

        model.close("chat_ui");
        QCOMPARE(shell.host.unloaded, QStringList{"chat_ui"});
        model.bringToFront("chat_ui");
        QCOMPARE(shell.host.visibleApp, QString("chat_ui"));
        model.navigate(ShellSection::Settings);
        QCOMPARE(shell.host.section, int(ShellSection::Settings));
        QCOMPARE(model.destination(), int(ShellSection::Settings));
        // After the click that asked.
        model.open("chat_ui");
        QVERIFY(shell.host.opened.isEmpty());
        QTRY_COMPARE(shell.host.opened, QStringList{"chat_ui"});
    }

    void aStoppedAppIsStoppedInTheModel()
    {
        Shell shell;
        QWidget view;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        shell.core.onAppStopped(&view, "chat_ui");
        QVERIFY(shell.model().app("chat_ui")->stopped);
        QPointer<QWidget> panel = shell.core.views().stoppedPanel("chat_ui");
        QVERIFY(panel);
        pump();
        QVERIFY(panel);   // the core's until its app goes

        // Once only, and only for an open app.
        shell.core.onAppStopped(&view, "chat_ui");
        QCOMPARE(shell.core.views().stoppedPanel("chat_ui"), panel.data());
        shell.core.onAppStopped(nullptr, "notes_ui");
        QVERIFY(!shell.core.views().stoppedPanel("notes_ui"));
    }

    // Word that an earlier view of the app stopped must not cover the view
    // that replaced it, nor reach a view never shown.
    void onlyTheShownViewCanStop()
    {
        Shell shell;
        QWidget earlier, later, never;
        shell.core.onPluginWindowRequested(&earlier, "chat_ui");
        shell.core.onPluginWindowRequested(&later, "chat_ui");
        QCOMPARE(shell.model().rowCount(), 1);
        QCOMPARE(shell.core.views().view("chat_ui"), &later);
        shell.core.onAppStopped(&earlier, "chat_ui");
        shell.core.onAppStopped(&never, "notes_ui");
        QVERIFY(!shell.model().app("chat_ui")->stopped);
        shell.core.onAppStopped(&later, "chat_ui");
        QVERIFY(shell.model().app("chat_ui")->stopped);
    }

    void aStoppedPanelGoesWithItsApp()
    {
        Shell shell;
        QWidget view;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        shell.core.onAppStopped(&view, "chat_ui");
        QPointer<QWidget> panel = shell.core.views().stoppedPanel("chat_ui");
        QVERIFY(panel);
        shell.core.onPluginWindowRemoveRequested(&view);
        QTRY_VERIFY(!panel);
    }

    // The shortcuts in force are those of the frame's view in front.
    void shortcutsFollowTheViewInFront()
    {
        Shell shell;
        shell.core.show();
        QQuickWidget* pane = makeShortcutPane(shell.frame);
        QTRY_COMPARE(pane->status(), QQuickWidget::Ready);
        pane->show();
        pump();
        QCOMPARE(shell.core.findChildren<QShortcut*>().size(), 0);

        shell.frame->front = pane;
        emit shell.frame->viewInFrontChanged();
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 1);

        shell.frame->front = nullptr;
        emit shell.frame->viewInFrontChanged();
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 0);
    }

    // A stopped app's shortcuts go with its view, whether or not the frame
    // says what's in front changed.
    void aStoppedAppsShortcutsGo()
    {
        Shell shell;
        shell.core.show();
        QQuickWidget* pane = makeShortcutPane(shell.frame);
        QTRY_COMPARE(pane->status(), QQuickWidget::Ready);
        pane->show();
        shell.core.onPluginWindowRequested(pane, "chat_ui");
        shell.frame->front = pane;
        emit shell.frame->viewInFrontChanged();
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 1);

        shell.core.onAppStopped(pane, "chat_ui");
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 0);
    }

    // The offline notice floats over the frame's content wherever the frame
    // puts it, moved or resized.
    void theOfflineNoticeFollowsTheContent()
    {
        FakeShellHost host;
        host.backend.setProperty("online", false);
        FakeFrame* frame = nullptr;
        ShellCore core(&host, [&frame](const ShellFrameParts& parts) {
            frame = new FakeFrame(parts);
            return frame;
        });
        core.resize(400, 300);
        core.show();
        QVERIFY(QTest::qWaitForWindowExposed(&core));
        auto* toast = core.findChild<QQuickWidget*>("offlineToast");
        QVERIFY(toast && !toast->isHidden());
        const auto over = [&] { return QRect(frame->area->mapTo(&core, QPoint()), frame->area->size()); };

        frame->area->setGeometry(0, 0, 200, 100);
        QTRY_COMPARE(toast->geometry(), over());
        frame->area->move(60, 40);
        QTRY_COMPARE(toast->geometry(), over());
    }

    void theHostLetsGoOfTheCore()
    {
        FakeShellHost host;
        {
            ShellCore core(&host, [](const ShellFrameParts& parts) { return new FakeFrame(parts); });
            core.detachFromHost();
            QVERIFY(!host.observer);
            host.setObserver(&core);
        }
        QVERIFY(!host.observer);
    }

    // The core watches the frame's content (for the offline notice). The
    // frame goes first, and is no longer asked for its content as it goes:
    // a half-destroyed frame has no contentArea() to call.
    void theFrameGoesFirstUnasked()
    {
        FakeShellHost host;
        host.backend.setProperty("online", false);
        {
            ShellCore core(&host, [](const ShellFrameParts& parts) { return new FakeFrame(parts); });
            core.show();
            QVERIFY(QTest::qWaitForWindowExposed(&core));
        }
        QVERIFY(!host.observer);
    }

    // The frame goes before the model it binds to, and nothing it asks on
    // its way out reaches the host.
    void whatTheFrameAsksOnItsWayOutGoesNowhere()
    {
        FakeShellHost host;
        {
            ShellCore core(&host, [](const ShellFrameParts& parts) {
                auto* frame = new FakeFrame(parts);
                frame->closesOnItsWayOut = QStringLiteral("chat_ui");
                return frame;
            });
        }
        QVERIFY(host.unloaded.isEmpty());
    }
};

QTEST_MAIN(ShellCoreTest)
#include "shell_core_test.moc"
