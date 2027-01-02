#include "WorkspaceArea.h"
#include "ShellDevQml.h"
#include "ThemeColours.h"
#include <ThemeManager.h>

#include <QApplication>
#include <QBoxLayout>
#include <QCursor>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QEasingCurve>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QHideEvent>
#include <QIcon>
#include <QImageReader>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPixmap>
#include <QPoint>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWidget>
#include "ShellQuickWidget.h"
#include <QResizeEvent>
#include <QScroller>
#include <QScrollerProperties>
#include <QShortcut>
#include <QShowEvent>
#include <QPainter>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QWheelEvent>

namespace {
// An app's view: the widget itself, or the one a host wraps it in (the app
// side's hot-reload container replaces its QQuickWidget on every save).
QQuickWidget* appQuickWidget(QWidget* w)
{
    if (auto* qw = qobject_cast<QQuickWidget*>(w)) return qw;
    return w ? w->findChild<QQuickWidget*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

// The cross that closes a tab, in the theme's colour: the style's own picture of one is black on some systems.
class TabCross : public QToolButton {
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(ThemeColours::color(underMouse() ? "text" : "textSecondary"), 1.5, Qt::SolidLine, Qt::RoundCap));
        const qreal inset = width() * 0.3;
        const QRectF cross = QRectF(rect()).adjusted(inset, inset, -inset, -inset);
        painter.drawLine(cross.topLeft(), cross.bottomRight());
        painter.drawLine(cross.topRight(), cross.bottomLeft());
    }
};

std::optional<QPoint> mouseOn(const QTabBar* tabBar)
{
    return tabBar->underMouse() ? std::optional(tabBar->mapFromGlobal(QCursor::pos())) : std::nullopt;
}

class ZeroTitleWidget : public QWidget {
public:
    explicit ZeroTitleWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(0);
    }
    QSize sizeHint() const override { return {0, 0}; }
    QSize minimumSizeHint() const override { return {0, 0}; }
};

// Overlay that "punches" antialiased rounded corners into the dock
// content. Sits above the plugin widget. In the 4 corner regions it
// paints the shell color, hiding the plugin's square corners; the
// interior is left transparent so the plugin shows through unmodified.
// This is why the rounded edges look smooth — QPainter antialiasing on
// the QPainterPath — instead of the staircase you get with setMask
// (which is 1-bit region clipping, no antialiasing).
//
// Transparent-for-mouse so clicks pass through to the plugin.
class CornerCutOverlay : public QWidget {
public:
    explicit CornerCutOverlay(QWidget* parent = nullptr, qreal radius = 16.0)
        : QWidget(parent), m_radius(radius)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
        setAutoFillBackground(false);
        connect(Logos::ThemeStore::instance(), &Logos::ThemeStore::paletteChanged, this, [this] { update(); });
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        // Full rect minus rounded interior = 4 corner slivers.
        QPainterPath outer;
        outer.addRect(rect());
        QPainterPath inner;
        inner.addRoundedRect(rect(), m_radius, m_radius);

        p.fillPath(outer.subtracted(inner),
                   ThemeColours::color("background"));
    }

private:
    qreal  m_radius;
};

// Transparent wrapper around the plugin widget inside a dock. Gives us:
//   * 4px vertical gap between the tab bar and the plugin content —
//     via the layout's top contentsMargin.
//   * Antialiased 16px rounded corners — via CornerCutOverlay (see above).
//     Not using setMask because it's binary/staircase; not using
//     stylesheet border-radius because it doesn't clip children.
class DockCard : public QWidget {
public:
    explicit DockCard(QWidget* pluginWidget, QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("dockCard"));
        setAutoFillBackground(false);
        setAttribute(Qt::WA_TranslucentBackground);

        auto* lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, ThemeColours::metric("spacing.tiny"), 0, 0);   // gap under the tab strip
        lay->setSpacing(0);
        if (pluginWidget) lay->addWidget(pluginWidget);

        m_cornerOverlay = new CornerCutOverlay(this);
        m_cornerOverlay->raise();
    }

    QWidget* pluginWidget() const {
        if (!layout() || layout()->count() == 0) return nullptr;
        return layout()->itemAt(0)->widget();
    }

    // Shows `panel` in the plugin's place. The plugin widget stays at index 0,
    // where every lookup reads it, only hidden; removing the dock deletes the
    // panel with the card.
    void showPanel(QWidget* panel) {
        if (QWidget* w = pluginWidget()) w->hide();
        layout()->addWidget(panel);
        if (m_cornerOverlay) m_cornerOverlay->raise();
    }

    // The plugin is back. False when no panel was there.
    bool removePanel() {
        const bool there = layout()->count() > 1;
        while (layout()->count() > 1) {
            QLayoutItem* item = layout()->takeAt(1);
            if (QWidget* panel = item->widget()) {
                panel->hide();
                panel->deleteLater();
            }
            delete item;
        }
        if (QWidget* w = pluginWidget()) w->show();
        return there;
    }

    // Detach the plugin widget so the caller (UIPluginManager) retains
    // ownership — mirrors the ownership contract WorkspaceArea gives
    // its consumers.
    QWidget* releasePluginWidget() {
        if (!layout() || layout()->count() == 0) return nullptr;
        QLayoutItem* item = layout()->takeAt(0);
        QWidget* w = item ? item->widget() : nullptr;
        delete item;
        if (w) w->setParent(nullptr);
        return w;
    }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        if (m_cornerOverlay) {
            // Cover only the plugin area (below the 4px top gap). If
            // the overlay covered the full rect, its top corner slivers
            // would extend into the 4px gap AND clip the plugin's real
            // top edge with shell-colored fills.
            m_cornerOverlay->setGeometry(0, kTopGap, width(), height() - kTopGap);
            m_cornerOverlay->raise();   // stay on top of plugin
        }
    }

    static constexpr int kTopGap = 4;

private:
    CornerCutOverlay* m_cornerOverlay = nullptr;
};

// Movable only in side-by-side: a drop there can only split. In tabbed mode a
// drag would pull the app out of the tab bar into a split.
QDockWidget::DockWidgetFeatures appDockFeatures(bool sideBySide)
{
    QDockWidget::DockWidgetFeatures f = QDockWidget::DockWidgetClosable;
    if (sideBySide) f |= QDockWidget::DockWidgetMovable;
    return f;
}

constexpr int kTabBarInsetPx = 24;
const QString kTabBarSpacerName = QStringLiteral("__tabbar_spacer__");

// Resolving the welcome tab's icon out of qrc. Two traps here, both of which
// produced a silently blank tab:
//   * QIcon(path) is NOT null for a path that does not exist — it still gets an
//     engine, so isNull() returns false. availableSizes() is the honest check.
//   * qt_add_qml_module nests RESOURCES under <prefix>/<uri>/<source-relative
//     path>, so the directory appears twice — the same shape as the
//     WelcomePage.qml URL above, and easy to get wrong by hand.
// So: try the known paths, verify the icon carries real pixmap data, then fall
// back to a search; on failure list what IS there rather than leaving the next
// person to guess.
QIcon welcomeTabIcon()
{
    static QIcon cached;
    // Only a resolved icon is cached — caching a failure would make an early
    // call, before resources register, permanent.
    if (!cached.availableSizes().isEmpty())
        return cached;

    const QStringList candidates = {
        QStringLiteral(":/qt/qml/Basecamp/Icons/Basecamp/Icons/tent.png"),
        QStringLiteral(":/qt/qml/Basecamp/Icons/tent.png"),
    };
    for (const QString& path : candidates) {
        QIcon icon(path);
        if (!icon.availableSizes().isEmpty()) {
            cached = icon;
            return cached;
        }
    }

    QDirIterator it(QStringLiteral(":"), QStringList{QStringLiteral("tent.png")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QIcon icon(it.next());
        if (!icon.availableSizes().isEmpty()) {
            cached = icon;
            return cached;
        }
    }

    qWarning() << "WorkspaceArea: tent.png not resolvable in qrc; the welcome "
                  "tab will be blank. Tried:" << candidates;
    QDirIterator listing(QStringLiteral(":/qt/qml/Basecamp/Icons"),
                         QDir::Files, QDirIterator::Subdirectories);
    QStringList found;
    while (listing.hasNext() && found.size() < 20) found << listing.next();
    qWarning() << "WorkspaceArea: qrc under Basecamp/Icons contains:"
               << (found.isEmpty() ? QStringList{QStringLiteral("<nothing>")}
                                   : found);
    return {};
}

// The app's picture, or the one that Basecamp has for modules. A view without one answers windowIcon() with the program's, which is Basecamp's.
QIcon appTabIcon(const QWidget* view)
{
    if (view->testAttribute(Qt::WA_SetWindowIcon)) return view->windowIcon();
    QImageReader neutral(QStringLiteral(":/qt/qml/Basecamp/Icons/Basecamp/Icons/module.svg"));
    neutral.setScaledSize(QSize(48, 48));
    return QIcon(QPixmap::fromImageReader(&neutral));
}
}  // namespace

WorkspaceArea::WorkspaceArea(QObject* backend, QWidget* parent)
    : QMainWindow(parent)
{
    setObjectName(QStringLiteral("workspace"));
    setWindowFlags(Qt::Widget);

    setDockOptions(QMainWindow::AllowNestedDocks
                   | QMainWindow::AllowTabbedDocks
                   | QMainWindow::AnimatedDocks);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);

    ThemeColours::fillWithBackground(this);
    setContentsMargins(0, 0, 0, 0);

    if (backend) {
        m_welcomeWidget = makeShellQuickWidget(this);
        m_welcomeWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
        ThemeColours::clearToBackground(m_welcomeWidget);
        m_welcomeWidget->rootContext()->setContextProperty("backend", backend);
        ShellDevQml::load(m_welcomeWidget,
            QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/WelcomePage.qml")),
            [this](QObject* root) {
                Logos::ThemeManager::followViewWidth(qobject_cast<QQuickItem*>(root));
                wireWelcomePage(root);
            });

        if (m_welcomeWidget->status() == QQuickWidget::Error) {
            qWarning() << "WorkspaceArea: WelcomePage.qml failed to load:"
                       << m_welcomeWidget->errors();
        }

        m_welcomeDock = new QDockWidget(this);
        m_welcomeDock->setObjectName(QStringLiteral("__welcome_tab__"));
        m_welcomeDock->setWindowTitle(tr("Welcome"));
        m_welcomeDock->setWindowIcon(welcomeTabIcon());
        m_welcomeDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
        m_welcomeDock->setTitleBarWidget(new ZeroTitleWidget(m_welcomeDock));
        m_welcomeDock->setWidget(m_welcomeWidget);
        addDockWidget(Qt::LeftDockWidgetArea, m_welcomeDock);
        m_firstDock = m_welcomeDock;

        m_tabBarSpacer = new QDockWidget(this);
        m_tabBarSpacer->setObjectName(kTabBarSpacerName);
        m_tabBarSpacer->setWindowTitle(kTabBarSpacerName);
        m_tabBarSpacer->setFeatures(QDockWidget::NoDockWidgetFeatures);
        m_tabBarSpacer->setTitleBarWidget(new ZeroTitleWidget(m_tabBarSpacer));
        auto* spacerBody = new QWidget;
        spacerBody->setMaximumSize(0, 0);
        m_tabBarSpacer->setWidget(spacerBody);
        tabifyDockWidget(m_welcomeDock, m_tabBarSpacer);
        m_welcomeDock->raise();

        auto* centralStub = new QWidget(this);
        centralStub->setMaximumSize(0, 0);
        setCentralWidget(centralStub);
        centralStub->hide();

        // Behind an app the page is hidden (syncWelcomeVisibility). Its dock would then shrink to 0x0, as Qt gives a dock the limits of what
        // is in it, and keep that size when the page is shown again: a blank workspace until the window is resized.
        QSizePolicy fills(QSizePolicy::Expanding, QSizePolicy::Expanding);
        fills.setRetainSizeWhenHidden(true);
        m_welcomeWidget->setSizePolicy(fills);

        if (!m_welcomeWidget->rootObject()) {
            qWarning() << "WorkspaceArea: WelcomePage.qml loaded but "
                          "rootObject is null — navigation not wired.";
        }
    } else {
        auto* placeholder = new QWidget(this);
        placeholder->setMaximumSize(0, 0);
        setCentralWidget(placeholder);
    }
    installEventFilter(this);

    // Side by side there is no tab to click: the app in front is the one that the person works in.
    connect(qApp, &QApplication::focusChanged, this, [this]() {
        const QWidget* now = QApplication::focusWidget();
        if (!m_sideBySide || !now) return;
        for (auto it = m_docks.cbegin(); it != m_docks.cend(); ++it)
            if (it.value()->isAncestorOf(now)) return setActiveApp(it.key());
    }, Qt::QueuedConnection);

    // Ctrl+Shift+L (Cmd on macOS) flips between tabbed and side-by-side.
    // Experimental; Settings → Appearance documents it.
    auto* sc = new QShortcut(QKeySequence("Ctrl+Shift+L"), this);
    connect(sc, &QShortcut::activated, this,
            &WorkspaceArea::toggleLayoutModeForTesting);
}

void WorkspaceArea::toggleLayoutModeForTesting()
{
    QTimer::singleShot(0, this, [this]() {
        if (m_sideBySide) applyLayoutMode(false);
        else if (m_dockOrder.size() >= 2) applyLayoutMode(true);
    });
}

void WorkspaceArea::applyLayoutMode(bool sideBySide)
{
    m_sideBySide = sideBySide;

    QMainWindow::DockOptions opts = QMainWindow::AllowNestedDocks
                                  | QMainWindow::AnimatedDocks;
    if (!m_sideBySide) opts |= QMainWindow::AllowTabbedDocks;
    setDockOptions(opts);

    for (const QString& n : m_dockOrder)
        if (auto* d = m_docks.value(n)) removeDockWidget(d);
    if (m_welcomeDock) {
        removeDockWidget(m_welcomeDock);
        removeDockWidget(m_tabBarSpacer);
    }

    QDockWidget* prev = nullptr;
    if (m_welcomeDock && !m_sideBySide) {
        addDockWidget(Qt::LeftDockWidgetArea, m_welcomeDock);
        tabifyDockWidget(m_welcomeDock, m_tabBarSpacer);
        m_welcomeDock->setVisible(true);
        m_tabBarSpacer->setVisible(true);
        prev = m_welcomeDock;
    }
    for (int i = 0; i < m_dockOrder.size(); ++i) {
        auto* d = m_docks.value(m_dockOrder.at(i));
        if (!d) continue;

        if (auto* prevBar = d->titleBarWidget()) prevBar->deleteLater();
        d->setTitleBarWidget(m_sideBySide
            ? nullptr
            : static_cast<QWidget*>(new ZeroTitleWidget(d)));
        d->setFeatures(appDockFeatures(m_sideBySide));

        if (!prev) {
            addDockWidget(Qt::LeftDockWidgetArea, d);
        } else if (m_sideBySide) {
            placeDockInGrid(d, i);
        } else {
            tabifyDockWidget(prev, d);
        }
        d->setVisible(true);  // removeDockWidget hides as a side effect
        if (auto* w = d->widget()) w->show();
        prev = d;
    }
    m_firstDock = (m_welcomeDock && !m_sideBySide)
        ? m_welcomeDock
        : (m_dockOrder.isEmpty() ? nullptr : m_docks.value(m_dockOrder.first()));
    if (!m_sideBySide && !m_dockOrder.isEmpty())
        if (auto* d = m_docks.value(m_dockOrder.last())) d->raise();

    if (m_sideBySide) {
        // Equalize row widths + row heights so each cell is roughly the
        // same size. Rows aren't uniform on remove (Qt collapses splits),
        // but on toggle we get a clean grid.
        const int rows = (m_dockOrder.size() + kColsPerRow - 1) / kColsPerRow;
        QList<QDockWidget*> firstOfEachRow;
        for (int r = 0; r < rows; ++r) {
            if (auto* d = m_docks.value(m_dockOrder.at(r * kColsPerRow)))
                firstOfEachRow.append(d);
        }
        if (rows > 1) {
            const int rowH = qMax(1, height() / rows);
            QList<int> rowHeights(firstOfEachRow.size(), rowH);
            resizeDocks(firstOfEachRow, rowHeights, Qt::Vertical);
        }
        // Equalize columns within each row.
        for (int r = 0; r < rows; ++r) {
            QList<QDockWidget*> row;
            const int start = r * kColsPerRow;
            const int end   = qMin(start + kColsPerRow, int(m_dockOrder.size()));
            for (int i = start; i < end; ++i)
                if (auto* d = m_docks.value(m_dockOrder.at(i)))
                    row.append(d);
            if (row.size() > 1) {
                const int colW = qMax(1, width() / row.size());
                QList<int> colWidths(row.size(), colW);
                resizeDocks(row, colWidths, Qt::Horizontal);
            }
        }
    }

    QTimer::singleShot(0, this, [this]() {
        styleAllTabBars();
        tellAppInFront();
    });
    syncWelcomeVisibility();
    updateQmlPluginActiveStates();
    emit dockLayoutChanged();
}

WorkspaceArea::~WorkspaceArea() = default;

void WorkspaceArea::placeDockInGrid(QDockWidget* dock, int gridIndex)
{
    // Precondition: caller guarantees gridIndex >= 1 (index 0 is the
    // anchor and goes through addDockWidget). gridIndex is the target
    // position — i.e., where `dock` will land — not the current
    // m_dockOrder size at the callsite. When toggling from tabbed to
    // grid we iterate all existing docks and pass their new index.
    const int col = gridIndex % kColsPerRow;
    const int row = gridIndex / kColsPerRow;

    if (col == 0) {
        // Start of a new row — split vertically off the first dock
        // of the previous row so this row anchors below it.
        const int prevRowFirst = (row - 1) * kColsPerRow;
        if (auto* anchor = m_docks.value(m_dockOrder.value(prevRowFirst))) {
            splitDockWidget(anchor, dock, Qt::Vertical);
        } else {
            // Fallback: no previous row (shouldn't happen when
            // gridIndex >= kColsPerRow) — just addDockWidget so we
            // don't leave the dock unparented.
            addDockWidget(Qt::LeftDockWidgetArea, dock);
        }
    } else {
        // Continue the current row — horizontal split against the
        // previous dock in this row (its m_dockOrder index is
        // gridIndex - 1).
        if (auto* leftNeighbor = m_docks.value(m_dockOrder.value(gridIndex - 1))) {
            splitDockWidget(leftNeighbor, dock, Qt::Horizontal);
        } else {
            addDockWidget(Qt::LeftDockWidgetArea, dock);
        }
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool WorkspaceArea::addPluginDock(QWidget* pluginWidget,
                                  const QString& moduleName,
                                  const QString& displayLabel,
                                  bool behind)
{
    if (!pluginWidget || moduleName.isEmpty()) return true;
    if (m_docks.contains(moduleName)) {
        if (auto* card = dynamic_cast<DockCard*>(m_docks.value(moduleName)->widget());
            card && card->pluginWidget() == pluginWidget && card->removePanel()) {
            updateQmlPluginActiveStates();   // the view's QML is a new one
            return false;
        }
        if (!behind) activatePluginDock(moduleName);
        return true;
    }

    const QString title = displayLabel.isEmpty() ? moduleName : displayLabel;
    auto* dock = new QDockWidget(title, this);
    dock->setObjectName(moduleName);
    dock->setWidget(new DockCard(pluginWidget, dock));
    dock->setAllowedAreas(Qt::AllDockWidgetAreas);
    dock->setFeatures(appDockFeatures(m_sideBySide));
    if (m_sideBySide) {
        dock->setTitleBarWidget(nullptr);
    } else {
        dock->setTitleBarWidget(new ZeroTitleWidget(dock));
    }
    dock->installEventFilter(this);
    pluginWidget->installEventFilter(this);
    followAppViewWidth(pluginWidget);

    dock->setWindowIcon(appTabIcon(pluginWidget));

    if (!m_firstDock) {
        addDockWidget(Qt::LeftDockWidgetArea, dock);
        m_firstDock = dock;
    } else if (m_sideBySide) {
        placeDockInGrid(dock, m_dockOrder.size());
    } else {
        const auto app = appInFront();
        QDockWidget* before = !app ? m_firstDock : app->isEmpty() ? m_welcomeDock : m_docks.value(*app);
        tabifyDockWidget(m_firstDock, dock);
        (behind && before ? before : dock)->raise();
    }

    m_docks[moduleName] = dock;
    m_dockOrder.append(moduleName);

    QTimer::singleShot(0, this, [this, moduleName, behind]() {
        styleAllTabBars();
        if (!behind) activatePluginDock(moduleName);
        tellAppInFront();   // its tab may have come to the front before the bar was listened to
    });
    updateQmlPluginActiveStates();
    syncWelcomeVisibility();
    emit dockLayoutChanged();
    return true;
}

void WorkspaceArea::removePluginDock(const QString& name)
{
    auto it = m_docks.find(name);
    if (it == m_docks.end()) return;

    QDockWidget* dock = it.value();
    m_docks.erase(it);
    m_dockOrder.removeAll(name);

    removeDockWidget(dock);
    dock->deleteLater();

    if (m_firstDock == dock) {
        m_firstDock = (m_welcomeDock && !m_sideBySide)
            ? m_welcomeDock
            : (m_dockOrder.isEmpty() ? nullptr : m_docks.value(m_dockOrder.first()));
    }

    if (m_sideBySide && m_dockOrder.isEmpty() && m_welcomeDock)
        applyLayoutMode(false);

    QTimer::singleShot(0, this, [this]() {
        styleAllTabBars();
        tellAppInFront();
    });
    updateQmlPluginActiveStates();
    if (m_dockOrder.isEmpty() && m_welcomeDock) {
        m_welcomeDock->show();
        m_welcomeDock->raise();
    }

    syncWelcomeVisibility();
    emit dockLayoutChanged();
}

void WorkspaceArea::closeDock(const QString& moduleName)
{
    if (!m_docks.contains(moduleName)) return;
    emit pluginClosed(moduleName);
}

void WorkspaceArea::closeAppInFront()
{
    if (const auto app = appInFront()) closeDock(*app);   // the welcome page is none
}

void WorkspaceArea::activatePluginDock(const QString& moduleName)
{
    QDockWidget* dock = m_docks.value(moduleName);
    if (!dock) return;

    dock->show();
    dock->raise();
    if (m_sideBySide) setActiveApp(moduleName);
    syncWelcomeVisibility();

    for (QTabBar* bar : findChildren<QTabBar*>()) {
        for (int i = 0; i < bar->count(); ++i) {
            if (isTabOf(dock, bar, i)) {
                bar->setCurrentIndex(i);
                break;
            }
        }
    }
    updateQmlPluginActiveStates();
}

// By its dock and never by its text, which an app chooses: two apps may have the same name, and an app may have the name of the
// Welcome tab or of the spacer. Qt keeps each tab's dock in its data (QDockAreaLayoutInfo::updateTabBar) and finds docks by it.
bool WorkspaceArea::isTabOf(const QDockWidget* dock, const QTabBar* tabBar, int index)
{
    return dock && tabBar
        && qvariant_cast<quintptr>(tabBar->tabData(index)) == reinterpret_cast<quintptr>(dock);
}

QString WorkspaceArea::appOfTab(const QTabBar* tabBar, int index) const
{
    for (auto it = m_docks.cbegin(); it != m_docks.cend(); ++it) {
        if (isTabOf(it.value(), tabBar, index)) return it.key();
    }
    return {};
}

QString WorkspaceArea::nameForWidget(QWidget* w) const
{
    if (!w) return {};
    for (auto it = m_docks.cbegin(); it != m_docks.cend(); ++it) {
        QWidget* dockChild = it.value()->widget();
        if (dockChild == w) return it.key();
        if (auto* card = dynamic_cast<DockCard*>(dockChild)) {
            if (card->pluginWidget() == w) return it.key();
        }
    }
    return {};
}

void WorkspaceArea::removePluginDock(QWidget* pluginWidget)
{
    const QString name = nameForWidget(pluginWidget);
    if (!name.isEmpty()) removePluginDock(name);
}

void WorkspaceArea::followAppViewWidth(QWidget* appView)
{
    followQuickWidgetWidth(appQuickWidget(appView));
    // The app side's hot-reload view replaces its QQuickWidget on every save.
    if (appView && appView->metaObject()->indexOfSignal("viewReplaced(QQuickWidget*)") >= 0)
        connect(appView, SIGNAL(viewReplaced(QQuickWidget*)),
                this, SLOT(appViewReplaced(QQuickWidget*)), Qt::UniqueConnection);
}

// A new view from a hot reload: it follows the width, and takes the tab's state now. A refused save left no
// view the workspace could reach, so a tab change meanwhile reached neither `isActiveTab` nor its Host's
// `logosViewActive` [Fable's review of the port's follow-up].
void WorkspaceArea::appViewReplaced(QQuickWidget* view)
{
    followQuickWidgetWidth(view);
    updateQmlPluginActiveStates();
}

void WorkspaceArea::followQuickWidgetWidth(QQuickWidget* view)
{
    if (auto* root = view ? qobject_cast<QQuickItem*>(view->rootObject()) : nullptr)
        Logos::ThemeManager::followViewWidth(root);
}

bool WorkspaceArea::showStoppedPanel(QWidget* pluginWidget, QWidget* panel)
{
    QDockWidget* dock = m_docks.value(nameForWidget(pluginWidget));
    auto* card = dock ? dynamic_cast<DockCard*>(dock->widget()) : nullptr;
    if (!card) return false;
    card->showPanel(panel);
    return true;
}

void WorkspaceArea::activatePluginDock(QWidget* pluginWidget)
{
    const QString name = nameForWidget(pluginWidget);
    if (!name.isEmpty()) activatePluginDock(name);
}

// ---------------------------------------------------------------------------
// Tab-bar styling (ported from MdiView::customizeTabBarStyle +
// insetTabBarGeometry).
// ---------------------------------------------------------------------------

void WorkspaceArea::customizeTabBarStyle(QTabBar* tabBar)
{
    if (!tabBar) return;

    tabBar->setDocumentMode(true);
    tabBar->setDrawBase(false);
    tabBar->setAutoHide(false);
    tabBar->setAutoFillBackground(false);
    tabBar->setElideMode(Qt::ElideRight);
    tabBar->setUsesScrollButtons(false);
    tabBar->setExpanding(false);
    tabBar->setIconSize(QSize(15, 15));
    tabBar->setMovable(true);
    QScroller::grabGesture(tabBar, QScroller::TouchGesture);
    QScrollerProperties props = QScroller::scroller(tabBar)->scrollerProperties();
    props.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    props.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    props.setScrollMetric(QScrollerProperties::ScrollingCurve, QEasingCurve::OutCubic);
    QScroller::scroller(tabBar)->setScrollerProperties(props);

    ThemeColours::bind(tabBar, [tabBar] {
        tabBar->setStyleSheet(QStringLiteral(R"(
            QTabBar {
                background: %1;
                border: none;
                qproperty-drawBase: false;
            }

            QTabBar::tab {
                background: %2;
                color: %3;

                padding: 0px %6px 0px %7px;
                margin-right: 10px;

                border-top-left-radius: 10px;
                border-top-right-radius: 10px;
                height: 20px;
                min-width: 120px;
            }

            QTabBar::tab:!selected {
                background: %4;
                color: %5;
            }

            QTabBar::tab:hover {
                background: %2;
            }

            QTabBar::tab:selected:focus {
                color: %8;
                border-bottom: 2px solid %8;
                height: 18px;   /* as tall as before: the bar would cut the line off */
            }
        )").arg(ThemeColours::css("background"),
                ThemeColours::css("backgroundSecondary"),
                ThemeColours::css("textSecondary"),
                ThemeColours::css("backgroundSecondary", 0.6),
                ThemeColours::css("textTertiary"))
            .arg(ThemeColours::metric("spacing.small"))
            .arg(ThemeColours::metric("spacing.tiny"))
            .arg(ThemeColours::css("text")));
    });

    connect(tabBar, &QTabBar::tabMoved, this, [this, tabBar](int from, int to) {
        Q_UNUSED(from)
        Q_UNUSED(to)
        QPointer<QTabBar> guard(tabBar);
        QTimer::singleShot(0, this, [this, guard]() {
            if (guard) installTabBarCloseButtons(guard);
        });
    });

    connect(tabBar, &QTabBar::tabCloseRequested, this,
            [this, tabBar](int index) {
                const QString moduleName = appOfTab(tabBar, index);
                if (moduleName.isEmpty()) return;   // the welcome page
                emit pluginClosed(moduleName);
            });

    // Track tab-current changes so we can update plugin isActiveTab and
    // sync the sidebar's active-app highlight (backend.currentVisibleApp).
    connect(tabBar, &QTabBar::currentChanged, this,
            [this, tabBar](int index) {
                Q_UNUSED(index)
                showCrosses(tabBar, mouseOn(tabBar));
                updateQmlPluginActiveStates();
                syncWelcomeVisibility();
                QPointer<QTabBar> guard(tabBar);
                QTimer::singleShot(0, this, [this, guard]() {
                    if (!guard) return;
                    if (const auto app = appInFrontOf(guard)) setActiveApp(*app);
                });
            });
}

// The app of the tab that this bar shows, "" for the welcome page's; nothing when the bar says nothing.
std::optional<QString> WorkspaceArea::appInFrontOf(const QTabBar* tabBar) const
{
    const int idx = tabBar->currentIndex();
    if (idx < 0 || isTabOf(m_tabBarSpacer, tabBar, idx)) return std::nullopt;
    return appOfTab(tabBar, idx);
}

std::optional<QString> WorkspaceArea::appInFront() const
{
    if (m_sideBySide) {   // all are on the screen: the one before, or else the one that was opened last
        if (m_dockOrder.isEmpty()) return std::nullopt;
        return m_docks.contains(m_activeApp) ? m_activeApp : m_dockOrder.last();
    }
    std::optional<QString> app;
    for (const QTabBar* bar : findChildren<QTabBar*>(Qt::FindDirectChildrenOnly)) {   // not those of an app
        if (bar->isHidden()) continue;   // Qt keeps the bars that it does not need
        if (const auto its = appInFrontOf(bar)) app = its;
    }
    return app;
}

QList<QWidget*> WorkspaceArea::parts() const
{
    const auto seen = [](const QWidget* w) { return w && !w->visibleRegion().isEmpty(); };   // Qt keeps the docks and bars that are behind
    QList<QWidget*> all;
    for (const QString& app : m_dockOrder)
        if (QWidget* dock = m_docks.value(app); seen(dock)) all.append(dock);
    if (all.isEmpty() && seen(m_welcomeWidget)) all.append(m_welcomeWidget);
    for (QTabBar* bar : findChildren<QTabBar*>(Qt::FindDirectChildrenOnly))   // not those of an app
        if (seen(bar)) all.append(bar);
    return all;
}

// After a change that was no click on a tab: Qt says nothing when another tab comes to the front because the one before it was removed.
void WorkspaceArea::tellAppInFront()
{
    if (const auto app = appInFront()) setActiveApp(*app);
}

void WorkspaceArea::setActiveApp(QString name)
{
    m_activeApp = name;
    emit activeAppChanged(name);
}

void WorkspaceArea::installTabBarCloseButtons(QTabBar* tabBar)
{
    if (!tabBar) return;
    const QTabBar::ButtonPosition closeSide = QTabBar::LeftSide;
    for (int i = 0; i < tabBar->count(); ++i) {
        if (isTabOf(m_welcomeDock, tabBar, i) || isTabOf(m_tabBarSpacer, tabBar, i)) continue;
        if (tabBar->tabButton(i, closeSide)) continue;
        auto* btn = new TabCross(tabBar);
        const int closeSize = ThemeColours::metric("size.iconXSmall");
        btn->setFixedSize(closeSize, closeSize);
        btn->setCursor(Qt::PointingHandCursor);
        ThemeColours::bind(btn, [btn, closeSize] {
            btn->setStyleSheet(QStringLiteral(R"(
                QToolButton { background: transparent; border: none; }
                QToolButton:hover { background: %1; border-radius: %2px; }
            )").arg(ThemeColours::css("text", 0.1)).arg(closeSize / 2));
        });
        connect(btn, &QToolButton::clicked, this, [tabBar, btn, closeSide]() {
            for (int j = 0; j < tabBar->count(); ++j) {
                if (tabBar->tabButton(j, closeSide) == btn) {
                    emit tabBar->tabCloseRequested(j);
                    break;
                }
            }
        });
        tabBar->setTabButton(i, closeSide, btn);   // which shows it
    }
    showCrosses(tabBar, mouseOn(tabBar));
    tabBar->setMouseTracking(true);
    hideSpacerTab(tabBar);
}

// Always on the tab in front, since the keys bring no mouse over a tab and a finger only when it taps one, and on the one under the mouse.
void WorkspaceArea::showCrosses(QTabBar* tabBar, std::optional<QPoint> mouse)
{
    for (int i = 0; i < tabBar->count(); ++i) {
        QWidget* cross = tabBar->tabButton(i, QTabBar::LeftSide);
        if (!cross) continue;
        const bool under = mouse && (tabBar->tabRect(i).contains(*mouse) || cross->geometry().contains(*mouse));
        cross->setVisible(under || i == tabBar->currentIndex());
    }
}

void WorkspaceArea::hideSpacerTab(QTabBar* tabBar)
{
    if (!tabBar) return;
    for (int i = 0; i < tabBar->count(); ++i) {
        if (!isTabOf(m_tabBarSpacer, tabBar, i)) continue;
        tabBar->setTabVisible(i, false);
        tabBar->setTabEnabled(i, false);   // block drag and click
        break;
    }
}

void WorkspaceArea::insetTabBarGeometry(QTabBar* tabBar, int insetPx)
{
    if (!tabBar) return;
    QWidget* p = tabBar->parentWidget();
    if (!p) return;

    QRect g = tabBar->geometry();
    tabBar->setGeometry(insetPx, g.y(),
                        p->width() - insetPx - kTabBarInsetPx, g.height());
}

void WorkspaceArea::styleAllTabBars()
{
    static const char* kStyledMarker = "logosStyled";
    // The docks' tab bars only, which Qt makes this window's children; an
    // app's own tab bars are left as the app made them.
    for (auto* tabBar : findChildren<QTabBar*>(Qt::FindDirectChildrenOnly)) {
        if (!tabBar->property(kStyledMarker).toBool()) {
            tabBar->setProperty(kStyledMarker, true);
            customizeTabBarStyle(tabBar);
            tabBar->installEventFilter(this);
        }
        // Re-run close-button install in case Qt grew the tab count.
        installTabBarCloseButtons(tabBar);

        for (int i = 0; i < tabBar->count(); ++i) {
            if (isTabOf(m_welcomeDock, tabBar, i)) {
                static const QIcon welcomeIcon = welcomeTabIcon();
                if (!welcomeIcon.isNull()) tabBar->setTabIcon(i, welcomeIcon);
                continue;
            }

            if (auto* dock = m_docks.value(appOfTab(tabBar, i))) {
                tabBar->setTabIcon(i, dock->windowIcon());
            }
        }

        if (tabBar->x() != kTabBarInsetPx)
            insetTabBarGeometry(tabBar, kTabBarInsetPx);
    }
}

// ---------------------------------------------------------------------------
// Plugin active-state propagation (port of MdiView::updateQmlPluginActiveStates)
// ---------------------------------------------------------------------------
void WorkspaceArea::syncWelcomeVisibility()
{
    if (!m_welcomeWidget) return;

    // Side-by-side has no welcome tab; the page stays hidden.
    bool welcomeIsCurrent = !m_sideBySide;
    for (QTabBar* bar : m_sideBySide ? QList<QTabBar*>{} : findChildren<QTabBar*>()) {
        const int idx = bar->currentIndex();
        if (idx < 0) continue;
        welcomeIsCurrent = isTabOf(m_welcomeDock, bar, idx) || isTabOf(m_tabBarSpacer, bar, idx);
        break;
    }

    if (m_welcomeWidget->isVisible() != welcomeIsCurrent)
        m_welcomeWidget->setVisible(welcomeIsCurrent);
    if (!welcomeIsCurrent) clearWelcomeSearch();
}

void WorkspaceArea::wireWelcomePage(QObject* root)
{
    connect(root, SIGNAL(discoverApplicationsClicked()),
            this,    SIGNAL(discoverApplicationsClicked()));
    connect(root, SIGNAL(managePackagesClicked()),
            this,    SIGNAL(managePackagesClicked()));
    connect(root, SIGNAL(reopenAppRequested(QString)),
            this,    SIGNAL(reopenAppRequested(QString)));
    connect(root, SIGNAL(appActivated(QString,QString)),
            this,    SIGNAL(appActivated(QString,QString)));
    connect(root, SIGNAL(packageActivated(QString)),
            this,    SIGNAL(packageActivated(QString)));
    connect(root, SIGNAL(packageInstallRequested(QString)),
            this,    SIGNAL(packageInstallRequested(QString)));
    connect(root, SIGNAL(showAllResultsRequested(QString,QString)),
            this,    SIGNAL(showAllResultsRequested(QString,QString)));
}

QQuickWidget* WorkspaceArea::activeDockWidget() const
{
    for (auto it = m_docks.cbegin(); it != m_docks.cend(); ++it) {
        QDockWidget* dock = it.value();
        if (!dock || dock->visibleRegion().isEmpty()) continue;
        QWidget* dockChild = dock->widget();
        if (auto* card = dynamic_cast<DockCard*>(dockChild))
            dockChild = card->pluginWidget();
        if (auto* qw = appQuickWidget(dockChild))
            return qw;
    }
    return nullptr;
}

void WorkspaceArea::updateQmlPluginActiveStates()
{
    const bool workspaceVisible = isVisible();
    for (auto it = m_docks.cbegin(); it != m_docks.cend(); ++it) {
        QDockWidget* dock = it.value();
        QWidget* dockChild = dock->widget();
        // Plugin widgets are wrapped in DockCard; unwrap before casting.
        if (auto* card = dynamic_cast<DockCard*>(dockChild))
            dockChild = card->pluginWidget();
        auto* qmlWidget = appQuickWidget(dockChild);
        if (!qmlWidget) continue;
        const bool isActive = workspaceVisible
                              && !dock->visibleRegion().isEmpty();
        qmlWidget->rootContext()->setContextProperty(
            "isActiveTab", isActive);
        // A view's `Host.active` and the in-front rule (QML surface design §3.1): its surface follows
        // this property (InProcessQmlSurface::kActiveProperty, the Wayland surface's too).
        qmlWidget->setProperty("logosViewActive", isActive);
    }
}

// ---------------------------------------------------------------------------
// Event filter — the crosses under the mouse + wheel-scroll between tabs.
// Ported from MdiView's eventFilter, minus the "+" add-button branch.
// ---------------------------------------------------------------------------

bool WorkspaceArea::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == this && event->type() == QEvent::ChildAdded) {
        QTimer::singleShot(0, this, [this]() { styleAllTabBars(); });
    }

    if (auto* tabBar = qobject_cast<QTabBar*>(watched)) {
        switch (event->type()) {
        case QEvent::LayoutRequest: {
            installTabBarCloseButtons(tabBar);
            syncWelcomeVisibility();
            break;
        }
        case QEvent::Resize:
        case QEvent::Move: {
            if (tabBar->x() != kTabBarInsetPx)
                insetTabBarGeometry(tabBar, kTabBarInsetPx);
            break;
        }
        case QEvent::MouseMove: {
            showCrosses(tabBar, static_cast<QMouseEvent*>(event)->position().toPoint());
            break;
        }
        case QEvent::Leave: {
            showCrosses(tabBar, std::nullopt);
            break;
        }
        case QEvent::Wheel: {
            if (tabBar->count() <= 1) break;
            auto* wheelEvent = static_cast<QWheelEvent*>(event);
            int delta = 0;
            if (!wheelEvent->pixelDelta().isNull())
                delta = wheelEvent->pixelDelta().x();
            else if (!wheelEvent->angleDelta().isNull())
                delta = wheelEvent->angleDelta().x() / 2;
            if (delta != 0) {
                const int next = qBound(0,
                    tabBar->currentIndex() + (delta > 0 ? -1 : 1),
                    tabBar->count() - 1);
                if (next != tabBar->currentIndex()) {
                    tabBar->setCurrentIndex(next);
                    updateQmlPluginActiveStates();
                    return true;
                }
            }
            break;
        }
        default:
            break;
        }
    }

    if (event->type() == QEvent::Close) {
        if (auto* dock = qobject_cast<QDockWidget*>(watched)) {
            const QString moduleName = m_docks.key(dock);
            if (!moduleName.isEmpty()) {
                emit pluginClosed(moduleName);
                event->ignore();
                return true;
            }
        }
    }

    // Plugin widget's windowIcon was refreshed
    if (event->type() == QEvent::WindowIconChange) {
        if (auto* widget = qobject_cast<QWidget*>(watched)) {
            for (auto it = m_docks.cbegin(); it != m_docks.cend(); ++it) {
                QWidget* dw = it.value()->widget();
                if (auto* card = dynamic_cast<DockCard*>(dw))
                    dw = card->pluginWidget();
                if (dw != widget) continue;

                const QIcon icon = appTabIcon(widget);
                it.value()->setWindowIcon(icon);
                for (QTabBar* tabBar : findChildren<QTabBar*>()) {
                    for (int i = 0; i < tabBar->count(); ++i) {
                        if (isTabOf(it.value(), tabBar, i)) tabBar->setTabIcon(i, icon);
                    }
                }
                break;
            }
        }
    }

    return QMainWindow::eventFilter(watched, event);
}

void WorkspaceArea::hideEvent(QHideEvent* event)
{
    QMainWindow::hideEvent(event);
    updateQmlPluginActiveStates();
    clearWelcomeSearch();
}

void WorkspaceArea::clearWelcomeSearch()
{
    if (!m_welcomeWidget) return;
    QObject* root = m_welcomeWidget->rootObject();
    if (!root) return;

    if (!QMetaObject::invokeMethod(root, "clearSearch")) {
        qCritical() << "WelcomePage has no clearSearch() — the welcome search "
                       "will persist after the page is hidden.";
    }
}

void WorkspaceArea::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    updateQmlPluginActiveStates();
    QTimer::singleShot(0, this, [this]() {
        styleAllTabBars();
        // An app that went while this was hidden: its tab stays the current one until now, and then the next one is in front without a
        // word from Qt. Only a change is said: the app that was asked for last may still be starting, and the sidebar marks that one.
        if (const auto app = appInFront(); app && *app != m_activeApp) setActiveApp(*app);
    });
}
