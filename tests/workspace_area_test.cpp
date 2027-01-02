// srcdeps: WorkspaceArea.cpp ShellDevQml.cpp
// libdeps: Logos::DesignSystem
//
// Unit tests for WorkspaceArea.
// Verifies dock lifecycle, widget ownership, tab bar state, and
// wheel/close behavior.
//
//   nix build .#unit-tests -L
#include "WorkspaceArea.h"

#include <ThemeStore.h>

#include <QtTest/QtTest>
#include <QApplication>
#include <QDockWidget>
#include <QLabel>
#include <QPointer>
#include <QSignalSpy>
#include <QIcon>
#include <QPixmap>
#include <QQuickItem>
#include <QQmlContext>
#include <QQuickWidget>
#include <QStackedWidget>
#include <QPointingDevice>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QScopeGuard>
#include <QTemporaryDir>

#include <functional>
#include <memory>

namespace {

// Let QTimer::singleShot(0, ...) callbacks run — WorkspaceArea uses them
// heavily to style tab bars after adds/removes.
void processDeferred()
{
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
}

// The app side's hot-reload view as the shell sees it: it replaces its
// QQuickWidget on every save, and says so.
class ReloadingView : public QWidget {
    Q_OBJECT
public:
    explicit ReloadingView(std::function<QQuickWidget*()> make) : m_make(std::move(make)) { reload(); }
    QQuickWidget* view() const { return m_view; }
    void reload()
    {
        delete m_view;
        m_view = m_make();
        m_view->setParent(this);
        emit viewReplaced(m_view);
    }

signals:
    void viewReplaced(QQuickWidget* view);

private:
    std::function<QQuickWidget*()> m_make;
    QQuickWidget* m_view = nullptr;
};

QWidget* makePluginWidget(const QString& label)
{
    auto* w = new QLabel(label);
    w->setObjectName("pluginWidget_" + label);
    w->setAttribute(Qt::WA_DontShowOnScreen);
    return w;
}

QTabBar* tabBarOf(WorkspaceArea& ws)
{
    const auto bars = ws.findChildren<QTabBar*>();
    return bars.isEmpty() ? nullptr : bars.first();
}

// The tab bars that a person sees, without those that an app has inside: Qt keeps a bar that it does not need, hidden.
QList<QTabBar*> shownBars(const WorkspaceArea& ws)
{
    QList<QTabBar*> bars = ws.findChildren<QTabBar*>(Qt::FindDirectChildrenOnly);
    bars.removeIf([](const QTabBar* bar) { return bar->isHidden(); });
    return bars;
}

QRect welcomePageIn(const WorkspaceArea& ws)
{
    return QRect(ws.welcomePageWidget()->mapTo(&ws, QPoint()), ws.welcomePageWidget()->size());
}

QRect belowTheTabsOf(const WorkspaceArea& ws)
{
    return ws.rect().adjusted(0, shownBars(ws).first()->height(), 0, 0);
}

int dockCount(WorkspaceArea& ws)
{
    // Flush deleteLater() so a just-removed dock doesn't inflate the count.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    int count = 0;
    for (auto* dock : ws.findChildren<QDockWidget*>()) {
        if (dock->objectName() == QLatin1String("__phantom_tab_placeholder__"))
            continue;
        ++count;
    }
    return count;
}

int tabIndexFor(QTabBar* bar, const QString& text)
{
    for (int i = 0; i < bar->count(); ++i)
        if (bar->tabText(i) == text) return i;
    return -1;
}

void toggleLayoutMode(WorkspaceArea& ws)
{
    QTest::keyClick(&ws, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
    for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
}

// A workspace with apps, and the one that is in front: what `activeAppChanged` said last, or nobody once that one is closed, as
// UIPluginManager keeps it. The apps' tabs are named after them, or all `label`.
struct AppInFront {
    AppInFront(WorkspaceArea& workspace, const QStringList& apps, const QString& label = {}) : ws(workspace)
    {
        QObject::connect(&ws, &WorkspaceArea::activeAppChanged, &ws, [this](const QString& app) { name = app; });
        ws.resize(1200, 700);
        ws.show();
        settle();
        for (const QString& app : apps) {
            auto* w = new QWidget;
            w->setFocusPolicy(Qt::StrongFocus);   // as the widgets of the apps' views
            widgets.insert(app, w);
            ws.addPluginDock(w, app, label.isEmpty() ? "App " + app : label);
            settle();
            name = app;                           // the host says it when an app is opened
        }
    }
    void settle() { for (int i = 0; i < 20; ++i) QCoreApplication::processEvents(); }
    void close(const QString& app)
    {
        ws.removePluginDock(app);
        if (name == app) name.clear();
        settle();
    }
    // The app that a person sees, by its widget: with tabs there is one at most.
    QString onScreen() const
    {
        for (auto it = widgets.cbegin(); it != widgets.cend(); ++it)
            if (!it.value()->visibleRegion().isEmpty()) return it.key();
        return {};
    }
    // Clicks each tab that a person sees, from left to right; the apps that came, and `then` at each of them.
    QStringList clickEachTab(const std::function<void(int tab)>& then)
    {
        QStringList seen;
        QTabBar* bar = tabBarOf(ws);
        for (int i = 0; i < bar->count(); ++i) {
            if (!bar->isTabVisible(i)) continue;
            QTest::mouseClick(bar, Qt::LeftButton, {}, bar->tabRect(i).center());
            settle();
            const QString app = onScreen();
            if (app.isEmpty()) continue;   // the welcome page
            seen << app;
            then(i);
        }
        return seen;
    }

    WorkspaceArea& ws;
    QHash<QString, QWidget*> widgets;
    QString name;
};

// The tabs as a person sees them: Welcome as "W", hidden ones left out.
QString shownOrder(QTabBar* bar)
{
    QStringList out;
    for (int i = 0; i < bar->count(); ++i) {
        if (!bar->isTabVisible(i)) continue;
        out << (bar->tabText(i) == QLatin1String("Welcome") ? QStringLiteral("W") : bar->tabText(i));
    }
    return out.join(QLatin1Char(' '));
}

// Drags tab `index` to `to` a step at a time, the event loop running between
// steps as for a person's mouse; `eachStep` looks at the bar after each.
void dragTab(QTabBar* bar, int index, QPoint to,
             const std::function<void()>& eachStep = {})
{
    const QPoint from = bar->tabRect(index).center();
    QTest::mousePress(bar, Qt::LeftButton, {}, from);
    const int steps = 24;
    for (int s = 1; s <= steps; ++s) {
        QTest::mouseMove(bar, from + (to - from) * s / steps);
        processDeferred();
        if (eachStep) eachStep();
    }
    QTest::mouseRelease(bar, Qt::LeftButton, {}, to);
    processDeferred();
}

void dragTab(QTabBar* bar, const QString& text, QPoint to,
             const std::function<void()>& eachStep = {})
{
    dragTab(bar, tabIndexFor(bar, text), to, eachStep);
}

} // namespace

class WorkspaceAreaTest : public QObject {
    Q_OBJECT

private slots:
    // --- Basic lifecycle ---------------------------------------------------

    void addSingleDockCreatesDockChild()
    {
        WorkspaceArea ws;
        QCOMPARE(dockCount(ws), 0);

        QWidget* w = makePluginWidget("A");
        ws.addPluginDock(w, "A");

        QCOMPARE(dockCount(ws), 1);
        QVERIFY(ws.dockFor("A") != nullptr);
        QCOMPARE(ws.nameForWidget(w), QString("A"));
    }

    void addSecondDockTabifiesWithFirst()
    {
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QCOMPARE(dockCount(ws), 2);
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->count(), 2);
        QVERIFY(tabIndexFor(bar, "A") >= 0);
        QVERIFY(tabIndexFor(bar, "B") >= 0);
    }

    void addWithDuplicateNameActivatesExisting()
    {
        WorkspaceArea ws;
        QWidget* first = makePluginWidget("A");
        QWidget* second = makePluginWidget("A");

        ws.addPluginDock(first, "A");
        ws.addPluginDock(second, "A");   // duplicate → activate existing
        processDeferred();

        QCOMPARE(dockCount(ws), 1);
        QVERIFY(ws.dockFor("A") != nullptr);
        // First is registered under "A"; second was never adopted.
        // We assert via nameForWidget (semantic API) rather than
        // dock->widget() (which is now a DockCard wrapper).
        QCOMPARE(ws.nameForWidget(first), QString("A"));
        QCOMPARE(ws.nameForWidget(second), QString());

        // `second` is orphaned (never adopted by any dock). Delete it
        // ourselves — no reparenting happened so there's no race.
        delete second;
    }

    void anAppShownAgainLosesItsStoppedPanel()
    {
        WorkspaceArea ws;
        ws.resize(800, 600);
        ws.show();
        QWidget* app = makePluginWidget("A");
        ws.addPluginDock(app, "A");
        ws.addPluginDock(makePluginWidget("B"), "B");   // the person is in another app
        processDeferred();
        const auto tabInFront = [&ws] {
            const QTabBar* bar = tabBarOf(ws);
            return bar ? bar->tabText(bar->currentIndex()) : QString();
        };
        ws.activatePluginDock(QStringLiteral("B"));
        processDeferred();
        QCOMPARE(tabInFront(), QString("B"));
        const QPointer<QWidget> panel = new QWidget;
        QVERIFY(ws.showStoppedPanel(app, panel));
        processDeferred();
        QVERIFY(app->isHidden() && !panel->isHidden());

        QVERIFY(!ws.addPluginDock(app, "A"));
        processDeferred();
        QCOMPARE(dockCount(ws), 2);   // which deletes what waits for it
        QVERIFY(!panel);
        QCOMPARE(tabInFront(), QString("B"));   // and stays there
        QVERIFY(ws.addPluginDock(app, "A"));   // no panel: it is shown
        processDeferred();
        QCOMPARE(tabInFront(), QString("A"));
        QVERIFY(!app->isHidden());
        QCOMPARE(ws.nameForWidget(app), QString("A"));
    }

    void anAppThatComesBehindLeavesTheFrontAlone_data()
    {
        QTest::addColumn<QStringList>("open");
        QTest::addColumn<bool>("sideBySide");
        QTest::newRow("the welcome page") << QStringList{} << false;
        QTest::newRow("another app") << QStringList{"A", "B"} << false;
        QTest::newRow("the app that is worked in, side by side") << QStringList{"A", "B"} << true;
    }

    // Its view came by itself, and the person has done something meanwhile [G1517].
    void anAppThatComesBehindLeavesTheFrontAlone()
    {
        QFETCH(QStringList, open);
        QFETCH(bool, sideBySide);
        QObject backend;   // with the Welcome page's tab
        WorkspaceArea ws(&backend);
        AppInFront front(ws, open);
        const QString before = open.isEmpty() ? QString() : open.first();
        if (sideBySide) toggleLayoutMode(ws);
        if (!before.isEmpty()) ws.activatePluginDock(before);
        front.settle();
        QCOMPARE(front.name, before);
        QSignalSpy changes(&ws, &WorkspaceArea::activeAppChanged);

        auto* late = new QWidget;
        front.widgets.insert("late", late);
        QVERIFY(ws.addPluginDock(late, "late", "App late", true));
        front.settle();
        QCOMPARE(front.name, before);
        for (const auto& change : changes) QCOMPARE(change.first().toString(), before);   // not for a moment: it says who may ask for a file
        QCOMPARE(ws.dockOrder(), open + QStringList{"late"});
        if (sideBySide) return;   // all are on the screen
        QCOMPARE(front.onScreen(), before);
        QCOMPARE(ws.welcomePageWidget()->isVisible(), open.isEmpty());
        QCOMPARE(front.clickEachTab([&](int) { QCOMPARE(front.name, front.onScreen()); }), open + QStringList{"late"});
    }

    // --- Removing the first (anchor) dock (bug #8) -----------------------

    void removeFirstDockThenAddNewAnchorsCorrectly()
    {
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        ws.addPluginDock(makePluginWidget("C"), "C");
        processDeferred();

        ws.removePluginDock("A");   // the original anchor
        processDeferred();

        QCOMPARE(dockCount(ws), 2);
        QVERIFY(ws.dockFor("A") == nullptr);
        QVERIFY(ws.dockFor("B") != nullptr);
        QVERIFY(ws.dockFor("C") != nullptr);

        // New dock must tabify with the remaining group, not spawn detached.
        ws.addPluginDock(makePluginWidget("D"), "D");
        processDeferred();

        QCOMPARE(dockCount(ws), 3);
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->count(), 3);
    }

    void removeLastDockAllowsFreshFirstDock()
    {
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.removePluginDock("A");
        processDeferred();

        // m_firstDock is now nullptr — a new add must re-anchor.
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QCOMPARE(dockCount(ws), 1);
        QVERIFY(ws.dockFor("B") != nullptr);
    }

    // --- pluginClosed signal round-trip -----------------------------------

    void tabCloseRequestEmitsPluginClosedWithModuleName()
    {
        // Tab × click emits pluginClosed(moduleName) and lets the consumer
        // drive teardown via the unload path (so cascade gating runs and
        // ViewModuleHost is stopped so the plugin's destructor fires).
        // WorkspaceArea does NOT remove the dock itself on × click —
        // removePluginDock is called later via pluginWindowRemoveRequested.
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QSignalSpy spy(&ws, &WorkspaceArea::pluginClosed);
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);

        const int bIdx = tabIndexFor(bar, "B");
        QVERIFY(bIdx >= 0);

        emit bar->tabCloseRequested(bIdx);
        processDeferred();

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.first().first().toString(), QString("B"));
        // Dock is still present — the unload path (not wired in this test)
        // is responsible for removal.
        QVERIFY(ws.dockFor("B") != nullptr);
        QVERIFY(ws.dockFor("A") != nullptr);
    }

    void tabCloseEmitsModuleNameNotDisplayLabel()
    {
        // Two docks so a tab bar exists (single docks don't tabify).
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("accounts_ui"), "accounts_ui", "Accounts");
        ws.addPluginDock(makePluginWidget("wallet_ui"),   "wallet_ui",   "Wallet");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(ws.dockFor("accounts_ui")->objectName(),
                 QString("accounts_ui"));                    // stable id
        QCOMPARE(ws.dockFor("accounts_ui")->windowTitle(),
                 QString("Accounts"));                       // display label

        const int accountsIdx = tabIndexFor(bar, "Accounts");
        QVERIFY(accountsIdx >= 0);

        QSignalSpy spy(&ws, &WorkspaceArea::pluginClosed);
        emit bar->tabCloseRequested(accountsIdx);
        processDeferred();

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.first().first().toString(), QString("accounts_ui"));
    }

    // --- Stress (row #16 — repeated open/close does not crash) ------------

    void repeatedAddRemoveDoesNotCrash()
    {
        WorkspaceArea ws;
        for (int i = 0; i < 30; ++i) {
            const QString name = QString("dock-%1").arg(i);
            ws.addPluginDock(makePluginWidget(name), name);
            processDeferred();
            ws.removePluginDock(name);
            processDeferred();
        }
        QCOMPARE(dockCount(ws), 0);
    }

    // --- Section-switch hide/show (bug #4, partial) -----------------------

    void hideShowCyclesCleanly()
    {
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.show();
        processDeferred();
        QVERIFY(ws.isVisible());

        ws.hide();
        processDeferred();
        QVERIFY(!ws.isVisible());

        ws.show();
        processDeferred();
        QVERIFY(ws.isVisible());
    }

    // --- Wheel scroll (bug #5) --------------------------------------------

    void wheelScrollXSwitchesTab()
    {
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        const int before = bar->currentIndex();

        QWheelEvent ev(QPointF(bar->rect().center()), QPointF(bar->mapToGlobal(bar->rect().center())),
                       QPoint(120, 0), QPoint(120, 0),
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(bar, &ev);
        processDeferred();

        QVERIFY2(bar->currentIndex() != before,
            "Horizontal wheel over the tab bar did not switch tabs");
    }

    void wheelScrollYAlsoSwitchesTabViaQtDefaultHandler()
    {
        // Confirms overall behavior. The custom handler in eventFilter
        // reads only .x() and consumes only X wheel events, but Y wheel
        // events fall through to QTabBar's default handler which
        // switches the tab. Net effect: wheel-switch works on both axes.
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        const int before = bar->currentIndex();

        QWheelEvent ev(QPointF(bar->rect().center()), QPointF(bar->mapToGlobal(bar->rect().center())),
                       QPoint(0, 120), QPoint(0, 120),
                       Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(bar, &ev);
        processDeferred();

        QVERIFY2(bar->currentIndex() != before,
            "Vertical wheel did not switch tabs via QTabBar default handler");
    }

    // --- Close-button regen on add (bug #7 / #11) -------------------------

    void closeButtonsScaleWithTabsWithoutLeaking()
    {
        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);

        auto activeCloseButtons = [bar]() {
            int n = 0;
            for (int i = 0; i < bar->count(); ++i)
                if (bar->tabButton(i, QTabBar::LeftSide) != nullptr) n++;
            return n;
        };

        QCOMPARE(activeCloseButtons(), 2);

        ws.addPluginDock(makePluginWidget("C"), "C");
        processDeferred();
        QCOMPARE(activeCloseButtons(), 3);

        // Loose bound: no runaway QToolButton siblings on the tab bar.
        const int childButtons = bar->findChildren<QToolButton*>().size();
        QVERIFY2(childButtons <= bar->count() * 3,
            qPrintable(QString("QToolButton children ballooned to %1 for %2 tabs")
                       .arg(childButtons).arg(bar->count())));
    }

    // --- Scale — many docks open simultaneously ---------------------------
    //
    // The existing repeatedAddRemoveDoesNotCrash test is a *lifecycle*
    // stress (add-then-remove serially, never >1 concurrent). These are
    // *concurrent* stress: high dock counts alive at once, exercising:
    //   * QMap<QString,QDockWidget*> lookup at scale
    //   * styleAllTabBars iterating every tab bar × every button
    //     (would show any O(n²) restyle cost)
    //   * QTabBar overflow/elision behavior
    //   * close-button count growth from repeated installTabBarCloseButtons
    //     calls (bug #11 guard at scale, not just at N=3)

    void manyDocksOpenSimultaneously_15()
    {
        WorkspaceArea ws;
        for (int i = 0; i < 15; ++i) {
            const QString name = QString("app%1").arg(i);
            ws.addPluginDock(makePluginWidget(name), name);
        }
        processDeferred();

        QCOMPARE(dockCount(ws), 15);
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->count(), 15);

        // Every dock reachable via dockFor.
        for (int i = 0; i < 15; ++i)
            QVERIFY(ws.dockFor(QString("app%1").arg(i)) != nullptr);

        // Close-button total stays bounded — install re-runs each add,
        // deleteLater eventually flushes the old ones. Allow a generous
        // headroom (3× tab count) but catch runaway growth.
        const int buttons = bar->findChildren<QToolButton*>().size();
        QVERIFY2(buttons <= bar->count() * 3,
            qPrintable(QString("Close buttons grew to %1 for %2 tabs")
                       .arg(buttons).arg(bar->count())));
    }

    void manyDocksRemoveInterleavedOrder_stress()
    {
        WorkspaceArea ws;
        const int total = 20;
        for (int i = 0; i < total; ++i) {
            const QString name = QString("app%1").arg(i);
            ws.addPluginDock(makePluginWidget(name), name);
        }
        processDeferred();
        QCOMPARE(dockCount(ws), total);

        // Remove every other one — mid-life churn that touches the
        // first-dock anchor logic (index 0) plus middle removes.
        for (int i = 0; i < total; i += 2)
            ws.removePluginDock(QString("app%1").arg(i));
        processDeferred();

        QCOMPARE(dockCount(ws), total / 2);
        for (int i = 0; i < total; ++i) {
            const bool shouldRemain = (i % 2 == 1);
            const QString name = QString("app%1").arg(i);
            QCOMPARE(ws.dockFor(name) != nullptr, shouldRemain);
        }

        // Add 5 more on top of the surviving 10 — checks that add path
        // still anchors correctly after heavy prior churn.
        for (int i = total; i < total + 5; ++i) {
            const QString name = QString("app%1").arg(i);
            ws.addPluginDock(makePluginWidget(name), name);
        }
        processDeferred();

        QCOMPARE(dockCount(ws), total / 2 + 5);
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->count(), total / 2 + 5);
    }

    // --- Framing (transparent bg, zero margins) --------------------------
    //
    // Regression guard for the "fit whole screen, match window color"
    // fix. If someone later reintroduces autoFillBackground(true) or
    // reinstates content margins, the workspace stops merging visually
    // into the surrounding shell.

    void workspacePaintsOpaqueMatchingShellColor()
    {
        // Must be opaque + non-translucent — on macOS,
        // WA_TranslucentBackground makes tab-drag gestures fall through
        // to the window-frame drag handler and hijack window-move.
        // Opaque + shell-matching color gives the same visual without
        // the drag conflict.
        WorkspaceArea ws;
        QVERIFY2(ws.autoFillBackground(),
            "WorkspaceArea must paint its own opaque background — "
            "translucent leaks drag events to the OS window frame on macOS.");
        QVERIFY2(!ws.testAttribute(Qt::WA_TranslucentBackground),
            "WorkspaceArea must NOT set WA_TranslucentBackground — "
            "on macOS this makes drag-tab conflict with window-move.");
        // The color must match MainContainer's shell (#171717) so
        // there's no visible seam between shell and workspace.
        const QColor expected("#171717");
        QCOMPARE(ws.palette().color(QPalette::Window), expected);
    }

    void workspaceHasZeroContentMargins()
    {
        WorkspaceArea ws;
        QCOMPARE(ws.contentsMargins(), QMargins(0, 0, 0, 0));
    }

    // --- Dragging tabs --------------------------------------------------------
    //
    // As a person drags: the window shown, the welcome tab first, four apps.

    // A tab lands where it is dropped, either way. It jumped back, or past
    // where it was dropped: Qt measures the tabs again on every swap, labelling
    // the dragged tab's neighbours first/last, and the welcome tab was sized by
    // a `:first` rule, which then shrank the neighbour.
    void aDraggedTabLandsWhereItIsDropped()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.resize(1100, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        for (const char* n : {"Alpha", "Bravo", "Charlie", "Delta"})
            ws.addPluginDock(makePluginWidget(n), n);
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);
        QCOMPARE(shownOrder(bar), QStringLiteral("W Alpha Bravo Charlie Delta"));
        bar->setCurrentIndex(tabIndexFor(bar, "Alpha"));
        processDeferred();

        dragTab(bar, "Delta", bar->tabRect(tabIndexFor(bar, "Bravo")).center());
        QCOMPARE(shownOrder(bar), QStringLiteral("W Alpha Delta Bravo Charlie"));
        QCOMPARE(bar->tabText(bar->currentIndex()), QStringLiteral("Delta"));

        dragTab(bar, "Alpha", bar->tabRect(tabIndexFor(bar, "Charlie")).center());
        QCOMPARE(shownOrder(bar), QStringLiteral("W Delta Bravo Charlie Alpha"));
        QCOMPARE(bar->tabText(bar->currentIndex()), QStringLiteral("Alpha"));
    }

    // No tab changes width under a drag: none is sized by where it is.
    void noTabChangesWidthWhileOneIsDragged()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.resize(1100, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        for (const char* n : {"Alpha", "Bravo", "Charlie", "Delta"})
            ws.addPluginDock(makePluginWidget(n), n);
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);
        QHash<QString, int> widths;
        for (int i = 0; i < bar->count(); ++i)
            if (bar->isTabVisible(i)) widths.insert(bar->tabText(i), bar->tabRect(i).width());

        QStringList changed;
        dragTab(bar, "Delta", bar->tabRect(tabIndexFor(bar, "Alpha")).center(), [&] {
            for (int i = 0; i < bar->count(); ++i) {
                const QString text = bar->tabText(i);
                if (bar->isTabVisible(i) && text != "Delta" && bar->tabRect(i).width() != widths.value(text))
                    changed << QStringLiteral("%1 %2 -> %3").arg(text)
                                   .arg(widths.value(text)).arg(bar->tabRect(i).width());
            }
        });
        QVERIFY2(changed.isEmpty(), qPrintable(changed.join(", ")));
        QCOMPARE(shownOrder(bar), QStringLiteral("W Delta Alpha Bravo Charlie"));
    }

    // Welcome moves like any tab: dragged, it goes where it is dropped and
    // stays there; real mouse events, so QTabBar's own drag moves it.
    void theWelcomeTabCanBeDragged()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.resize(1100, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        for (const char* n : {"Alpha", "Bravo", "Charlie"})
            ws.addPluginDock(makePluginWidget(n), n);
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);
        QCOMPARE(shownOrder(bar), QStringLiteral("W Alpha Bravo Charlie"));

        dragTab(bar, "Welcome", bar->tabRect(tabIndexFor(bar, "Charlie")).center());
        QCOMPARE(shownOrder(bar), QStringLiteral("Alpha Bravo Charlie W"));
        QCOMPARE(bar->tabText(bar->currentIndex()), QStringLiteral("Welcome"));
        QVERIFY(ws.welcomePageWidget()->isVisible());

        // An app dragged onto it takes its place, and nothing puts it back.
        dragTab(bar, "Alpha", bar->tabRect(tabIndexFor(bar, "Welcome")).center());
        QCOMPARE(shownOrder(bar), QStringLiteral("Bravo Charlie W Alpha"));
        QVERIFY(!ws.welcomePageWidget()->isVisible());
    }

    // The bar sits 24 px in from both sides, so the tabs end short of the
    // window's edge, titles too long to fit included.
    void theTabBarIsInsetOnBothSides_data()
    {
        QTest::addColumn<Qt::LayoutDirection>("direction");
        QTest::newRow("left to right") << Qt::LeftToRight;
        QTest::newRow("right to left") << Qt::RightToLeft;
    }

    void theTabBarIsInsetOnBothSides()
    {
        QFETCH(Qt::LayoutDirection, direction);
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.setLayoutDirection(direction);
        ws.resize(520, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        for (const char* n : {"Package Manager With A Long Name", "Applications With A Long Name"})
            ws.addPluginDock(makePluginWidget(n), n);
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);

        for (const int width : {520, 900, 500}) {
            ws.resize(width, 600);
            processDeferred();
            QCOMPARE(ws.width(), width);
            QCOMPARE(bar->geometry(), QRect(24, bar->y(), width - 48, bar->height()));
            int tabsWidth = 0;
            for (int i = 0; i < bar->count(); ++i) {
                if (!bar->isTabVisible(i)) continue;
                const QRect tab = bar->tabRect(i).translated(bar->pos());
                QVERIFY2(tab.left() >= 24 && tab.right() < width - 24,
                         qPrintable(QStringLiteral("tab %1 at %2..%3 in a workspace %4 wide")
                                        .arg(i).arg(tab.left()).arg(tab.right()).arg(width)));
                tabsWidth += tab.width();
            }
            // The titles are cut short: the tabs fill the bar.
            if (width < 700) QCOMPARE(tabsWidth, bar->width());
        }
    }

    // A tab's cross is there on the tab in front and under the mouse, and in a colour that a person can see: on Windows the style's own
    // cross was black on dark grey, and every tab showed one.
    void aTabsCrossShowsInFrontAndUnderTheMouse()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.resize(1100, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        for (const char* n : {"Alpha", "Bravo", "Charlie"})
            ws.addPluginDock(makePluginWidget(n), n);
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);
        const auto crosses = [bar] {
            QStringList on;
            for (int i = 0; i < bar->count(); ++i)
                if (QWidget* cross = bar->tabButton(i, QTabBar::LeftSide); cross && cross->isVisible()) on << bar->tabText(i);
            return on;
        };
        bar->setCurrentIndex(tabIndexFor(bar, "Alpha"));
        processDeferred();
        QCOMPARE(crosses(), QStringList{"Alpha"});
        bar->setCurrentIndex(tabIndexFor(bar, "Charlie"));   // by the keys, or by a finger
        QCOMPARE(crosses(), QStringList{"Charlie"});

        const int bravo = tabIndexFor(bar, "Bravo");
        QTest::mouseMove(bar, bar->tabRect(bravo).center());
        QCOMPARE(crosses(), QStringList({"Bravo", "Charlie"}));

        const QColor mark = Logos::ThemeStore::instance()->color(QStringLiteral("textSecondary"));
        const QImage tab = bar->grab(bar->tabButton(bravo, QTabBar::LeftSide)->geometry()).toImage();
        int seen = 0;
        for (int y = 0; y < tab.height(); ++y)
            for (int x = 0; x < tab.width(); ++x)
                seen += qAbs(tab.pixelColor(x, y).lightness() - mark.lightness()) < 30;
        QVERIFY2(seen >= 8, qPrintable(QStringLiteral("%1 points of the cross have its colour").arg(seen)));

        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(bar, &leave);
        QCOMPARE(crosses(), QStringList{"Charlie"});

        // An app that is opened later, and one that is closed, show no other.
        ws.addPluginDock(makePluginWidget("Delta"), "Delta");
        processDeferred();
        ws.removePluginDock("Alpha");
        processDeferred();
        QCOMPARE(crosses(), QStringList{bar->tabText(bar->currentIndex())});
        ws.removePluginDock(bar->tabText(bar->currentIndex()));   // the next one that comes in front has its cross without the mouse
        processDeferred();
        QCOMPARE(crosses(), QStringList{bar->tabText(bar->currentIndex())});
    }

    // A tap on a tab brings its cross out, and a tap on that closes the app.
    void aFingerClosesAnApp()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.resize(1100, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        for (const char* n : {"Alpha", "Bravo", "Charlie"})
            ws.addPluginDock(makePluginWidget(n), n);
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);
        QSignalSpy closed(&ws, &WorkspaceArea::pluginClosed);
        const std::unique_ptr<QPointingDevice> screen(QTest::createTouchDevice());
        const auto tap = [&](const QPoint& inBar) {
            QWindow* window = ws.windowHandle();
            const QPoint at = bar->mapTo(&ws, inBar);
            QTest::touchEvent(window, screen.get()).press(0, at, window);
            processDeferred();
            QTest::touchEvent(window, screen.get()).release(0, at, window);
            processDeferred();
        };
        const int alpha = tabIndexFor(bar, "Alpha");
        tap(bar->tabRect(alpha).center());
        const QWidget* cross = bar->tabButton(alpha, QTabBar::LeftSide);
        QVERIFY(cross && cross->isVisible());
        QCOMPARE(closed.size(), 0);
        tap(cross->geometry().center());
        QTRY_COMPARE(closed.size(), 1);
        QCOMPARE(closed.first().first().toString(), QStringLiteral("Alpha"));
    }

    // Only the docks' tab bar is Basecamp's to style and place: an app's own
    // tab bar keeps its look and place.
    void anAppsOwnTabBarIsLeftAlone()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        ws.resize(1100, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        auto* app = new QWidget;
        auto* tabs = new QTabWidget(app);
        tabs->addTab(new QLabel("one"), "One");
        tabs->addTab(new QLabel("two"), "Two");
        (new QVBoxLayout(app))->addWidget(tabs);
        ws.addPluginDock(app, "Tabs");
        ws.addPluginDock(makePluginWidget("Alpha"), "Alpha");
        processDeferred();

        QTabBar* docks = nullptr;
        for (QTabBar* bar : ws.findChildren<QTabBar*>(Qt::FindDirectChildrenOnly))
            if (tabIndexFor(bar, "Alpha") >= 0) docks = bar;
        QVERIFY(docks);
        QVERIFY(!docks->styleSheet().isEmpty());
        QVERIFY(tabs->tabBar()->styleSheet().isEmpty());
        QCOMPARE(tabs->tabBar()->maximumWidth(), QWIDGETSIZE_MAX);
    }

    // The window narrows to a phone's width (360, beside the 80 px sidebar),
    // so nothing in the workspace may hold it wider: a 300 px minimum on the
    // welcome page once did.
    void workspaceNarrowsToAPhone()
    {
        QObject backend;
        WorkspaceArea ws(&backend);
        const int width = ws.minimumSizeHint().expandedTo(ws.minimumSize()).width();
        QVERIFY2(width <= 268, qPrintable(QStringLiteral("the workspace holds the window "
                                                         "%1 px wide").arg(width)));
    }

    // --- Tab icons propagate from dock windowIcon -------------------------
    //
    // Qt does NOT auto-copy dock->windowIcon() to the tab bar when
    // docks are tabified (unlike QMdiArea, which did). WorkspaceArea's
    // styleAllTabBars restores it manually. If this regresses, tabs go
    // icon-less and users can't distinguish apps at a glance.

    void tabIconsPropagateFromDockWindowIcon()
    {
        WorkspaceArea ws;

        QPixmap redPm(16, 16);  redPm.fill(Qt::red);
        QPixmap bluePm(16, 16); bluePm.fill(Qt::blue);

        QWidget* a = makePluginWidget("A");
        a->setWindowIcon(QIcon(redPm));
        QWidget* b = makePluginWidget("B");
        b->setWindowIcon(QIcon(bluePm));

        ws.addPluginDock(a, "A");
        ws.addPluginDock(b, "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->count(), 2);

        for (int i = 0; i < bar->count(); ++i) {
            QVERIFY2(!bar->tabIcon(i).isNull(),
                qPrintable(QString("Tab %1 (%2) has no icon — dock->windowIcon() "
                                   "not being propagated to the tab bar")
                           .arg(i).arg(bar->tabText(i))));
        }
    }

    // An app without a picture gets the shell's for modules. Without one windowIcon() answers with the program's, which is Basecamp's.
    void aTabWithoutAPictureGetsTheNeutralOne()
    {
        QPixmap red(48, 48); red.fill(Qt::red);
        QPixmap blue(48, 48); blue.fill(Qt::blue);
        const QIcon before = QApplication::windowIcon();
        QApplication::setWindowIcon(QIcon(red));
        const auto back = qScopeGuard([&] { QApplication::setWindowIcon(before); });

        WorkspaceArea ws;
        QWidget* a = makePluginWidget("A");
        ws.addPluginDock(a, "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->count(), 2);
        const auto pictureOf = [&](int i) { return bar->tabIcon(i).pixmap(48, 48).toImage().convertToFormat(QImage::Format_ARGB32); };
        const QImage neutral = pictureOf(1);
        QVERIFY(!neutral.isNull());
        QCOMPARE(neutral.pixelColor(0, 0).alpha(), 0);   // a drawing on nothing, and no full square
        QVERIFY(neutral.pixelColor(24, 30).alpha() > 0);
        QCOMPARE(pictureOf(0), neutral);
        a->setWindowIcon(QIcon(blue));
        QCOMPARE(pictureOf(0).pixelColor(24, 24), QColor(Qt::blue));
        QCOMPARE(pictureOf(1), neutral);
        a->setWindowIcon({});
        QCOMPARE(pictureOf(0), neutral);
    }

    // --- Icon refresh on live plugin widget (basecamp#137) ----------------
    //
    // After a .lgx reinstall, UIPluginManager reloads the plugin widget's
    // windowIcon in place

    void iconChangeOnPluginWidget_propagatesToDock()
    {
        WorkspaceArea ws;

        QPixmap redPm(16, 16);  redPm.fill(Qt::red);
        QPixmap bluePm(16, 16); bluePm.fill(Qt::blue);

        QWidget* w = makePluginWidget("A");
        w->setWindowIcon(QIcon(redPm));
        ws.addPluginDock(w, "A");
        processDeferred();

        QDockWidget* dock = ws.dockFor("A");
        QVERIFY(dock != nullptr);
        const auto initialKey = dock->windowIcon().cacheKey();
        QVERIFY(!dock->windowIcon().isNull());

        // Simulate the reinstall: UIPluginManager calls setWindowIcon
        // with a fresh QIcon on the widget. This fires WindowIconChange.
        w->setWindowIcon(QIcon(bluePm));
        processDeferred();

        QVERIFY2(dock->windowIcon().cacheKey() != initialKey,
                 "Dock windowIcon must update when the plugin widget's "
                 "windowIcon changes — WindowIconChange event filter is "
                 "the propagation mechanism (basecamp#137).");
    }

    void iconChangeOnPluginWidget_propagatesToTabBar()
    {
        WorkspaceArea ws;

        QPixmap redPm(16, 16);   redPm.fill(Qt::red);
        QPixmap bluePm(16, 16);  bluePm.fill(Qt::blue);
        QPixmap greenPm(16, 16); greenPm.fill(Qt::green);

        // Two docks so a tab bar is guaranteed (single dock has no tab bar).
        QWidget* a = makePluginWidget("A");
        a->setWindowIcon(QIcon(redPm));
        QWidget* b = makePluginWidget("B");
        b->setWindowIcon(QIcon(bluePm));

        ws.addPluginDock(a, "A");
        ws.addPluginDock(b, "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        const int iA = tabIndexFor(bar, "A");
        QVERIFY2(iA >= 0, "Tab for plugin A must exist");
        const auto initialKey = bar->tabIcon(iA).cacheKey();
        QVERIFY(!bar->tabIcon(iA).isNull());

        a->setWindowIcon(QIcon(greenPm));
        processDeferred();

        QVERIFY2(bar->tabIcon(iA).cacheKey() != initialKey,
                 "Tab-bar icon for A must update when plugin widget A's "
                 "windowIcon changes (basecamp#137).");
    }

    // Regression: setWindowIcon on plugin B must NOT touch dock A's icon.
    // Guards against the event filter mis-matching widget → dock via
    // (say) always taking the first dock, or forgetting the widget-equality
    // check inside the eventFilter branch.
    void iconChangeIsScopedToCorrectDock()
    {
        WorkspaceArea ws;

        QPixmap redPm(16, 16);  redPm.fill(Qt::red);
        QPixmap bluePm(16, 16); bluePm.fill(Qt::blue);
        QPixmap greenPm(16, 16); greenPm.fill(Qt::green);

        QWidget* a = makePluginWidget("A");
        a->setWindowIcon(QIcon(redPm));
        QWidget* b = makePluginWidget("B");
        b->setWindowIcon(QIcon(bluePm));

        ws.addPluginDock(a, "A");
        ws.addPluginDock(b, "B");
        processDeferred();

        const auto initialAKey = ws.dockFor("A")->windowIcon().cacheKey();

        // Change only B's icon.
        b->setWindowIcon(QIcon(greenPm));
        processDeferred();

        QCOMPARE(ws.dockFor("A")->windowIcon().cacheKey(), initialAKey);
    }

    // --- Welcome-page central widget --------------------------------------
    //
    // WorkspaceArea shows a QML WelcomePage as its central widget when
    // constructed with a backend and no docks are open. All existing
    // tests use the no-backend constructor to keep the 0×0 placeholder
    // (avoids spinning up a QML runtime). These tests exercise the
    // backend-provided constructor's visibility contract only —
    // rendering + backend binding is a doctest-layer concern.

    void welcomePageAbsentWithoutBackend()
    {
        WorkspaceArea ws;
        QVERIFY(ws.welcomePageWidget() == nullptr);
    }

    void welcomePageVisibleWhenNoDocks()
    {
        // Bare QObject as backend — WorkspaceArea only forwards it as a
        // QML context property; QML tolerates missing props gracefully.
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        QVERIFY(ws.welcomePageWidget() != nullptr);
        QVERIFY2(ws.welcomePageWidget()->isVisible() || ws.welcomePageWidget()->isVisibleTo(&ws),
            "Welcome page must be visible when no docks are open");
    }

    // The welcome page is a permanent tab, not the central widget, so opening
    // an app no longer destroys or detaches it — it stops being the CURRENT
    // tab while staying available to click back to. Asserting on its dock
    // rather than on visibility, because "not current" and "gone" look the
    // same through isVisibleTo().
    void welcomePageSurvivesAsATabWhenDockAdded()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        processDeferred();

        QVERIFY2(ws.welcomePageWidget() != nullptr,
            "Welcome page must outlive opening an app");
        auto* dock = ws.findChild<QDockWidget*>(QStringLiteral("__welcome_tab__"));
        QVERIFY2(dock != nullptr, "Welcome tab's dock must still exist");
        QVERIFY2(!dock->features().testFlag(QDockWidget::DockWidgetClosable),
            "Welcome tab must not be closeable");
    }

    // A standard tab titled Welcome, and still not closable: no close button,
    // and a close request for it closes nothing.
    void welcomeTabIsTitledAndCannotBeClosed()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        processDeferred();

        auto* dock = ws.findChild<QDockWidget*>(QStringLiteral("__welcome_tab__"));
        QVERIFY(dock != nullptr);
        QCOMPARE(dock->windowTitle(), QStringLiteral("Welcome"));

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        const int welcome = tabIndexFor(bar, "Welcome");
        QVERIFY(welcome >= 0);
        QVERIFY2(bar->tabButton(welcome, QTabBar::LeftSide) == nullptr,
                 "Welcome tab must not carry a close button");
        QSignalSpy closed(&ws, &WorkspaceArea::pluginClosed);
        emit bar->tabCloseRequested(welcome);
        QCOMPARE(closed.count(), 0);
    }

    // Welcome is found by its dock, not its title: an app titled Welcome is
    // still an app, closable and reported as the app that is open.
    void anAppTitledWelcomeIsStillAnApp()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("W"), "welcome_app", "Welcome");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QList<int> titled;
        for (int i = 0; i < bar->count(); ++i)
            if (bar->tabText(i) == "Welcome") titled << i;
        QCOMPARE(titled.size(), 2);
        const int shell = titled.at(0), app = titled.at(1);   // Basecamp's starts first
        QCOMPARE(bar->currentIndex(), app);
        QVERIFY(!ws.welcomePageWidget()->isVisible());
        QVERIFY2(bar->tabButton(shell, QTabBar::LeftSide) == nullptr,
                 "Basecamp's Welcome tab must not carry a close button");
        QVERIFY2(bar->tabButton(app, QTabBar::LeftSide) != nullptr,
                 "the app titled Welcome lost its close button");

        QSignalSpy active(&ws, &WorkspaceArea::activeAppChanged);
        bar->setCurrentIndex(shell);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY(ws.welcomePageWidget()->isVisible());
        QVERIFY(!active.isEmpty());
        QCOMPARE(active.last().at(0).toString(), QString());

        bar->setCurrentIndex(app);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY(!ws.welcomePageWidget()->isVisible());
        QCOMPARE(active.last().at(0).toString(), QStringLiteral("welcome_app"));

        QSignalSpy closed(&ws, &WorkspaceArea::pluginClosed);
        emit bar->tabCloseRequested(app);
        QCOMPARE(closed.count(), 1);
        QCOMPARE(closed.first().at(0).toString(), QStringLiteral("welcome_app"));
    }

    // ── A tab is the app under it ────────────────────────────────────────
    //
    // The name on a tab is the app's choice: two apps may have the same one, or that of the workspace's own tabs. What a person does
    // to a tab is done to the app under it, and that app is named as the one in front.

    static void appsOfOneName()
    {
        QTest::addColumn<QString>("label");
        QTest::newRow("both Notes") << "Notes";
        QTest::newRow("both as the Welcome tab") << "Welcome";
        QTest::newRow("both as the hidden spacer") << "__tabbar_spacer__";
        QTest::newRow("both Notes[*], which Qt shows as Notes") << "Notes[*]";
    }

    void theAppThatIsOpenedIsShown_data() { appsOfOneName(); }
    void theAppThatIsOpenedIsShown()
    {
        QFETCH(QString, label);
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"}, label);
        QCOMPARE(front.onScreen(), QStringLiteral("B"));   // the one opened last
        for (const QString app : {"A", "B", "A"}) {        // as from the sidebar
            ws.activatePluginDock(app);
            front.settle();
            QCOMPARE(front.onScreen(), app);
            QCOMPARE(front.name, app);
        }
    }

    void theTabThatIsClickedNamesItsApp_data() { appsOfOneName(); }
    void theTabThatIsClickedNamesItsApp()
    {
        QFETCH(QString, label);
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"}, label);
        QStringList named;
        QCOMPARE(front.clickEachTab([&](int) { named << front.name; }), (QStringList{"A", "B"}));
        QCOMPARE(named, (QStringList{"A", "B"}));
    }

    void theCloseButtonIsItsApps_data() { appsOfOneName(); }
    void theCloseButtonIsItsApps()
    {
        QFETCH(QString, label);
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"}, label);
        QSignalSpy closed(&ws, &WorkspaceArea::pluginClosed);
        const QStringList seen = front.clickEachTab([&](int tab) {
            if (auto* x = qobject_cast<QToolButton*>(tabBarOf(ws)->tabButton(tab, QTabBar::LeftSide))) x->click();
        });
        QCOMPARE(seen, (QStringList{"A", "B"}));
        QStringList names;
        for (const auto& app : std::as_const(closed)) names << app.first().toString();
        QCOMPARE(names, seen);
    }

    void aDraggedTabTakesItsAppAlong_data() { appsOfOneName(); }
    void aDraggedTabTakesItsAppAlong()
    {
        QFETCH(QString, label);
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"}, label);
        QList<int> tabs;
        front.clickEachTab([&](int tab) { tabs << tab; });
        QCOMPARE(tabs.size(), 2);
        QTabBar* bar = tabBarOf(ws);
        dragTab(bar, tabs.first(), bar->tabRect(tabs.last()).center());

        QStringList named;
        QCOMPARE(front.clickEachTab([&](int) { named << front.name; }), (QStringList{"B", "A"}));
        QCOMPARE(named, (QStringList{"B", "A"}));
    }

    // With one name for both it is all that tells them apart.
    void eachTabHasTheIconOfItsApp_data() { appsOfOneName(); }
    void eachTabHasTheIconOfItsApp()
    {
        QFETCH(QString, label);
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"}, label);
        const QHash<QString, QColor> colours{{"A", Qt::red}, {"B", Qt::blue}};
        for (auto it = colours.cbegin(); it != colours.cend(); ++it) {
            QPixmap icon(16, 16);
            icon.fill(it.value());
            front.widgets.value(it.key())->setWindowIcon(QIcon(icon));
        }
        front.settle();
        QList<QColor> icons;
        const QStringList seen = front.clickEachTab([&](int tab) {
            const QPixmap icon = tabBarOf(ws)->tabIcon(tab).pixmap(16);
            icons << (icon.isNull() ? QColor() : icon.toImage().pixelColor(8, 8));
        });
        QCOMPARE(seen, (QStringList{"A", "B"}));
        QCOMPARE(icons, (QList<QColor>{colours["A"], colours["B"]}));
    }

    // ── Welcome tab regressions ──────────────────────────────────────────
    // Each of these pins something that broke at least once while the welcome
    // page was being turned into a permanent tab.

    // Adding the welcome tab must not cost the app tabs their close button.
    // installTabBarCloseButtons() skips "furniture" tabs, and the definition of
    // furniture changed twice — first empty text, then empty text OR the spacer
    // sentinel — so it is worth asserting the app tabs still get one.
    void appTabsKeepTheirCloseButtons()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);

        int appTabs = 0;
        for (int i = 0; i < bar->count(); ++i) {
            const QString text = bar->tabText(i);
            if (text == "Welcome" || text.startsWith("__")) continue;   // furniture
            ++appTabs;
            QVERIFY2(bar->tabButton(i, QTabBar::LeftSide) != nullptr,
                     qPrintable(QString("app tab '%1' lost its close button")
                                    .arg(text)));
        }
        QCOMPARE(appTabs, 2);
    }

    // The close buttons must survive repeated layout passes. They were being
    // created correctly and then destroyed again: QTabBar::moveTab drops a
    // tab's buttons, and the tab-pinning code ran moveTab on every relayout.
    //
    // Mirrors the real startup sequence deliberately — resize, show, THEN add
    // the dock, then pump raw events. An earlier version of this test used the
    // shared processDeferred() helper and passed even with the bug present,
    // because the destroy-then-recreate race settles differently when the
    // event loop is drained with a timeout.
    void closeButtonsSurviveRepeatedRelayouts()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        for (int i = 0; i < 8; ++i) QCoreApplication::processEvents();

        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 8; ++i) QCoreApplication::processEvents();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);

        int appTabs = 0;
        for (int i = 0; i < bar->count(); ++i) {
            const QString text = bar->tabText(i);
            if (text == "Welcome" || text.startsWith("__")) continue;
            ++appTabs;
            QVERIFY2(bar->tabButton(i, QTabBar::LeftSide) != nullptr,
                     qPrintable(QString("tab '%1' lost its close button")
                                    .arg(text)));
        }
        QCOMPARE(appTabs, 1);
    }

    // The welcome page must yield the view to an open app and take it back
    // when the last one closes. Qt does NOT do this for us: a non-current
    // tabified dock keeps its `visible` flag set and merely gets zero
    // geometry, so the page has to be hidden explicitly. Dropping that during
    // the tab rework is what broke the "opening an app replaces the welcome
    // page" integration test — and this asserts BOTH directions, because
    // hiding it was easy to get right while forgetting to bring it back.
    void welcomeVisibilityFollowsTheCurrentTab()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QQuickWidget* page = ws.welcomePageWidget();
        QVERIFY(page != nullptr);
        QVERIFY2(page->isVisible(), "welcome page must show when nothing is open");

        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY2(!page->isVisible(),
                 "welcome page must yield to an app that has just opened");

        ws.removePluginDock("A");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY2(page->isVisible(),
                 "welcome page must return when the last app closes");
    }

    // The tabbed/side-by-side choice belongs to Ctrl+Shift+L alone. Qt's own
    // dock-drag would otherwise re-dock a plugin the moment its tab is dragged
    // out of the bar, silently switching layout mode. Docks stay closable so
    // the tab's x still works.
    void docksCannotBeDraggedOutOfTheTabBar()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        for (const QString& name : {QStringLiteral("A"), QStringLiteral("B")}) {
            QDockWidget* dock = ws.dockFor(name);
            QVERIFY2(dock != nullptr, qPrintable(name));
            QVERIFY2(!dock->features().testFlag(QDockWidget::DockWidgetMovable),
                     qPrintable(QString("dock '%1' is user-movable, so dragging "
                                        "its tab can change the layout mode")
                                    .arg(name)));
            QVERIFY2(!dock->features().testFlag(QDockWidget::DockWidgetFloatable),
                     qPrintable(QString("dock '%1' can be floated out").arg(name)));
            QVERIFY2(dock->features().testFlag(QDockWidget::DockWidgetClosable),
                     qPrintable(QString("dock '%1' must stay closable").arg(name)));
        }
    }

    // ...and the shortcut still does change it, so locking the drag has not
    // locked the feature.
    void layoutModeStillTogglesViaTheShortcut()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        const QString before = ws.layoutMode();
        QTest::keyClick(&ws, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();

        QVERIFY2(ws.layoutMode() != before,
                 qPrintable(QString("layoutMode stayed '%1' after Ctrl+Shift+L")
                                .arg(before)));
    }

    // Welcome is sized like an app tab, alone too: no tab may be sized by where
    // it is, as Qt labels a dragged tab's neighbours first/last mid-drag. A
    // `:first`/`:only-one` rule once made Welcome icon-only, and drags jumped.
    void theWelcomeTabIsSizedLikeAnAppTab()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        const int alone = bar->tabRect(tabIndexFor(bar, "Welcome")).width();

        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        const int app = bar->tabRect(tabIndexFor(bar, "App A")).width();
        QVERIFY(app > 0);
        QCOMPARE(alone, app);
        QCOMPARE(bar->tabRect(tabIndexFor(bar, "Welcome")).width(), app);
    }

    // The whole point of the tab: with an app open, clicking it returns you to
    // the welcome page — and clicking back returns you to the app. Nothing
    // covered this, which is how the page could stay hidden (or stay showing)
    // through several rounds of fixes without a test noticing.
    void clickingTheWelcomeTabReturnsToTheWelcomePage()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QQuickWidget* page = ws.welcomePageWidget();
        QVERIFY(page != nullptr);
        QVERIFY2(!page->isVisible(), "an open app should be showing first");

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        int welcomeTab = -1, appTab = -1;
        for (int i = 0; i < bar->count(); ++i) {
            if (bar->tabText(i) == "Welcome") welcomeTab = i;
            else if (bar->tabText(i) == "App A") appTab = i;
        }
        QVERIFY(welcomeTab >= 0 && appTab >= 0);

        bar->setCurrentIndex(welcomeTab);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY2(page->isVisible(),
                 "clicking the welcome tab must bring the welcome page back");

        bar->setCurrentIndex(appTab);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY2(!page->isVisible(),
                 "clicking back to the app must hide the welcome page again");
    }

    // Nothing puts Welcome back first: an app tab moved in front of it stays
    // there with every close button, and Welcome still brings its page back.
    void anAppTabMovedBeforeTheWelcomeTabStaysThere()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(shownOrder(bar), QStringLiteral("W App A App B"));

        bar->moveTab(tabIndexFor(bar, "App A"), 0);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QCOMPARE(shownOrder(bar), QStringLiteral("App A W App B"));

        for (int i = 0; i < bar->count(); ++i) {
            const QString t = bar->tabText(i);
            if (t == "Welcome" || t.startsWith("__")) continue;
            QVERIFY2(bar->tabButton(i, QTabBar::LeftSide) != nullptr,
                     qPrintable(QString("tab '%1' lost its close button in the move").arg(t)));
        }

        bar->setCurrentIndex(tabIndexFor(bar, "Welcome"));
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY(ws.welcomePageWidget()->isVisible());
    }

    // Invariant: once the dust settles, the last thing activeAppChanged
    // reported names the open app — never "".
    //
    // HONEST LIMIT: this does not discriminate on x86_64. The bug it belongs to
    // (currentVisibleApp="" with a dock open) only reproduces on macOS and
    // aarch64, where Qt passes through a furniture tab on the way to the app's
    // tab and the old code emitted from the index the SIGNAL carried rather
    // than the settled one. Verified against a control build with the old
    // emission restored: it still passes here. Kept because the invariant is
    // real and CI runs the platforms where it bites.
    void transientFurnitureTabDoesNotClearTheActiveApp()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        int appTab = -1, welcomeTab = -1;
        for (int i = 0; i < bar->count(); ++i) {
            if (bar->tabText(i) == "App A") appTab = i;
            else if (bar->tabText(i) == "Welcome") welcomeTab = i;
        }
        QVERIFY(appTab >= 0 && welcomeTab >= 0);

        QSignalSpy active(&ws, &WorkspaceArea::activeAppChanged);

        // Both in one turn, exactly as dock activation does it.
        bar->setCurrentIndex(welcomeTab);
        bar->setCurrentIndex(appTab);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QVERIFY2(!active.isEmpty(), "activeAppChanged never fired");
        const QString last = active.last().at(0).toString();
        QCOMPARE(last, QStringLiteral("A"));
    }

    // Guards the CAUSE rather than the symptom. QTabBar::moveTab destroys a
    // tab's buttons, so hideSpacerTab must never reorder: it hides the spacer
    // where Qt put it and leaves every index alone. Asserting on the buttons
    // directly does not work here — the destroy-then-recreate race settles
    // differently under QtTest than in a real app, so a symptom test passes
    // even with the reordering restored. The index is deterministic.
    void hidingTheSpacerDoesNotReorderTabs()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.show();
        for (int i = 0; i < 8; ++i) QCoreApplication::processEvents();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);

        int spacerIndexBefore = -1;
        for (int i = 0; i < bar->count(); ++i) {
            if (bar->tabText(i).startsWith("__")) { spacerIndexBefore = i; break; }
        }
        QVERIFY2(spacerIndexBefore >= 0, "spacer tab not found");

        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 8; ++i) QCoreApplication::processEvents();

        int spacerIndexAfter = -1;
        for (int i = 0; i < bar->count(); ++i) {
            if (bar->tabText(i).startsWith("__")) { spacerIndexAfter = i; break; }
        }
        QCOMPARE(spacerIndexAfter, spacerIndexBefore);
    }

    // Welcome starts first, and the spacer's tab is hidden.
    void welcomeTabStartsFirstAndSpacerIsHidden()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->tabText(0), QStringLiteral("Welcome"));
        bool spacerHidden = false;
        for (int i = 0; i < bar->count(); ++i) {
            if (!bar->isTabVisible(i)) { spacerHidden = true; break; }
        }
        QVERIFY2(spacerHidden, "the spacer's tab must be hidden");
    }

    // The spacer exists only to make QMainWindow draw a tab bar for a single
    // dock; it must never be visible, clickable, or draggable.
    void spacerTabIsHiddenAndInert()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY2(bar != nullptr,
                 "a tab bar must exist at launch, before any app is opened");

        int visible = 0;
        for (int i = 0; i < bar->count(); ++i) {
            if (!bar->isTabVisible(i)) {
                QVERIFY2(!bar->isTabEnabled(i), "hidden spacer must be disabled");
                continue;
            }
            ++visible;
        }
        QCOMPARE(visible, 1);   // just the welcome tab
    }

    // The synthetic drag reaches QTabBar's drag machinery in an offscreen
    // window, so the drag tests here are not vacuous.
    void appTabDragActuallyMoves()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QVERIFY(bar->count() >= 3);          // welcome + A + B (+ hidden spacer)

        // Locate app tabs by TEXT, not index: the hidden spacer occupies an
        // index of its own and its tabRect is zero-sized, so dragging from a
        // hard-coded index can silently drag nothing.
        QList<int> appTabs;
        for (int i = 0; i < bar->count(); ++i) {
            const QString t = bar->tabText(i);
            if (t != "Welcome" && !t.startsWith("__") && bar->isTabVisible(i))
                appTabs << i;
        }
        QVERIFY2(appTabs.size() >= 2, "need two app tabs to drag between");

        QSignalSpy moved(bar, &QTabBar::tabMoved);
        const QPoint from = bar->tabRect(appTabs.at(0)).center();
        const QPoint to   = bar->tabRect(appTabs.at(1)).center();

        QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, from);
        for (int i = 1; i <= 4; ++i) {
            QTest::mouseMove(bar, from + (to - from) * i / 4);
        }
        QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, to);

        QVERIFY2(moved.count() > 0,
                 "an app tab drag must reach QTabBar — otherwise the drag tests "
                 "are vacuous");
    }

    // Every tab can be reordered: the bar is movable.
    void appTabsRemainDraggable()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        processDeferred();

        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar != nullptr);
        QVERIFY2(bar->isMovable(),
                 "app tabs must still be reorderable");
    }

    void welcomePageReappearsWhenLastDockRemoved()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.addPluginDock(makePluginWidget("A"), "A");
        processDeferred();
        ws.removePluginDock("A");
        processDeferred();
        QVERIFY2(ws.welcomePageWidget()->isVisibleTo(&ws),
            "Welcome page must reappear once all docks are closed");
    }

    // Whenever the page is shown it takes all that the tab bar leaves. It used to be there, visible and 0x0, until the window was resized.
    void theWelcomePageHasItsSizeWhileAnAppIsOpen()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A"});
        const auto click = [&](const QString& tab) {
            QTabBar* bar = shownBars(ws).first();
            QTest::mouseClick(bar, Qt::LeftButton, {}, bar->tabRect(tabIndexFor(bar, tab)).center());
            front.settle();
        };
        for (int again = 0; again < 2; ++again) {
            QVERIFY(!ws.welcomePageWidget()->isVisible());
            click("Welcome");
            QVERIFY(ws.welcomePageWidget()->isVisible());
            QTRY_COMPARE(welcomePageIn(ws), belowTheTabsOf(ws));
            click("App A");
        }
    }

    // The last app may be taken away by the person, with its tab's close button, or by the host; and from side by side.
    void theWelcomePageHasItsSizeAfterTheLastApp()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {});
        connect(&ws, &WorkspaceArea::pluginClosed, &ws, [&ws](const QString& app) { ws.removePluginDock(app); });
        const auto open = [&](const QString& app) { ws.addPluginDock(new QWidget, app, "App " + app); front.settle(); };
        QCOMPARE(welcomePageIn(ws), belowTheTabsOf(ws));

        open("A");
        QTabBar* bar = shownBars(ws).first();
        emit bar->tabCloseRequested(tabIndexFor(bar, "App A"));
        QTRY_COMPARE(welcomePageIn(ws), belowTheTabsOf(ws));
        QVERIFY(ws.welcomePageWidget()->isVisible());

        open("A");
        ws.removePluginDock("A");
        QTRY_COMPARE(welcomePageIn(ws), belowTheTabsOf(ws));

        open("A");
        open("B");
        ws.removePluginDock("B");
        ws.removePluginDock("A");
        QTRY_COMPARE(welcomePageIn(ws), belowTheTabsOf(ws));

        open("A");
        open("B");
        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("sideBySide"));
        ws.removePluginDock("A");
        front.settle();
        ws.removePluginDock("B");
        QTRY_COMPARE(welcomePageIn(ws), belowTheTabsOf(ws));
        QVERIFY(ws.welcomePageWidget()->isVisible());
    }

    // --- Side-by-side vs the welcome tab ------------------------------------
    //
    // Ctrl+Shift+L (Cmd+Shift+L on macOS) used to relayout only the app docks.
    // The welcome dock stayed in the dock area, so side-by-side put the
    // welcome page in the grid next to the apps, and going back to tabbed
    // left it as a separate pane beside the app tabs.

    void sideBySideLeavesTheWelcomePageOut()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("sideBySide"));

        auto* welcome = ws.findChild<QDockWidget*>(QStringLiteral("__welcome_tab__"));
        QVERIFY(welcome != nullptr);
        QVERIFY2(!welcome->isVisibleTo(&ws),
                 "the welcome dock must not take a cell in the side-by-side grid");
        QVERIFY2(!ws.welcomePageWidget()->isVisibleTo(&ws),
                 "the welcome page must not show in side-by-side");
        for (const char* name : {"A", "B"}) {
            QDockWidget* d = ws.dockFor(name);
            QVERIFY2(d && d->isVisibleTo(&ws), name);
            QVERIFY2(ws.tabifiedDockWidgets(d).isEmpty(),
                     qPrintable(QString("dock '%1' is still tabbed in side-by-side")
                                    .arg(name)));
        }
    }

    void tabbedAgainPutsEveryAppBackBehindTheWelcomeTab()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        toggleLayoutMode(ws);
        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("tabbed"));

        auto* welcome = ws.findChild<QDockWidget*>(QStringLiteral("__welcome_tab__"));
        QVERIFY(welcome != nullptr);
        const auto group = ws.tabifiedDockWidgets(welcome);
        QVERIFY2(group.contains(ws.dockFor("A")) && group.contains(ws.dockFor("B")),
                 "both apps must be tabs in the welcome tab's group, not a "
                 "separate pane beside it");

        QTabBar* bar = nullptr;
        for (QTabBar* b : ws.findChildren<QTabBar*>())
            if (tabIndexFor(b, "App A") >= 0) bar = b;
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->tabText(0), QStringLiteral("Welcome"));   // first again
        QVERIFY(tabIndexFor(bar, "App B") >= 0);

        bar->setCurrentIndex(0);
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QVERIFY2(ws.welcomePageWidget()->isVisible(),
                 "the welcome tab must still bring the welcome page back");
    }

    void closingTheLastAppInSideBySideBringsTheWelcomePageBack()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("sideBySide"));

        ws.removePluginDock("A");
        ws.removePluginDock("B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QCOMPARE(ws.layoutMode(), QStringLiteral("tabbed"));
        QVERIFY2(ws.welcomePageWidget()->isVisible(),
                 "the welcome page must return when the last app closes");

        // A fresh app goes back into the welcome tab's group.
        ws.addPluginDock(makePluginWidget("C"), "C", "App C");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        auto* welcome = ws.findChild<QDockWidget*>(QStringLiteral("__welcome_tab__"));
        QVERIFY(ws.tabifiedDockWidgets(welcome).contains(ws.dockFor("C")));
    }

    // One app left in side-by-side: the shortcut must still get you out.
    // Apps can be rearranged in side-by-side, but never floated, and tabbed
    // mode locks them again.
    void docksAreMovableOnlyInSideBySide()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("sideBySide"));
        ws.addPluginDock(makePluginWidget("C"), "C", "App C");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        for (const char* name : {"A", "B", "C"}) {
            const auto f = ws.dockFor(name)->features();
            QVERIFY2(f.testFlag(QDockWidget::DockWidgetMovable),
                     qPrintable(QString("dock '%1' can't be moved in side-by-side").arg(name)));
            QVERIFY2(!f.testFlag(QDockWidget::DockWidgetFloatable), name);
            QVERIFY2(f.testFlag(QDockWidget::DockWidgetClosable), name);
        }

        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("tabbed"));
        for (const char* name : {"A", "B", "C"}) {
            QVERIFY2(!ws.dockFor(name)->features().testFlag(QDockWidget::DockWidgetMovable),
                     qPrintable(QString("dock '%1' is still movable in tabbed mode").arg(name)));
        }
    }

    // Dragging the divider between two panes resizes them.
    void sideBySidePanesResizeByDraggingTheDivider()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("sideBySide"));

        QDockWidget* a = ws.dockFor("A");
        QDockWidget* b = ws.dockFor("B");
        const int before = a->width();
        const QPoint divider((a->geometry().right() + b->geometry().left()) / 2 + 1,
                             a->geometry().center().y());
        QTest::mousePress(&ws, Qt::LeftButton, {}, divider);
        for (int dx = 10; dx <= 200; dx += 10) {
            QTest::mouseMove(&ws, divider + QPoint(dx, 0));
            QCoreApplication::processEvents();  // Qt applies each step on a 0 ms timer
        }
        QTest::mouseRelease(&ws, Qt::LeftButton, {}, divider + QPoint(200, 0));
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();

        QVERIFY2(a->width() > before + 100,
                 qPrintable(QString("pane A stayed %1 px wide (was %2) after "
                                    "dragging the divider 200 px")
                                .arg(a->width()).arg(before)));
    }

    // --- Which app is in front ---------------------------------------------
    //
    // Only that one may open a file dialog or ask for a secret, so the shell has to hear of every change. Qt tells of a click on a tab,
    // and of nothing else.

    void closingTheFrontTabNamesTheAppBehindIt()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"});
        QCOMPARE(front.name, QStringLiteral("B"));

        front.close("B");
        QCOMPARE(front.name, QStringLiteral("A"));
        front.close("A");
        QCOMPARE(front.name, QString());   // the welcome page
    }

    // From the workspace alone: a link opens an app before the window is shown, and nobody clicks on a tab.
    void anAppThatComesBeforeTheWindowIsNamed()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        QString named;
        connect(&ws, &WorkspaceArea::activeAppChanged, &ws, [&](const QString& app) { named = app; });
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
        QCOMPARE(named, QStringLiteral("A"));
        ws.show();
        for (int i = 0; i < 20; ++i) QCoreApplication::processEvents();
        QCOMPARE(named, QStringLiteral("A"));
    }

    // An app may have tabs of its own; they say nothing about the workspace.
    void anAppsOwnTabsAreNotTheWorkspaces()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A"});
        auto* tabs = new QTabWidget;
        tabs->addTab(new QLabel("one"), "One");
        ws.addPluginDock(tabs, "T", "App T");
        front.settle();
        ws.addPluginDock(makePluginWidget("C"), "C", "App C");
        front.settle();

        QSignalSpy said(&ws, &WorkspaceArea::activeAppChanged);
        front.close("C");
        QVERIFY2(front.name == "A" || front.name == "T", qPrintable(front.name));
        for (const auto& app : std::as_const(said)) QCOMPARE(app.at(0).toString(), front.name);   // not "nobody" in between
        const auto bars = shownBars(ws);
        QCOMPARE(bars.size(), 1);
        QCOMPARE(bars.first()->tabText(bars.first()->currentIndex()), "App " + front.name);
    }

    // The workspace is a page beside the managers' and the settings. An app can be uninstalled from a manager's.
    void anAppThatGoesBehindAnotherPageLeavesTheNextOneInFront()
    {
        QObject stubBackend;
        QStackedWidget pages;
        auto* ws = new WorkspaceArea(&stubBackend);
        pages.addWidget(ws);
        pages.addWidget(new QWidget);
        pages.resize(1200, 700);
        pages.show();
        AppInFront front(*ws, {"A", "B"});
        QCOMPARE(front.name, QStringLiteral("B"));

        pages.setCurrentIndex(1);
        front.settle();
        front.close("B");
        QCOMPARE(front.onScreen(), QString());
        QCOMPARE(front.name, QString());

        pages.setCurrentIndex(0);
        front.settle();
        QCOMPARE(front.onScreen(), QStringLiteral("A"));
        QCOMPARE(front.name, QStringLiteral("A"));
    }

    // The sidebar marks the app that was asked for last, which may still be starting: coming back to the same tab is no change.
    void comingBackToTheSameTabSaysNothing()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"});
        ws.hide();
        front.settle();
        QSignalSpy said(&ws, &WorkspaceArea::activeAppChanged);
        ws.show();
        front.settle();
        QCOMPARE(front.onScreen(), QStringLiteral("B"));
        QCOMPARE(said.count(), 0);
    }

    void sideBySideTheAppThatStaysIsInFront()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B", "C"});
        toggleLayoutMode(ws);
        QCOMPARE(front.name, QStringLiteral("C"));

        front.close("A");                  // not the one in front
        QCOMPARE(front.name, QStringLiteral("C"));
        front.close("C");
        QCOMPARE(front.name, QStringLiteral("B"));
    }

    void sideBySideTheAppThatIsClickedIsInFront()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"});
        toggleLayoutMode(ws);
        QVERIFY(QTest::qWaitForWindowActive(&ws));

        for (const QString name : {"A", "B", "A"}) {
            QTest::mouseClick(front.widgets.value(name), Qt::LeftButton);
            front.settle();
            QCOMPARE(front.name, name);
        }
        front.close("A");
        QCOMPARE(front.name, QStringLiteral("B"));
    }

    void changingTheLayoutNamesTheAppThatIsThenInFront()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        AppInFront front(ws, {"A", "B"});
        QTabBar* bar = tabBarOf(ws);
        bar->setCurrentIndex(tabIndexFor(bar, "Welcome"));
        front.settle();
        QCOMPARE(front.name, QString());

        toggleLayoutMode(ws);              // both apps are on the screen, and the welcome page is not
        QCOMPARE(front.name, QStringLiteral("B"));

        QVERIFY(QTest::qWaitForWindowActive(&ws));
        QTest::mouseClick(front.widgets.value("A"), Qt::LeftButton);
        front.settle();
        QCOMPARE(front.name, QStringLiteral("A"));
        toggleLayoutMode(ws);
        const auto shown = shownBars(ws);
        QCOMPARE(shown.size(), 1);         // never two groups of tabs, of which either could be in front
        QCOMPARE(shown.first()->tabText(shown.first()->currentIndex()), "App " + front.name);
    }

    void sideBySideWithOneAppCanStillReturnToTabbed()
    {
        QObject stubBackend;
        WorkspaceArea ws(&stubBackend);
        ws.resize(1200, 700);
        ws.show();
        ws.addPluginDock(makePluginWidget("A"), "A", "App A");
        ws.addPluginDock(makePluginWidget("B"), "B", "App B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        toggleLayoutMode(ws);
        ws.removePluginDock("B");
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        QCOMPARE(ws.layoutMode(), QStringLiteral("sideBySide"));

        toggleLayoutMode(ws);
        QCOMPARE(ws.layoutMode(), QStringLiteral("tabbed"));
        auto* welcome = ws.findChild<QDockWidget*>(QStringLiteral("__welcome_tab__"));
        QVERIFY(ws.tabifiedDockWidgets(welcome).contains(ws.dockFor("A")));
    }

    // --- Widget ownership — plugin dies with dock (Qt cascade) ------------
    //
    // When removePluginDock is called (typically by the unload path via
    // pluginWindowRemoveRequested), the dock is deleteLater'd and the
    // plugin widget dies with it via Qt's parent-child cascade — that's
    // what triggers the plugin's own destructor. Consumers must NOT hold
    // references to the plugin widget after removePluginDock returns.
    void removePluginDockDestroysPluginWidget()
    {
        WorkspaceArea ws;
        QWidget* w = makePluginWidget("A");
        QPointer<QWidget> track(w);

        ws.addPluginDock(w, "A");
        ws.removePluginDock("A");

        processDeferred();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        QVERIFY2(track.isNull(),
            "Plugin widget should be destroyed with the dock via Qt "
            "parent-child cascade — consumers rely on this to trigger "
            "the plugin's own destructor.");
    }

    // --- Theme ---------------------------------------------------------------

    // logos-basecamp#546: the workspace background and tab bars were
    // hardcoded #171717, so a custom theme left them dark.
    void chromeFollowsTheTheme()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("test.chrome"));
        QFile f(dir.filePath("test.chrome/theme.json"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"formatVersion\": 1, \"id\": \"test.chrome\", \"name\": \"Chrome\","
                " \"author\": \"tests\", \"mode\": \"dark\", \"palette\":"
                " {\"background\": \"#204060\", \"backgroundSecondary\": \"#305070\"}}");
        f.close();
        auto* store = Logos::ThemeStore::instance();
        store->addDirectory(dir.path());
        const auto restore = qScopeGuard([store] { store->setCurrent("dark"); });

        WorkspaceArea ws;
        ws.addPluginDock(makePluginWidget("A"), "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);
        QCOMPARE(ws.palette().color(QPalette::Window), QColor("#171717"));
        QVERIFY(bar->styleSheet().contains("rgba(23, 23, 23, 1.000)"));

        QVERIFY(store->setCurrent("test.chrome"));
        QCOMPARE(ws.palette().color(QPalette::Window), QColor("#204060"));
        QVERIFY2(bar->styleSheet().contains("background: rgba(32, 64, 96, 1.000)"),
                 qPrintable(bar->styleSheet()));
        QVERIFY(bar->styleSheet().contains("background: rgba(48, 80, 112, 0.600)"));
        QVERIFY(!bar->styleSheet().contains("rgba(23, 23, 23"));

        QVERIFY(store->setCurrent("dark"));
        QCOMPARE(ws.palette().color(QPalette::Window), QColor("#171717"));
    }

    // --- View width ----------------------------------------------------------

    // An app's view tells its Logos.Theme how wide it is, and follows it: a
    // dock's, and each one hot reload puts in its place.
    void appViewsFollowTheirWidth()
    {
        QTemporaryDir dir;
        QFile qml(dir.filePath("View.qml"));
        QVERIFY(qml.open(QIODevice::WriteOnly));
        qml.write("import QtQuick\nimport Logos.Theme\nItem { property real seen: Theme.viewWidth }\n");
        qml.close();
        const auto makeView = [&dir] {
            auto* view = new QQuickWidget;
            view->setAttribute(Qt::WA_DontShowOnScreen);
            view->setSource(QUrl::fromLocalFile(dir.filePath("View.qml")));
            return view;
        };
        const auto seen = [](QQuickWidget* view) { return view->rootObject()->property("seen").toReal(); };

        WorkspaceArea ws;
        QQuickWidget* docked = makeView();
        QVERIFY2(docked->rootObject(), qPrintable(docked->errors().value(0).toString()));
        docked->rootObject()->setWidth(390);
        ws.addPluginDock(docked, "A");
        QCOMPARE(seen(docked), 390.0);
        docked->rootObject()->setWidth(1024);
        QCOMPARE(seen(docked), 1024.0);

        auto* reloading = new ReloadingView(makeView);
        ws.addPluginDock(reloading, "B");
        reloading->reload();
        reloading->view()->rootObject()->setWidth(700);
        QCOMPARE(seen(reloading->view()), 700.0);
    }

    // The view a hot reload puts in its place takes its tab's state then: `isActiveTab` and the
    // `logosViewActive` its Host follows. A refused save leaves the app no view for a while, and a tab
    // change meanwhile reaches none [Fable's review of the port's follow-up]. ReloadingView's new view
    // starts with neither set, so each is read as set and with the tab's state.
    void aReloadedViewTakesItsTabsState()
    {
        QTemporaryDir dir;
        QFile qml(dir.filePath("View.qml"));
        QVERIFY(qml.open(QIODevice::WriteOnly));
        qml.write("import QtQuick\nItem {}\n");
        qml.close();
        const auto makeView = [&dir] {
            auto* view = new QQuickWidget;
            view->setSource(QUrl::fromLocalFile(dir.filePath("View.qml")));
            return view;
        };
        const auto state = [](QQuickWidget* view) {
            const QVariant tab = view->rootContext()->contextProperty(QStringLiteral("isActiveTab"));
            const QVariant host = view->property("logosViewActive");
            if (!tab.isValid() || !host.isValid()) return QStringLiteral("unset");
            return QStringLiteral("%1 %2").arg(tab.toBool()).arg(host.toBool());
        };

        WorkspaceArea ws;
        ws.resize(900, 600);
        ws.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ws));
        auto* reloading = new ReloadingView(makeView);
        ws.addPluginDock(reloading, "A");
        ws.addPluginDock(makePluginWidget("B"), "B");
        processDeferred();
        QTabBar* bar = tabBarOf(ws);
        QVERIFY(bar);

        bar->setCurrentIndex(tabIndexFor(bar, "A"));
        processDeferred();
        QTRY_COMPARE(state(reloading->view()), QStringLiteral("1 1"));
        reloading->reload();
        processDeferred();
        QCOMPARE(state(reloading->view()), QStringLiteral("1 1"));

        bar->setCurrentIndex(tabIndexFor(bar, "B"));
        processDeferred();
        QTRY_COMPARE(state(reloading->view()), QStringLiteral("0 0"));
        reloading->reload();
        processDeferred();
        QCOMPARE(state(reloading->view()), QStringLiteral("0 0"));
    }
};

QTEST_MAIN(WorkspaceAreaTest)
#include "workspace_area_test.moc"
