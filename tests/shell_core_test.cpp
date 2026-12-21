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

#include <QHash>
#include <QPointer>
#include <QQuickWidget>
#include <QShortcut>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

class FakeHost : public IShellHost {
public:
    QObject backend;
    int section = ShellSection::Workspace;
    QStringList loaded, unloaded, restarted;
    QString visibleApp;
    IShellObserver* observer = nullptr;
    QTemporaryDir themes;

    QObject* backendObject() override { return &backend; }
    int currentSectionIndex() const override { return section; }
    // As MainUIBackend: told only of a change.
    void setCurrentSectionIndex(int index) override
    {
        if (index == section) return;
        section = index;
        if (observer) observer->onSectionIndexChanged(index);
    }
    void loadUiModule(const QString& name) override { loaded << name; }
    void unloadUiModule(const QString& name) override { unloaded << name; }
    void restartUiModule(const QString& name) override { restarted << name; }
    void setCurrentVisibleApp(const QString& name) override { visibleApp = name; }
    QString displayNameFor(const QString& name) const override { return name; }
    QString themesDirectory() const override { return themes.path(); }
    void setObserver(IShellObserver* o) override { observer = o; }
};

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
    bool showStopped(const QString& name, QWidget* panel) override
    {
        calls << "showStopped " + name;
        lastPanel = panel;
        if (holdsStopped) panel->setParent(this);
        return holdsStopped;
    }
    bool keepsOpen(const QString& name) const override { return kept.contains(name); }
    void showWorkspace() override { calls << "showWorkspace"; }
    void showSettings() override { calls << "showSettings"; }
    QQuickWidget* viewInFront() const override { return front; }
    QWidget* contentArea() const override { return area; }
};

struct Shell {
    FakeHost host;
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
        shell.core.onAppStopped(&view, "chat_ui");
        QCOMPARE(shell.frame->calls, QStringList{"showStopped chat_ui"});
        QVERIFY(shell.frame->lastPanel);
        pump();
        QVERIFY(shell.frame->lastPanel);   // the frame's now

        shell.core.onAppStopped(nullptr, "notes_ui");
        QCOMPARE(shell.frame->calls.size(), 1);
    }

    void aStoppedPanelNothingHoldsIsDeleted()
    {
        Shell shell;
        shell.frame->holdsStopped = false;
        QWidget view;
        shell.core.onAppStopped(&view, "chat_ui");
        QVERIFY(shell.frame->lastPanel);
        QTRY_VERIFY(!shell.frame->lastPanel);
    }

    // The shortcuts in force are those of the frame's view in front.
    void shortcutsFollowTheViewInFront()
    {
        Shell shell;
        shell.core.show();
        auto* pane = new QQuickWidget(shell.frame);
        pane->setSource(QUrl(QStringLiteral("data:text/plain,") + QString::fromUtf8(QByteArray(
            "import QtQuick\nItem { Shortcut { sequence: \"Ctrl+K\" } }\n").toPercentEncoding())));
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

    void theHostLetsGoOfTheCore()
    {
        FakeHost host;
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
