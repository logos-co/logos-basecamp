#include "LegacyFrame.h"
#include "DefaultApps.h"
#include "FrameClient.h"
#include "ShellDevQml.h"
#include "ShellPicture.h"
#include "ShellSections.h"
#include "ShellViews.h"
#include "ThemeColours.h"
#include "ViewPlacement.h"
#include "WorkspaceArea.h"

#include <QDebug>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QQmlContext>
#include <QQuickWidget>
#include <QScopedValueRollback>
#include <QStackedWidget>
#include <QAbstractItemModel>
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
    : ShellFrame(parts)
{
    auto* mainLayout = new QHBoxLayout(this);
    mainLayout->setSpacing(0);
    // Even margin around the sidebar so it doesn't touch the title bar.
    mainLayout->setContentsMargins(8, 8, 4, 8);

    // === SIDEBAR (QML) ===
    m_sidebarWidget = new QQuickWidget(this);
    m_sidebarWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    m_sidebarWidget->rootContext()->setContextProperty("frame", api()->service());
    m_sidebarWidget->rootContext()->setContextProperty("backend", backend());
    ShellDevQml::load(m_sidebarWidget,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Legacy/Basecamp/Legacy/SidebarPanel.qml")),
        [this](QObject* root) { wireSidebar(root); });
    m_sidebarWidget->setMinimumWidth(80);
    m_sidebarWidget->setMaximumWidth(80);
    // set clear color to sidebar so that rounded corners don't show white
    ThemeColours::clearToBackground(m_sidebarWidget);
    ViewPlacement::follow(m_sidebarWidget);
    if (ShellPicture* picture = ShellPicture::current()) picture->show(m_sidebarWidget);
    // Its tooltips go when the mouse leaves it.
    m_sidebarWidget->installEventFilter(this);
    // Pressing it leaves the keyboard where it was; Tab still reaches it.
    m_sidebarWidget->setFocusPolicy(Qt::TabFocus);

    // === CONTENT AREA ===
    QWidget* contentArea = new QWidget(this);
    QVBoxLayout* contentLayout = new QVBoxLayout(contentArea);
    contentLayout->setSpacing(0);
    // Top 1 + the main layout's 8 keeps the content where it was (9).
    contentLayout->setContentsMargins(4, 1, 4, 0);
    m_contentStack = new QStackedWidget(contentArea);
    m_contentStack->setObjectName(QStringLiteral("contentStack"));  // UI tests
    m_contentStack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    m_workspaceArea = new WorkspaceArea(backend(), m_contentStack);
    m_contentStack->addWidget(m_workspaceArea);
    QWidget* settings = views().settings();
    m_contentStack->addWidget(settings ? settings : new QWidget(m_contentStack));

    // From index 2: a page per section app, a centered "Loading…" label
    // until its view arrives.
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

    // Basecamp's frame, shown: what it holds now, then each change.
    FrameClient* frame = api();
    if (const int rows = frame->count(); rows > 0) {
        placeApps(0, rows - 1);
        showStoppedApps(0, rows - 1);
    }
    showSection();
    showFront();
    QAbstractItemModel* apps = frame->apps();
    connect(apps, &QAbstractItemModel::rowsInserted, this,
            [this](const QModelIndex&, int first, int last) { placeApps(first, last); });
    connect(apps, &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this](const QModelIndex&, int first, int last) { takeOutApps(first, last); });
    connect(apps, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex& from, const QModelIndex& to) {
                showStoppedApps(from.row(), to.row());
            });
    connect(frame, &FrameClient::frontChanged, this, &LegacyFrame::showFront);
    connect(frame, &FrameClient::sectionChanged, this, &LegacyFrame::showSection);

    connect(m_workspaceArea, &WorkspaceArea::pluginClosed, frame, &FrameClient::close);
    // A tab click raises a dock without touching the stack.
    connect(m_workspaceArea, &WorkspaceArea::activeAppChanged, this, [this](const QString& name) {
        const QScopedValueRollback<bool> reporting(m_reportingFront, true);
        api()->bringToFront(name);
        emit viewInFrontChanged();
    });
    connect(m_contentStack, &QStackedWidget::currentChanged, this, &ShellFrame::viewInFrontChanged);
}

// Connects to SidebarPanel's signals; runs again after each shell hot reload.
void LegacyFrame::wireSidebar(QObject* sidebarRoot)
{
    // After the click that asked: an app's view may come or go.
    connect(sidebarRoot, SIGNAL(launchUIModule(QString)), api(), SLOT(open(QString)),
            Qt::QueuedConnection);
    connect(sidebarRoot, SIGNAL(sectionRequested(QString)),
            this, SLOT(onSidebarSectionRequested(QString)));
    connect(sidebarRoot, SIGNAL(tooltipRequested(QString, qreal)),
            this, SLOT(onSidebarTooltipRequested(QString, qreal)));
}

void LegacyFrame::onSidebarSectionRequested(const QString& section)
{
    api()->go(ShellSection::fromName(section));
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

LegacyFrame::SectionPage* LegacyFrame::pageForSection(int section)
{
    for (SectionPage& page : m_sectionPages) {
        if (page.section == section) return &page;
    }
    return nullptr;
}

LegacyFrame::SectionPage* LegacyFrame::pageHolding(const QString& app)
{
    for (SectionPage& page : m_sectionPages) {
        if (page.app == app && page.widget) return &page;
    }
    return nullptr;
}

// An app in a section is not a dock: it becomes its section's page, in the
// placeholder's place. Any other is docked in the workspace.
void LegacyFrame::placeApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QWidget* view = views().view(app.name);
        if (!view) continue;
        SectionPage* page = pageForSection(app.section);
        if (page && page->app == app.name && !page->widget) {
            placeInPage(*page, view);
            continue;
        }
        m_workspaceArea->addPluginDock(view, app.name, app.title);
        qDebug() << "LegacyFrame: Added plugin dock to WorkspaceArea:"
                 << app.title << "(module:" << app.name << ")";
    }
}

void LegacyFrame::placeInPage(SectionPage& page, QWidget* view)
{
    page.widget = view;
    QWidget* placeholder = m_contentStack->widget(page.stackIndex);
    const bool showing = placeholder && m_contentStack->currentWidget() == placeholder;
    view->setParent(m_contentStack);
    m_contentStack->insertWidget(page.stackIndex, view);
    if (showing) m_contentStack->setCurrentWidget(view);
    if (placeholder) {
        m_contentStack->removeWidget(placeholder);
        placeholder->deleteLater();
    }
    m_workspaceArea->followAppView(view);
    // A new pane's QML just materialised: its shortcuts.
    emit viewInFrontChanged();
}

// The view goes once the row has (the host deletes it): out of the dock, or
// the page back to its placeholder.
void LegacyFrame::takeOutApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const QString name = api()->at(row).name;
        if (SectionPage* page = pageHolding(name))
            takeOutOfPage(*page);
        else
            m_workspaceArea->removePluginDock(name);
    }
}

void LegacyFrame::takeOutOfPage(SectionPage& page)
{
    QWidget* widget = page.widget;
    // Removing the page on screen lets the stack show whichever is next;
    // keep the section's page on screen across a reload (Reopen).
    QWidget* current = m_contentStack->currentWidget();
    const bool showing = current == widget
        || (page.stoppedPanel && current == page.stoppedPanel);
    // The core deletes the panel, with the app.
    if (page.stoppedPanel) {
        m_contentStack->removeWidget(page.stoppedPanel);
        page.stoppedPanel = nullptr;
    }
    // Not left in the stack, as the host deletes it once this returns; and a
    // page taken out without one put back shifts every page after it, so a
    // section switch shows the wrong one or indexes past the end.
    m_contentStack->removeWidget(widget);
    QWidget* placeholder = makeSectionPlaceholder(page.section, m_contentStack);
    m_contentStack->insertWidget(page.stackIndex, placeholder);
    if (showing) m_contentStack->setCurrentWidget(placeholder);
    page.widget = nullptr;
}

// A stopped app's panel, in its view's place.
void LegacyFrame::showStoppedApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QWidget* panel = app.stopped ? views().stoppedPanel(app.name) : nullptr;
        if (!panel) continue;
        SectionPage* page = pageHolding(app.name);
        if (!page) {
            m_workspaceArea->showStoppedPanel(app.name, panel);
            continue;
        }
        const int index = m_contentStack->indexOf(page->widget);
        if (index < 0 || page->stoppedPanel) continue;
        const bool showing = m_contentStack->currentWidget() == page->widget;
        panel->setParent(m_contentStack);
        m_contentStack->insertWidget(index, panel);
        m_contentStack->removeWidget(page->widget);
        if (showing) m_contentStack->setCurrentWidget(panel);
        page->stoppedPanel = panel;
    }
}

// The app in front is a dock: raised. Its page, if it has one, is the
// section's to show. Not one the frame just said is in front: it shows it
// already.
void LegacyFrame::showFront()
{
    if (m_reportingFront) return;
    const QString name = api()->front();
    if (!name.isEmpty() && !pageHolding(name)) m_workspaceArea->activatePluginDock(name);
}

void LegacyFrame::showSection()
{
    const int section = api()->section();
    int index = kWorkspacePage;
    if (section == ShellSection::Settings) {
        index = kSettingsPage;
    } else if (const SectionPage* page = pageForSection(section)) {
        index = page->stackIndex;
    }
    m_contentStack->setCurrentIndex(index);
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
    return QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Legacy/Basecamp/Legacy/DockedLayoutHelp.qml"));
}
