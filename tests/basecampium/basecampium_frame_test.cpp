// Basecampium's frame on its own, bound to Basecamp's frame service (a real
// FrameService on a fake host, tests/fake_frame_host.h), with no core, as
// legacy_frame_test drives Legacy's: the tab bar has the New tab, a tab for
// each open app and Settings while it shows, the tab of what shows marked; a
// click on a tab asks Basecamp to show it; and each app's view, its stopped
// panel and Settings show where Basecamp says. Its QML contexts carry
// shell-preview's fixture backend, for the New tab's `backend.home`.

#include "BasecampiumFrame.h"
#include "FixtureBackend.h"
#include "FrameClient.h"
#include "ShellViews.h"
#include "fake_frame_host.h"

#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

QJsonObject fixture()
{
    QFile file(QStringLiteral(PREVIEW_FIXTURE));
    if (!file.open(QIODevice::ReadOnly)) qFatal("no fixture at %s", PREVIEW_FIXTURE);
    return QJsonDocument::fromJson(file.readAll()).object();
}

// By the QObject tree, then the item tree: a Repeater's items are only in
// the second.
QQuickItem* findIn(QQuickWidget* view, const QString& objectName)
{
    auto* root = view ? qobject_cast<QQuickItem*>(view->rootObject()) : nullptr;
    if (!root) return nullptr;
    if (auto* found = root->findChild<QQuickItem*>(objectName)) return found;
    const auto walk = [&objectName](const auto& self, QQuickItem* item) -> QQuickItem* {
        const auto children = item->childItems();
        for (QQuickItem* child : children) {
            if (child->objectName() == objectName) return child;
            if (QQuickItem* found = self(self, child)) return found;
        }
        return nullptr;
    };
    return walk(walk, root);
}

// The app side's hot-reload view as the shell sees it: it replaces its
// QQuickWidget on every save, and says so.
class ReloadingView : public QWidget {
    Q_OBJECT
public:
    QQuickWidget* view = nullptr;
    void load(QQuickWidget* next)
    {
        delete std::exchange(view, next);
        next->setParent(this);
        next->setGeometry(rect());
        next->show();
        emit viewReplaced(next);
    }

signals:
    void viewReplaced(QQuickWidget* view);

protected:
    void resizeEvent(QResizeEvent*) override
    {
        if (view) view->setGeometry(rect());
    }
};

struct Shell {
    FixtureBackend backend{fixture()};
    TestFrame basecamp;
    FrameClient api{basecamp.service.get()};
    ShellViews views;
    QQuickWidget* settings = new QQuickWidget;
    std::unique_ptr<BasecampiumFrame> frame;

    // Not built yet: the frame finds what is open already.
    explicit Shell(bool built = true)
    {
        basecamp.host->titles = {{"chat_ui", "Chat"}, {"notes_ui", "Notes"}};
        views.setSettings(settings);
        if (built) build();
    }
    void build()
    {
        frame = std::make_unique<BasecampiumFrame>(ShellFrameParts{&api, &views, &backend, nullptr});
        frame->resize(1280, 800);
        frame->show();
    }
    FrameService& service() { return *basecamp.service; }
    QStackedWidget* pages() const { return frame->findChild<QStackedWidget*>("basecampium.pages"); }
    QStackedWidget* workspace() const
    {
        return frame->findChild<QStackedWidget*>("basecampium.workspace");
    }
    QWidget* page(const char* name) const { return frame->findChild<QWidget*>(name); }
    QQuickWidget* tabsView() const { return frame->findChild<QQuickWidget*>("basecampium.tabsView"); }
    QQuickWidget* newTab() const { return frame->findChild<QQuickWidget*>("basecampium.newTabView"); }
    QQuickItem* bar() const { return findIn(tabsView(), "basecampium.tabBar"); }
    QQuickItem* tab(const QString& name) const { return findIn(tabsView(), name); }

    // The tabs' labels, in order, and the marked one's.
    QStringList tabs() const
    {
        QStringList labels;
        const int count = bar()->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem* tab = nullptr;
            QMetaObject::invokeMethod(bar(), "itemAt", Q_RETURN_ARG(QQuickItem*, tab), Q_ARG(int, i));
            labels << (tab ? tab->property("text").toString() : QString());
        }
        return labels;
    }
    QString marked() const
    {
        auto* current = bar()->property("currentItem").value<QQuickItem*>();
        return current ? current->property("text").toString() : QString();
    }

    // Where it is drawn, once a frame is: a person clicks what they see,
    // after the tabs are laid out again. QQuickWidget renders offscreen, so
    // the click goes to the widget. False if it isn't there to click.
    bool click(QQuickItem* item) const
    {
        tabsView()->grabFramebuffer();
        if (!item || !item->isVisible() || item->width() <= 0) return false;
        const QPoint centre = item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
        if (!tabsView()->rect().contains(centre)) return false;
        QTest::mouseClick(tabsView(), Qt::LeftButton, {}, centre);
        return true;
    }

    // As the host has it: the view, then its row; the row goes, then its
    // view and panel, a turn later.
    QWidget* open(const QString& name, QWidget* view = new QQuickWidget)
    {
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

class BasecampiumFrameTest : public QObject {
    Q_OBJECT

private slots:
    // The New tab, marked, shows Home's Welcome page; the core's shortcuts
    // bind to it (Ctrl+K, search).
    void itStartsOnTheNewTab()
    {
        Shell shell;
        QVERIFY2(shell.tabsView()->errors().isEmpty(), qPrintable(shell.tabsView()->errors().value(0).toString()));
        QVERIFY2(shell.newTab()->errors().isEmpty(), qPrintable(shell.newTab()->errors().value(0).toString()));
        QCOMPARE(shell.tabs(), QStringList{"New tab"});
        QCOMPARE(shell.marked(), QString("New tab"));
        QCOMPARE(shell.pages()->currentWidget(), shell.workspace());
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QVERIFY(findIn(shell.newTab(), "welcomePage.page"));
        QCOMPARE(shell.frame->viewInFront(), shell.newTab());
        QCOMPARE(shell.frame->contentArea(), shell.pages());
        // As tall as its tabs.
        QVERIFY(shell.tabsView()->height() > 0);
        QCOMPARE(shell.tabsView()->height(), qCeil(shell.tabsView()->rootObject()->property("implicitHeight").toReal()));
    }

    // Each open app has a tab, by its title; the one in front is marked and
    // shows; a closed one's tab and view go, and the New tab shows.
    void eachOpenAppHasATab()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        QWidget* notes = shell.open("notes_ui");
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Chat", "Notes"}));
        QCOMPARE(shell.marked(), QString("Notes"));
        QCOMPARE(shell.workspace()->currentWidget(), notes);
        QVERIFY(shell.service().bringToFront("chat_ui"));
        QCOMPARE(shell.marked(), QString("Chat"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);

        QVERIFY(shell.close("chat_ui"));
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Notes"}));
        QCOMPARE(shell.workspace()->indexOf(chat), -1);
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.marked(), QString("New tab"));
    }

    // A click on a tab asks Basecamp; what Basecamp shows is marked.
    void aClickOnATabShowsIt()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        shell.open("notes_ui");
        QVERIFY(shell.click(shell.tab("basecampium.tab.chat_ui")));
        QCOMPARE(shell.service().front(), QString("chat_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);
        QCOMPARE(shell.marked(), QString("Chat"));

        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QCOMPARE(shell.service().front(), QString());
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.marked(), QString("New tab"));
        QCOMPARE(shell.frame->viewInFront(), shell.newTab());
    }

    // The arrow keys move between the tabs: the one they mark shows.
    void theArrowsShowTheTabTheyMark()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        shell.open("notes_ui");
        shell.frame->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(shell.frame.get()));
        QQuickItem* notes = shell.tab("basecampium.tab.notes_ui");
        QVERIFY(notes);
        shell.tabsView()->setFocus();
        notes->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(shell.tabsView(), Qt::Key_Left);
        QCOMPARE(shell.marked(), QString("Chat"));
        QCOMPARE(shell.service().front(), QString("chat_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);
        QTest::keyClick(shell.tabsView(), Qt::Key_Left);
        QCOMPARE(shell.marked(), QString("New tab"));
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        // Basecamp's own changes are followed still.
        QVERIFY(shell.service().bringToFront("notes_ui"));
        QCOMPARE(shell.marked(), QString("Notes"));
    }

    // On the press, as the mark moves: a held key goes on from tab to tab,
    // and focus may leave before the release. With Alt, Ctrl or Shift they
    // are someone else's.
    void onlyPlainArrowsMoveBetweenTabsAndOnThePress()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        QWidget* notes = shell.open("notes_ui");
        shell.frame->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(shell.frame.get()));
        QQuickItem* tab = shell.tab("basecampium.tab.notes_ui");
        QVERIFY(tab);
        shell.tabsView()->setFocus();
        tab->forceActiveFocus(Qt::TabFocusReason);
        for (const auto modifier : {Qt::AltModifier, Qt::ControlModifier, Qt::ShiftModifier}) {
            QTest::keyClick(shell.tabsView(), Qt::Key_Left, modifier);
            QCOMPARE(shell.marked(), QString("Notes"));
            QCOMPARE(shell.workspace()->currentWidget(), notes);
        }
        // macOS counts the arrows as keypad keys.
        QTest::keyPress(shell.tabsView(), Qt::Key_Left, Qt::KeypadModifier);
        QCOMPARE(shell.marked(), QString("Chat"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);
        QTest::keyPress(shell.tabsView(), Qt::Key_Left);
        QCOMPARE(shell.marked(), QString("New tab"));
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        // The first tab: nothing before it.
        QTest::keyPress(shell.tabsView(), Qt::Key_Left);
        QCOMPARE(shell.marked(), QString("New tab"));
        QTest::keyPress(shell.tabsView(), Qt::Key_Right);
        QCOMPARE(shell.marked(), QString("Chat"));
        QCOMPARE(shell.workspace()->currentWidget(), chat);
    }

    // From Settings, the New tab brings the workspace back with the home.
    void theNewTabLeavesASection()
    {
        Shell shell;
        shell.open("chat_ui");
        QVERIFY(shell.service().go("settings"));
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Chat", "Settings"}));
        QCOMPARE(shell.marked(), QString("Settings"));
        QCOMPARE(shell.pages()->currentWidget(), shell.settings);

        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QCOMPARE(shell.service().section(), QString("workspace"));
        QCOMPARE(shell.service().front(), QString());
        QCOMPARE(shell.pages()->currentWidget(), shell.workspace());
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Chat"}));
        QCOMPARE(shell.marked(), QString("New tab"));
    }

    // So does an app's tab. What was in front behind Settings doesn't show
    // on the way, even for a moment.
    void aTabLeavesSettings()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        QWidget* notes = shell.open("notes_ui");
        QList<QWidget*> shown;
        QObject::connect(shell.pages(), &QStackedWidget::currentChanged, shell.pages(), [&shown, &shell] {
            QWidget* page = shell.pages()->currentWidget();
            shown << (page == shell.workspace() ? shell.workspace()->currentWidget() : page);
        });
        QObject::connect(shell.workspace(), &QStackedWidget::currentChanged, shell.workspace(), [&shown, &shell] {
            if (shell.pages()->currentWidget() == shell.workspace()) shown << shell.workspace()->currentWidget();
        });

        QVERIFY(shell.service().go("settings"));
        QCOMPARE(shown, QList<QWidget*>{shell.settings});
        shown.clear();
        QVERIFY(shell.click(shell.tab("basecampium.tab.chat_ui")));
        QCOMPARE(shell.service().section(), QString("workspace"));
        QCOMPARE(shown, QList<QWidget*>{chat});
        QCOMPARE(shell.marked(), QString("Chat"));

        // The one in front already, too.
        QVERIFY(shell.service().go("settings"));
        shown.clear();
        QVERIFY(shell.click(shell.tab("basecampium.tab.chat_ui")));
        QCOMPARE(shell.service().section(), QString("workspace"));
        QCOMPARE(shown, QList<QWidget*>{chat});

        QVERIFY(shell.service().bringToFront("notes_ui"));
        QVERIFY(shell.service().go("settings"));
        shown.clear();
        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QVERIFY(!shown.contains(notes));
        QCOMPARE(shown, QList<QWidget*>{shell.newTab()});
    }

    // A section's app is its section's page, with its own tab, which shows
    // its section; until it comes, the section shows a waiting page.
    void aSectionsAppIsItsSectionsPage()
    {
        Shell shell;
        const QString apps = sectionApp(ShellSection::AppManager);
        shell.basecamp.host->titles.insert(apps, "Applications");
        QVERIFY(shell.service().go("app_manager"));
        QCOMPARE(shell.pages()->currentWidget(), shell.page("basecampium.waiting"));

        QWidget* view = shell.open(apps);
        QCOMPARE(shell.pages()->currentWidget(), view);
        QCOMPARE(shell.workspace()->indexOf(view), -1);
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Applications"}));
        QCOMPARE(shell.marked(), QString("Applications"));

        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QCOMPARE(shell.pages()->currentWidget(), shell.workspace());
        QVERIFY(shell.click(shell.tab("basecampium.tab." + apps)));
        QCOMPARE(shell.service().section(), QString("app_manager"));
        QCOMPARE(shell.pages()->currentWidget(), view);

        QVERIFY(shell.close(apps));
        QCOMPARE(shell.pages()->indexOf(view), -1);
        QCOMPARE(shell.pages()->currentWidget(), shell.page("basecampium.waiting"));
    }

    // An app on its way has no view yet: what shows stays until it comes,
    // or doesn't; the New tab if what showed goes meanwhile.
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
        QCOMPARE(shell.marked(), QString("Notes"));

        QVERIFY(shell.service().open("calc_ui"));
        shell.service().appFailed("calc_ui");
        QCOMPARE(shell.workspace()->currentWidget(), notes);
        QCOMPARE(shell.marked(), QString("Notes"));

        QVERIFY(shell.service().open("calc_ui"));
        QVERIFY(shell.close("notes_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QWidget* calc = shell.open("calc_ui");
        QCOMPARE(shell.workspace()->currentWidget(), calc);
    }

    // The mark follows what shows: an app on its way has no tab yet.
    void whatShowsIsMarkedWhileAnAppComes()
    {
        Shell shell;
        QVERIFY(shell.service().open("chat_ui"));
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.marked(), QString("New tab"));
        shell.open("chat_ui");
        QCOMPARE(shell.marked(), QString("Chat"));

        QVERIFY(shell.service().open("notes_ui"));
        QCOMPARE(shell.marked(), QString("Chat"));
        QVERIFY(shell.service().go("settings"));
        QCOMPARE(shell.marked(), QString("Settings"));
        QVERIFY(shell.service().go("workspace"));
        QCOMPARE(shell.marked(), QString("Chat"));
    }

    // A click on the New tab shows it while an app is on its way too; the
    // app comes to the front once it is here all the same.
    void theNewTabShowsWhileAnAppComes()
    {
        Shell shell;
        shell.open("chat_ui");
        QVERIFY(shell.service().open("notes_ui"));
        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.marked(), QString("New tab"));
        QCOMPARE(shell.frame->viewInFront(), shell.newTab());

        // Another tab meanwhile, and back.
        QVERIFY(shell.click(shell.tab("basecampium.tab.chat_ui")));
        QCOMPARE(shell.marked(), QString("Chat"));
        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QCOMPARE(shell.marked(), QString("New tab"));

        QWidget* notes = shell.open("notes_ui");
        QCOMPARE(shell.workspace()->currentWidget(), notes);
        QCOMPARE(shell.marked(), QString("Notes"));

        // From Settings, and an app that doesn't come.
        QVERIFY(shell.service().open("calc_ui"));
        QVERIFY(shell.service().go("settings"));
        QVERIFY(shell.click(shell.tab("basecampium.newTab")));
        QCOMPARE(shell.service().section(), QString("workspace"));
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.marked(), QString("New tab"));
        shell.service().appFailed("calc_ui");
        QCOMPARE(shell.workspace()->currentWidget(), shell.newTab());
        QCOMPARE(shell.marked(), QString("New tab"));
    }

    // A section waiting for its app says so, under a tab with its name.
    void aSectionHasATabWhileItsAppComes()
    {
        Shell shell;
        shell.open("chat_ui");
        QVERIFY(shell.service().go("app_manager"));
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Chat", "App Manager"}));
        QCOMPARE(shell.marked(), QString("App Manager"));
        auto* waiting = shell.frame->findChild<QLabel*>("basecampium.waiting");
        QVERIFY(waiting);
        QCOMPARE(shell.pages()->currentWidget(), waiting);
        QVERIFY(!waiting->text().isEmpty());
        QVERIFY(shell.service().go("package_manager"));
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Chat", "Package Manager"}));
        QCOMPARE(shell.marked(), QString("Package Manager"));

        const QString packages = sectionApp(ShellSection::PackageManager);
        shell.basecamp.host->titles.insert(packages, "Packages");
        shell.open(packages);
        QCOMPARE(shell.tabs(), (QStringList{"New tab", "Chat", "Packages"}));
        QCOMPARE(shell.marked(), QString("Packages"));
    }

    // The core binds the shortcuts of the view in front again each time it
    // may be another: an app over an app, a page over a page.
    void itSaysWhenTheViewInFrontChanges()
    {
        Shell shell;
        QWidget* chat = shell.open("chat_ui");
        QWidget* notes = shell.open("notes_ui");
        QSignalSpy changed(shell.frame.get(), &ShellFrame::viewInFrontChanged);
        QVERIFY(shell.service().bringToFront("chat_ui"));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(shell.frame->viewInFront(), chat);
        QVERIFY(shell.service().go("settings"));
        QCOMPARE(changed.size(), 2);
        QCOMPARE(shell.frame->viewInFront(), shell.settings);
        QVERIFY(shell.service().go("workspace"));
        QCOMPARE(changed.size(), 3);
        QVERIFY(shell.service().bringToFront("notes_ui"));
        QCOMPARE(changed.size(), 4);
        QCOMPARE(shell.frame->viewInFront(), notes);
    }

    // At a phone's width the tabs are its size to touch, and the New tab's
    // greeting fits on one line.
    void theTabsAndTheNewTabFollowTheirWidth()
    {
        Shell shell;
        QQuickItem* tab = shell.tab("basecampium.newTab");
        QQuickItem* greeting = findIn(shell.newTab(), "welcomePage.greeting");
        QVERIFY(tab && greeting);
        QVERIFY(tab->height() < 44);
        shell.frame->resize(390, 800);
        QTRY_COMPARE(tab->height(), 44.0);
        QTRY_COMPARE(shell.tabsView()->height(), qCeil(shell.tabsView()->rootObject()->property("implicitHeight").toReal()));
        QTRY_COMPARE(greeting->property("lineCount").toInt(), 1);
    }

    // Each app's view is told its width and its place in the window. An app
    // run from its sources is in a container, which has a new view after
    // each save.
    void anAppsViewFollowsItsWidth()
    {
        QTemporaryDir dir;
        QFile qml(dir.filePath("App.qml"));
        QVERIFY(qml.open(QIODevice::WriteOnly));
        qml.write("import QtQuick\nimport Logos.Theme\n"
                  "Item { property real seen: Theme.viewWidth; property size window: Theme.windowSize }\n");
        qml.close();
        const auto makeView = [&qml] {
            auto* view = new QQuickWidget;
            view->setResizeMode(QQuickWidget::SizeRootObjectToView);
            view->setSource(QUrl::fromLocalFile(qml.fileName()));
            return view;
        };
        const auto seen = [](QQuickWidget* view) { return view->rootObject()->property("seen").toInt(); };
        const auto window = [](QQuickWidget* view) { return view->rootObject()->property("window").toSize(); };

        Shell shell;
        auto* chat = makeView();
        shell.open("chat_ui", chat);
        QTRY_COMPARE(seen(chat), 1280);
        shell.frame->resize(390, 800);
        QTRY_COMPARE(seen(chat), 390);
        QCOMPARE(window(chat), QSize(390, 800));

        auto* notes = new ReloadingView;
        notes->load(makeView());
        shell.open("notes_ui", notes);
        QTRY_COMPARE(seen(notes->view), 390);
        notes->load(makeView());
        QTRY_COMPARE(seen(notes->view), 390);
        QCOMPARE(window(notes->view), QSize(390, 800));
    }

    // The view in front, for the shortcuts, is the one in the container.
    void anAppRunFromItsSourcesHasItsShortcuts()
    {
        Shell shell;
        auto* notes = new ReloadingView;
        notes->load(new QQuickWidget);
        shell.open("notes_ui", notes);
        QCOMPARE(shell.workspace()->currentWidget(), notes);
        QCOMPARE(shell.frame->viewInFront(), notes->view);
        notes->load(new QQuickWidget);
        QCOMPARE(shell.frame->viewInFront(), notes->view);
    }

    // Built after apps opened: each in its place, with its tab, a stopped
    // one's panel, the section shown.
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

        shell.build();
        QCOMPARE(shell.pages()->currentWidget(), view);
        QCOMPARE(shell.workspace()->currentWidget(), panel);
        QCOMPARE(shell.workspace()->indexOf(chat), -1);
        QCOMPARE(shell.tabs().size(), 3);
    }

    // A stopped app's panel takes its view's place, shown if it was; the
    // reopened app's new view replaces both, the New tab meanwhile (not the
    // app beside it, even for a moment).
    void aStoppedAppsPanelTakesItsPlace()
    {
        Shell shell;
        shell.open("notes_ui");
        QWidget* chat = shell.open("chat_ui");
        QList<QWidget*> shown;
        QObject::connect(shell.workspace(), &QStackedWidget::currentChanged, shell.workspace(),
                         [&shown, &shell](int index) { shown << shell.workspace()->widget(index); });
        auto* panel = new QWidget;
        shell.views.setStoppedPanel("chat_ui", panel);
        shell.service().appStopped("chat_ui");
        QCOMPARE(shown, QList<QWidget*>{panel});
        QCOMPARE(shell.marked(), QString("Chat"));
        QCOMPARE(shell.workspace()->indexOf(chat), -1);

        // Reopened: the old row goes with its panel, then the new view comes.
        shown.clear();
        shell.service().appGoing("chat_ui");
        QCOMPARE(shown, QList<QWidget*>{shell.newTab()});
        QCOMPARE(shell.workspace()->indexOf(panel), -1);
        shell.views.setStoppedPanel("chat_ui", nullptr);
        delete panel;
        delete chat;
        QWidget* again = shell.open("chat_ui");
        QCOMPARE(shell.workspace()->currentWidget(), again);
    }
};

QTEST_MAIN(BasecampiumFrameTest)
#include "basecampium_frame_test.moc"
