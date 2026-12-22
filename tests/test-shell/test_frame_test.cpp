// The test shell's frame on its own, bound to Basecamp's frame service (a
// real FrameService on a fake host, tests/fake_frame_host.h), with no core,
// as legacy_frame_test drives Legacy's: where each app's view, its stopped
// panel and Settings show as what Basecamp holds changes.

#include "FrameClient.h"
#include "ShellViews.h"
#include "TestShellFrame.h"
#include "fake_frame_host.h"

#include <QPointer>
#include <QQuickWidget>
#include <QStackedWidget>
#include <QtTest/QtTest>

namespace {

struct Shell {
    QObject backend;
    TestFrame basecamp;
    FrameClient api{basecamp.service.get()};
    ShellViews views;
    QQuickWidget* settings = new QQuickWidget;
    std::unique_ptr<TestShellFrame> frame;

    // Not built yet: the frame finds what is open already.
    explicit Shell(bool built = true)
    {
        views.setSettings(settings);
        if (built) build();
    }
    void build()
    {
        frame = std::make_unique<TestShellFrame>(ShellFrameParts{&api, &views, &backend, nullptr});
    }
    FrameService& service() { return *basecamp.service; }
    QStackedWidget* pages() const { return frame->findChild<QStackedWidget*>("testShell.pages"); }
    QStackedWidget* workspace() const
    {
        return frame->findChild<QStackedWidget*>("testShell.workspace");
    }
    QWidget* page(const char* name) const { return frame->findChild<QWidget*>(name); }

    // As the host has it: the view, then its row; the row goes, then its
    // view and panel, a turn later.
    QWidget* open(const QString& name)
    {
        auto* view = new QQuickWidget;
        views.setView(name, view);
        service().appOpened(name);
        return view;
    }
    QPointer<QWidget> close(const QString& name)
    {
        QPointer<QWidget> view = views.view(name);
        service().appClosed(name);
        views.remove(name);
        if (view) view->deleteLater();
        return view;
    }
};

} // namespace

class TestFrameTest : public QObject {
    Q_OBJECT

private slots:
    void itStartsOnAnEmptyHome()
    {
        Shell shell;
        QCOMPARE(shell.pages()->currentWidget(), shell.workspace());
        QCOMPARE(shell.workspace()->currentWidget(), shell.page("testShell.home"));
    }

    // A new app comes to the front; the one put in front shows; a closed
    // one leaves the stack before its view goes, and the home shows.
    void theAppInFrontShows()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        QWidget* notes = shell.open("notes_ui");
        QCOMPARE(shell.workspace()->currentWidget(), notes);
        QVERIFY(shell.service().bringToFront("chat_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);

        QVERIFY(shell.close("chat_ui"));
        QCOMPARE(shell.workspace()->indexOf(chat), -1);
        QCOMPARE(shell.workspace()->currentWidget(), shell.page("testShell.home"));
        QVERIFY(shell.workspace()->indexOf(notes) >= 0);
    }

    // An app on its way has no view yet: what shows stays until it comes,
    // or doesn't; the home if what showed goes meanwhile.
    void whatShowsStaysWhileTheFrontComes()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        QVERIFY(shell.service().open("notes_ui"));
        QCOMPARE(shell.service().front(), QString("notes_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);
        QCOMPARE(shell.frame->viewInFront(), chat);
        QWidget* notes = shell.open("notes_ui");
        QCOMPARE(shell.workspace()->currentWidget(), notes);

        QVERIFY(shell.service().open("calc_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), notes);
        shell.service().appFailed("calc_ui");
        QCOMPARE(shell.workspace()->currentWidget(), notes);

        QVERIFY(shell.service().open("calc_ui"));
        QVERIFY(shell.close("notes_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), shell.page("testShell.home"));
        QWidget* calc = shell.open("calc_ui");
        QCOMPARE(shell.workspace()->currentWidget(), calc);
    }

    // Built after apps opened: each in its place, a stopped one's panel,
    // the section shown.
    void itShowsWhatIsOpenAlready()
    {
        Shell shell(false);
        const QString apps = sectionApp(ShellSection::AppManager);
        QWidget* chat = shell.open("chat_ui");
        auto* panel = new QWidget;
        shell.views.setStoppedPanel("chat_ui", panel);
        shell.service().appStopped("chat_ui");
        QVERIFY(shell.service().go("app_manager"));
        QWidget* view = shell.open(apps);
        QCOMPARE(shell.service().section(), QString("app_manager"));

        shell.build();
        QCOMPARE(shell.pages()->currentWidget(), view);
        QCOMPARE(shell.workspace()->currentWidget(), panel);
        QCOMPARE(shell.workspace()->indexOf(chat), -1);
    }

    // A section's app is its section's page, not the workspace's; until it
    // comes, the section shows an empty page.
    void aSectionsAppIsItsSectionsPage()
    {
        Shell shell;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(shell.service().go("app_manager"));
        QCOMPARE(shell.pages()->currentWidget(), shell.page("testShell.waiting"));

        QWidget* view = shell.open(apps);
        QCOMPARE(shell.pages()->currentWidget(), view);
        QCOMPARE(shell.workspace()->indexOf(view), -1);

        QVERIFY(shell.service().go("settings"));
        QCOMPARE(shell.pages()->currentWidget(), shell.settings);
        QVERIFY(shell.service().go("workspace"));
        QCOMPARE(shell.pages()->currentWidget(), shell.workspace());
        QVERIFY(shell.service().go("app_manager"));
        QCOMPARE(shell.pages()->currentWidget(), view);

        QVERIFY(shell.close(apps));
        QCOMPARE(shell.pages()->indexOf(view), -1);
        QCOMPARE(shell.pages()->currentWidget(), shell.page("testShell.waiting"));
    }

    // A section's stopped app: its panel is the page, until the new view.
    void aSectionsStoppedAppShowsItsPanel()
    {
        Shell shell;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(shell.service().go("app_manager"));
        QWidget* view = shell.open(apps);
        auto* panel = new QWidget;
        shell.views.setStoppedPanel(apps, panel);
        shell.service().appStopped(apps);
        QCOMPARE(shell.pages()->currentWidget(), panel);
        QCOMPARE(shell.pages()->indexOf(view), -1);

        shell.service().appGoing(apps);
        QCOMPARE(shell.pages()->indexOf(panel), -1);
        QCOMPARE(shell.pages()->currentWidget(), shell.page("testShell.waiting"));
        shell.views.remove(apps);
        delete view;
        QWidget* again = shell.open(apps);
        QCOMPARE(shell.pages()->currentWidget(), again);
    }

    // An app stopped in front of the one opened after it, or a section's
    // app closing while the app of another section waits beside it: the
    // panel, or the waiting page, shows next, never what is beside it, even
    // for a moment.
    void nothingBesideShowsInPassing()
    {
        Shell shell;
        QList<QWidget*> shown;
        const auto record = [&shown](QStackedWidget* stack) {
            QObject::connect(stack, &QStackedWidget::currentChanged, stack,
                             [&shown, stack](int index) { shown << stack->widget(index); });
        };
        record(shell.workspace());
        record(shell.pages());

        shell.open("chat_ui");
        shell.open("notes_ui");
        QVERIFY(shell.service().bringToFront("chat_ui"));
        auto* panel = new QWidget;
        shell.views.setStoppedPanel("chat_ui", panel);
        shown.clear();
        shell.service().appStopped("chat_ui");
        QCOMPARE(shown, QList<QWidget*>{panel});

        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(shell.service().go("app_manager"));
        QVERIFY(shell.open(apps));
        QVERIFY(shell.open(sectionApp(ShellSection::PackageManager)));
        QCOMPARE(shell.pages()->currentWidget(), shell.views.view(apps));
        shown.clear();
        QVERIFY(shell.close(apps));
        QCOMPARE(shown, QList<QWidget*>{shell.page("testShell.waiting")});
    }

    // A stopped app's panel takes its view's place, shown if it was; the
    // reopened app's new view replaces both, the home meanwhile (not the
    // app beside it).
    void aStoppedAppsPanelTakesItsPlace()
    {
        Shell shell;
        shell.open("notes_ui");
        QWidget* chat = shell.open("chat_ui");
        auto* panel = new QWidget;
        shell.views.setStoppedPanel("chat_ui", panel);
        shell.service().appStopped("chat_ui");
        QCOMPARE(shell.workspace()->currentWidget(), panel);
        QCOMPARE(shell.workspace()->indexOf(chat), -1);

        // Reopened: the old row goes with its panel, then the new view comes.
        shell.service().appGoing("chat_ui");
        QCOMPARE(shell.workspace()->indexOf(panel), -1);
        QCOMPARE(shell.workspace()->currentWidget(), shell.page("testShell.home"));
        shell.views.setStoppedPanel("chat_ui", nullptr);
        delete panel;
        delete chat;
        QWidget* again = shell.open("chat_ui");
        QCOMPARE(shell.workspace()->currentWidget(), again);
    }

    // The QML view shown, for the shortcuts: the app's in front, Settings',
    // none on the home; and notices float over the pages.
    void itSaysWhichViewIsInFront()
    {
        Shell shell;
        QSignalSpy changed(shell.frame.get(), &ShellFrame::viewInFrontChanged);
        QCOMPARE(shell.frame->viewInFront(), nullptr);
        QWidget* chat = shell.open("chat_ui");
        QCOMPARE(shell.frame->viewInFront(), chat);
        QCOMPARE(changed.size(), 1);
        QVERIFY(shell.service().go("settings"));
        QCOMPARE(shell.frame->viewInFront(), shell.settings);
        QCOMPARE(changed.size(), 2);
        QCOMPARE(shell.frame->contentArea(), shell.pages());
    }
};

QTEST_MAIN(TestFrameTest)
#include "test_frame_test.moc"
