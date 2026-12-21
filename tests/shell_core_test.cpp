// srcdeps: ShellCore.cpp ShellFrame.cpp ShellDevQml.cpp ShellPicture.cpp ShortcutBridge.cpp
// libdeps: Logos::DesignSystem
//
// ShellCore driven through a frame of the test's own: what the host says, by
// widget, reaches the frame by app name, and what the frame says reaches the
// host. No Legacy code is built in. The shell's QML isn't in unit tests, so
// the core's views load nothing here; tests/qml and the UI tests cover them.

#include "DefaultApps.h"
#include "ShellCore.h"
#include "ShellSections.h"
#include "fake_shell_host.h"

#include <QHash>
#include <QPointer>
#include <QQuickWidget>
#include <QShortcut>
#include <QtTest/QtTest>

namespace {

// Writes down what it's told.
class FakeFrame : public ShellFrame {
public:
    explicit FakeFrame(const ShellFrameParts& parts)
        : ShellFrame(parts.parent), host(parts.host), settingsView(parts.settingsView),
          area(new QWidget(this))
    {}

    IShellHost* host;
    QWidget* settingsView;
    QWidget* area;
    QStringList calls;
    QHash<QString, QWidget*> views;
    QStringList kept;
    bool holdsStopped = true;
    QPointer<QWidget> lastPanel;
    QPointer<QQuickWidget> front;

    void showApp(const QString& name, QWidget* view) override
    {
        calls << "showApp " + name;
        views.insert(name, view);
    }
    void focusApp(const QString& name) override { calls << "focusApp " + name; }
    void removeApp(const QString& name) override
    {
        calls << "removeApp " + name;
        views.remove(name);
    }
    // The panel takes the view's place in front, unannounced.
    bool showStopped(const QString& name, QWidget* panel) override
    {
        calls << "showStopped " + name;
        lastPanel = panel;
        if (!holdsStopped) return false;
        panel->setParent(this);
        front = qobject_cast<QQuickWidget*>(panel);
        return true;
    }
    bool keepsOpen(const QString& name) const override { return kept.contains(name); }
    void showWorkspace() override { calls << "showWorkspace"; }
    void showSettings() override { calls << "showSettings"; }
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
    void theFrameIsTheCoresAndPlacesSettings()
    {
        Shell shell;
        QVERIFY(shell.frame);
        QCOMPARE(shell.frame->parentWidget(), &shell.core);
        QCOMPARE(shell.frame->host, &shell.host);
        QVERIFY(shell.frame->settingsView);
        QCOMPARE(shell.host.observer, static_cast<IShellObserver*>(&shell.core));
    }

    void anAppReachesTheFrameByName()
    {
        Shell shell;
        QWidget view, other;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        QCOMPARE(shell.frame->views.value("chat_ui"), &view);

        shell.core.onPresentAppRequested(&view);
        shell.core.onPresentAppRequested(&other);   // never shown: nothing
        shell.core.onPluginWindowRemoveRequested(&view);
        shell.core.onPresentAppRequested(&view);    // gone: nothing
        shell.core.onPluginWindowRemoveRequested(&view);
        QCOMPARE(shell.frame->calls,
                 (QStringList{"showApp chat_ui", "focusApp chat_ui", "removeApp chat_ui"}));
    }

    void sectionsReachTheFrame()
    {
        Shell shell;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(!apps.isEmpty());

        shell.host.setCurrentSectionIndex(ShellSection::Settings);
        shell.host.setCurrentSectionIndex(ShellSection::Workspace);
        shell.host.setCurrentSectionIndex(ShellSection::AppManager);
        QCOMPARE(shell.frame->calls,
                 (QStringList{"showSettings", "showWorkspace", "focusApp " + apps}));
        // Its app loads on the first visit only.
        QCOMPARE(shell.host.loaded, QStringList{apps});
        QWidget view;
        shell.core.onPluginWindowRequested(&view, apps);
        shell.host.setCurrentSectionIndex(ShellSection::Workspace);
        shell.host.setCurrentSectionIndex(ShellSection::AppManager);
        QCOMPARE(shell.host.loaded, QStringList{apps});
    }

    // Standalone mode has no Package Manager: the workspace instead.
    void aSectionTheHostDoesntOfferLeadsToTheWorkspace()
    {
        Shell shell;
        shell.host.backend.setProperty("availableSections",
            QVariantList{int(ShellSection::Workspace), int(ShellSection::Settings)});
        shell.host.section = ShellSection::PackageManager;
        shell.core.onSectionIndexChanged(ShellSection::PackageManager);
        QCOMPARE(shell.host.section, int(ShellSection::Workspace));
        QCOMPARE(shell.frame->calls, QStringList{"showWorkspace"});
        QVERIFY(shell.host.loaded.isEmpty());
    }

    void theFrameReachesTheHost()
    {
        Shell shell;
        emit shell.frame->closeRequested("chat_ui");
        emit shell.frame->appInFront("notes_ui");
        QCOMPARE(shell.host.unloaded, QStringList{"chat_ui"});
        QCOMPARE(shell.host.visibleApp, QString("notes_ui"));
    }

    void aStoppedAppsPanelGoesToTheFrame()
    {
        Shell shell;
        QWidget view;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        shell.core.onAppStopped(&view, "chat_ui");
        QCOMPARE(shell.frame->calls, (QStringList{"showApp chat_ui", "showStopped chat_ui"}));
        QVERIFY(shell.frame->lastPanel);
        pump();
        QVERIFY(shell.frame->lastPanel);   // the frame's now

        shell.core.onAppStopped(nullptr, "notes_ui");
        QCOMPARE(shell.frame->calls.size(), 2);
    }

    // Word that an earlier view of the app stopped must not cover the view
    // that replaced it, nor reach a view never shown.
    void onlyTheShownViewCanStop()
    {
        Shell shell;
        QWidget earlier, later, never;
        shell.core.onPluginWindowRequested(&earlier, "chat_ui");
        shell.core.onPluginWindowRequested(&later, "chat_ui");
        shell.core.onAppStopped(&earlier, "chat_ui");
        shell.core.onAppStopped(&never, "notes_ui");
        QCOMPARE(shell.frame->calls, (QStringList{"showApp chat_ui", "showApp chat_ui"}));
        shell.core.onAppStopped(&later, "chat_ui");
        QCOMPARE(shell.frame->calls.last(), QString("showStopped chat_ui"));
    }

    void aStoppedPanelNothingHoldsIsDeleted()
    {
        Shell shell;
        shell.frame->holdsStopped = false;
        QWidget view;
        shell.core.onPluginWindowRequested(&view, "chat_ui");
        shell.core.onAppStopped(&view, "chat_ui");
        QVERIFY(shell.frame->lastPanel);
        QTRY_VERIFY(!shell.frame->lastPanel);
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
};

QTEST_MAIN(ShellCoreTest)
#include "shell_core_test.moc"
