#include "LegacyFrame.h"
#include "DefaultApps.h"
#include "IShellHost.h"
#include "ShellDevQml.h"
#include "ShellPicture.h"
#include "ShellSections.h"
#include "ThemeColours.h"
#include "ViewPlacement.h"
#include "WorkspaceArea.h"

#include <QDebug>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QQmlContext>
#include <QQuickWidget>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {
constexpr int kWorkspacePage = 0;  // WorkspaceArea (QDockWidget-based)
constexpr int kSettingsPage  = 1;  // the core's Settings view
// Then a page per section app (DefaultApps.h), from 2: the Package Manager's,
// then App Manager's.

// The sidebar tooltips' left edge, in the sidebar: 68 px from the window's
// edge with the 8 px margin, where it always was.
constexpr qreal kTooltipX = 60;

// A section app's page before its view arrives -- and again after it goes
// away. Built in two places, so it lives here: the stack keeps every page at
// all times, because every section switch indexes into it.
QWidget* makeSectionPlaceholder(int section, QWidget* parent)
{
    QWidget* ph = new QWidget(parent);
    ph->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    QVBoxLayout* phLayout = new QVBoxLayout(ph);
    phLayout->setAlignment(Qt::AlignCenter);
    QLabel* loadingLabel = new QLabel(section == ShellSection::AppManager
                                          ? QStringLiteral("Loading App Manager…")
                                          : QStringLiteral("Loading Package Manager…"),
                                      ph);
    loadingLabel->setAlignment(Qt::AlignCenter);
    ThemeColours::bind(loadingLabel, [loadingLabel] {
        loadingLabel->setStyleSheet(QStringLiteral("color: %1; font-size: %2px;")
            .arg(ThemeColours::css("textSecondary"))
            .arg(ThemeColours::metric("typography.primaryText")));
    });
    phLayout->addWidget(loadingLabel);
    return ph;
}

} // namespace

LegacyFrame::LegacyFrame(const ShellFrameParts& parts)
    : ShellFrame(parts.parent)
    , m_host(parts.host)
{
    auto* mainLayout = new QHBoxLayout(this);
    mainLayout->setSpacing(0);
    // Even margin around the sidebar so it doesn't touch the title bar.
    mainLayout->setContentsMargins(8, 8, 4, 8);

    // === SIDEBAR (QML) ===
    m_sidebarWidget = new QQuickWidget(this);
    m_sidebarWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    m_sidebarWidget->rootContext()->setContextProperty("backend", m_host->backendObject());
    ShellDevQml::load(m_sidebarWidget,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Sidebar/Basecamp/Sidebar/SidebarPanel.qml")),
        [this](QObject* root) { wireSidebar(root); });
    m_sidebarWidget->setMinimumWidth(80);
    m_sidebarWidget->setMaximumWidth(80);
    // set clear color to sidebar so that rounded corners don't show white
    ThemeColours::clearToBackground(m_sidebarWidget);
    ViewPlacement::follow(m_sidebarWidget);
    if (ShellPicture* picture = ShellPicture::current()) picture->show(m_sidebarWidget);
    // Its tooltips go when the mouse leaves it.
    m_sidebarWidget->installEventFilter(this);

    // === CONTENT AREA ===
    QWidget* contentArea = new QWidget(this);
    QVBoxLayout* contentLayout = new QVBoxLayout(contentArea);
    contentLayout->setSpacing(0);
    // Top 1 + the main layout's 8 keeps the content where it was (9).
    contentLayout->setContentsMargins(4, 1, 4, 0);
    m_contentStack = new QStackedWidget(contentArea);
    m_contentStack->setObjectName(QStringLiteral("contentStack"));  // UI tests
    m_contentStack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    m_workspaceArea = new WorkspaceArea(m_host->backendObject(), m_contentStack);
    m_contentStack->addWidget(m_workspaceArea);
    m_contentStack->addWidget(parts.settingsView ? parts.settingsView : new QWidget(m_contentStack));

    // From index 2: a page per section app, a centered "Loading…" label
    // until its view arrives (showApp).
    for (const int section : {int(ShellSection::PackageManager), int(ShellSection::AppManager)}) {
        const auto* app = logos::defaultapps::appInSection(section);
        if (!app) continue;
        m_sectionPages.append({section, m_contentStack->count(), app->app, {}, {}});
        m_contentStack->addWidget(makeSectionPlaceholder(section, m_contentStack));
    }
    contentLayout->addWidget(m_contentStack, 1);

    mainLayout->addWidget(m_sidebarWidget);
    mainLayout->addWidget(contentArea, 1);

    m_contentStack->setCurrentIndex(kWorkspacePage);

    connect(m_workspaceArea, &WorkspaceArea::pluginClosed, this, &ShellFrame::closeRequested);
    // A tab click raises a dock without touching the stack.
    connect(m_workspaceArea, &WorkspaceArea::activeAppChanged, this, [this](const QString& name) {
        emit appInFront(name);
        emit viewInFrontChanged();
    });
    connect(m_contentStack, &QStackedWidget::currentChanged, this, &ShellFrame::viewInFrontChanged);
}

// Connects to SidebarPanel's signals; runs again after each shell hot reload.
void LegacyFrame::wireSidebar(QObject* sidebarRoot)
{
    connect(sidebarRoot, SIGNAL(launchUIModule(QString)),
            m_host->backendObject(), SLOT(onAppLauncherClicked(QString)),
            Qt::QueuedConnection);
    connect(sidebarRoot, SIGNAL(updateLauncherIndex(int)),
            m_host->backendObject(), SLOT(setCurrentActiveSectionIndex(int)));
    connect(sidebarRoot, SIGNAL(tooltipRequested(QString, qreal)),
            this, SLOT(onSidebarTooltipRequested(QString, qreal)));
}

void LegacyFrame::onSidebarTooltipRequested(const QString& text, qreal y)
{
    emit tooltipRequested(text, m_sidebarWidget->mapTo(this, QPointF(kTooltipX, y)));
}

bool LegacyFrame::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_sidebarWidget && event->type() == QEvent::Leave)
        emit tooltipRequested(QString(), QPointF());
    return ShellFrame::eventFilter(watched, event);
}

bool LegacyFrame::offersSection(int section) const
{
    return ShellSection::offered(m_host->backendObject(), section);
}

LegacyFrame::SectionPage* LegacyFrame::pageForApp(const QString& app)
{
    for (SectionPage& page : m_sectionPages) {
        if (page.app == app) return &page;
    }
    return nullptr;
}

const LegacyFrame::SectionPage* LegacyFrame::pageForApp(const QString& app) const
{
    return const_cast<LegacyFrame*>(this)->pageForApp(app);
}

void LegacyFrame::show(int stackIndex, int section)
{
    m_contentStack->setCurrentIndex(stackIndex);
    m_host->setCurrentSectionIndex(section);
}

void LegacyFrame::showApp(const QString& name, QWidget* view)
{
    // A section app is not a dock: it becomes its section's page of the
    // stack, replacing the placeholder that sits there at startup. Only where
    // that section exists — a host without it (standalone mode) docks it like
    // any other app.
    SectionPage* page = pageForApp(name);
    if (page && !page->widget && offersSection(page->section)) {
        page->widget = view;
        QWidget* placeholder = m_contentStack->widget(page->stackIndex);
        const bool showing = placeholder && m_contentStack->currentWidget() == placeholder;
        view->setParent(m_contentStack);
        m_contentStack->insertWidget(page->stackIndex, view);
        if (showing) m_contentStack->setCurrentWidget(view);
        if (placeholder) {
            m_contentStack->removeWidget(placeholder);
            placeholder->deleteLater();
        }
        m_workspaceArea->followAppView(view);
        // A new pane's QML just materialised: its shortcuts.
        emit viewInFrontChanged();
        // Standalone mode opening it as the app under development: show it.
        if (QObject* backend = m_host->backendObject();
            backend && backend->property("currentVisibleApp").toString() == name)
            m_host->setCurrentSectionIndex(page->section);
        return;
    }

    const QString resolved = m_host->displayNameFor(name);
    const QString label = resolved.isEmpty() ? name : resolved;
    m_workspaceArea->addPluginDock(view, name, label);
    qDebug() << "LegacyFrame: Added plugin dock to WorkspaceArea:"
             << label << "(module:" << name << ")";
    // A new app comes to the front, in the workspace.
    show(kWorkspacePage, ShellSection::Workspace);
}

void LegacyFrame::focusApp(const QString& name)
{
    // A section's page, its app's view or the placeholder while it loads.
    if (const SectionPage* page = pageForApp(name); page && offersSection(page->section)) {
        show(page->stackIndex, page->section);
        return;
    }
    // The workspace first, or the tab becomes current behind whatever the
    // user is actually looking at.
    show(kWorkspacePage, ShellSection::Workspace);
    m_workspaceArea->activatePluginDock(name);
}

void LegacyFrame::removeApp(const QString& name)
{
    SectionPage* page = pageForApp(name);
    if (!page || !page->widget) {
        m_workspaceArea->removePluginDock(name);
        return;
    }
    QWidget* widget = page->widget;
    // Removing the page on screen lets the stack show whichever is next;
    // keep the section's page on screen across a reload (Reopen).
    QWidget* current = m_contentStack->currentWidget();
    const bool showing = current == widget
        || (page->stoppedPanel && current == page->stoppedPanel);
    if (page->stoppedPanel) {
        m_contentStack->removeWidget(page->stoppedPanel);
        page->stoppedPanel->deleteLater();
        page->stoppedPanel = nullptr;
    }
    // Not left in the stack, as the host deletes it once this returns; and a
    // page taken out without one put back shifts every page after it, so a
    // section switch shows the wrong one or indexes past the end.
    m_contentStack->removeWidget(widget);
    QWidget* placeholder = makeSectionPlaceholder(page->section, m_contentStack);
    m_contentStack->insertWidget(page->stackIndex, placeholder);
    if (showing) m_contentStack->setCurrentWidget(placeholder);
    page->widget = nullptr;
}

bool LegacyFrame::showStopped(const QString& name, QWidget* panel)
{
    SectionPage* page = pageForApp(name);
    if (!page || !page->widget)
        return m_workspaceArea->showStoppedPanel(name, panel);

    const int index = m_contentStack->indexOf(page->widget);
    if (index < 0 || page->stoppedPanel) return false;
    const bool showing = m_contentStack->currentWidget() == page->widget;
    panel->setParent(m_contentStack);
    m_contentStack->insertWidget(index, panel);
    m_contentStack->removeWidget(page->widget);
    if (showing) m_contentStack->setCurrentWidget(panel);
    page->stoppedPanel = panel;
    return true;
}

// A section's page can't be closed, only reloaded. Where the host doesn't
// offer the section (standalone mode), its app is docked like any other.
bool LegacyFrame::keepsOpen(const QString& name) const
{
    const SectionPage* page = pageForApp(name);
    return page && offersSection(page->section);
}

void LegacyFrame::showWorkspace()
{
    show(kWorkspacePage, ShellSection::Workspace);
}

void LegacyFrame::showSettings()
{
    show(kSettingsPage, ShellSection::Settings);
}

QQuickWidget* LegacyFrame::viewInFront() const
{
    QWidget* current = m_contentStack->currentWidget();
    if (auto* view = qobject_cast<QQuickWidget*>(current)) return view;
    if (current != m_workspaceArea) return nullptr;
    if (QQuickWidget* dock = m_workspaceArea->activeDockWidget()) return dock;
    return m_workspaceArea->welcomePageWidget();
}

QWidget* LegacyFrame::contentArea() const
{
    return m_contentStack;
}

QUrl LegacyFrame::layoutHelp() const
{
    return QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/DockedLayoutHelp.qml"));
}
