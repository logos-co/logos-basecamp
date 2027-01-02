#pragma once

#include <QMainWindow>
#include <QMap>
#include <QPointer>
#include <QPoint>
#include <QStringList>

#include <optional>

class QDockWidget;
class QTabBar;
class QHideEvent;
class QShowEvent;
class QQuickWidget;

// WorkspaceArea — Uses Qt's native tabifyDockWidget so dragging tabs
// to detach + dropping docks onto tab strips both work for free;
// reuses MdiView's tab styling to keep the look identical.
class WorkspaceArea : public QMainWindow
{
    Q_OBJECT

    // Read-only test hooks, read via inspector evaluate on objectName "workspace".
    Q_PROPERTY(int dockCount READ dockCount NOTIFY dockLayoutChanged)
    Q_PROPERTY(QStringList dockOrder READ dockOrder NOTIFY dockLayoutChanged)
    Q_PROPERTY(QString layoutMode READ layoutMode NOTIFY dockLayoutChanged)

public:
    explicit WorkspaceArea(QObject* backend = nullptr, QWidget* parent = nullptr);
    ~WorkspaceArea() override;

    int dockCount() const { return m_dockOrder.size(); }
    QStringList dockOrder() const { return m_dockOrder; }
    QString layoutMode() const {
        return m_sideBySide ? QStringLiteral("sideBySide")
                            : QStringLiteral("tabbed");
    }
    Q_INVOKABLE void closeDock(const QString& moduleName);
    void closeAppInFront();   // as the cross on its tab does

    // False when the app was there, under its stopped panel: the panel goes, and nobody is taken to the app. `behind`: what is in front stays.
    bool addPluginDock(QWidget* pluginWidget,
                       const QString& moduleName,
                       const QString& displayLabel = {},
                       bool behind = false);
    void removePluginDock(const QString& moduleName);
    void activatePluginDock(const QString& moduleName);
    void removePluginDock(QWidget* pluginWidget);
    void activatePluginDock(QWidget* pluginWidget);
    bool showStoppedPanel(QWidget* pluginWidget, QWidget* panel);
    void followAppViewWidth(QWidget* appView);

    QDockWidget* dockFor(const QString& moduleName) const { return m_docks.value(moduleName); }
    QString nameForWidget(QWidget* w) const;
    QQuickWidget* welcomePageWidget() const { return m_welcomeWidget; }
    // What F6 goes to here (WindowParts): the app in front or the Welcome page, then the tabs; side by side each app.
    QList<QWidget*> parts() const;
    // Front-most plugin dock's QQuickWidget, or nullptr if none is up.
    // Used by ShortcutBridge to reach dock plugin QML shortcuts.
    QQuickWidget* activeDockWidget() const;

signals:
    void pluginClosed(const QString& moduleName);
    void dockLayoutChanged();
    // WelcomePage's two navigation blocks.
    void discoverApplicationsClicked();
    void managePackagesClicked();
    void reopenAppRequested(const QString& moduleName);   
    void appActivated(const QString& moduleName, const QString& repositoryUrl);
    void packageActivated(const QString& moduleName);
    void packageInstallRequested(const QString& moduleName);
    void showAllResultsRequested(const QString& typeValue, const QString& query);
    // Emitted when the front-most dock changes (tab click, close, activate;
    // side by side also a click into another app), and when the layout does.
    // Empty string when no real dock is current (welcome page).
    void activeAppChanged(const QString& moduleName);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void showEvent(QShowEvent* event) override;

private slots:
    void followQuickWidgetWidth(QQuickWidget* view);
    void appViewReplaced(QQuickWidget* view);

private:
    void wireWelcomePage(QObject* root);
    void customizeTabBarStyle(QTabBar* tabBar);
    void installTabBarCloseButtons(QTabBar* tabBar);
    static void showCrosses(QTabBar* tabBar, std::optional<QPoint> mouse);
    void insetTabBarGeometry(QTabBar* tabBar, int insetPx);
    void styleAllTabBars();
    void hideSpacerTab(QTabBar* tabBar);
    void updateQmlPluginActiveStates();
    void syncWelcomeVisibility();
    std::optional<QString> appInFrontOf(const QTabBar* tabBar) const;
    std::optional<QString> appInFront() const;
    void tellAppInFront();
    void setActiveApp(QString name);
    void clearWelcomeSearch();
    static bool isTabOf(const QDockWidget* dock, const QTabBar* tabBar, int index);
    QString appOfTab(const QTabBar* tabBar, int index) const;

    void placeDockInGrid(QDockWidget* dock, int gridIndex);

    // Ctrl+Shift+L toggles between tabbed and side-by-side (experimental).
    void toggleLayoutModeForTesting();
    void applyLayoutMode(bool sideBySide);

    static constexpr int kColsPerRow = 3;

    QMap<QString, QDockWidget*> m_docks;
    QStringList                 m_dockOrder;
    QDockWidget*                m_firstDock = nullptr;
    QDockWidget*                m_welcomeDock = nullptr;
    QDockWidget*                m_tabBarSpacer = nullptr;
    bool                        m_sideBySide = false;
    QString                     m_activeApp;   // what activeAppChanged said last
    QQuickWidget*               m_welcomeWidget = nullptr;
};
