#include "BasecampiumFrame.h"

#include "FrameClient.h"
#include "ShellDevQml.h"
#include "ShellPicture.h"
#include "ShellSections.h"
#include "ShellViews.h"
#include "ThemeColours.h"

#include <QAbstractItemModel>
#include <QDebug>
#include <QLabel>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QtMath>

namespace {
constexpr int kWorkspacePage = 0;
constexpr int kSettingsPage = 1;
}

BasecampiumFrame::BasecampiumFrame(const ShellFrameParts& parts)
    : ShellFrame(parts)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // As tall as its tabs at the density in use.
    m_tabs = makeView(QStringLiteral("basecampium.tabsView"), QStringLiteral("TabStrip.qml"),
                      [this](QQuickWidget* view, QQuickItem* strip) {
        const auto fit = [view, strip]() { view->setFixedHeight(qCeil(strip->implicitHeight())); };
        fit();
        connect(strip, &QQuickItem::implicitHeightChanged, view, fit);
        connect(strip, SIGNAL(newTabClicked()), this, SLOT(showNewTab()));
        // Reloaded: the new strip has no mark yet.
        if (m_tabs) markShown();
    });

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("basecampium.pages"));
    m_workspace = new QStackedWidget(m_pages);
    m_workspace->setObjectName(QStringLiteral("basecampium.workspace"));
    m_newTab = makeView(QStringLiteral("basecampium.newTabView"), QStringLiteral("NewTab.qml"));
    m_workspace->addWidget(m_newTab);
    m_pages->insertWidget(kWorkspacePage, m_workspace);
    QWidget* settings = views().settings();
    m_pages->insertWidget(kSettingsPage, settings ? settings : new QWidget(m_pages));
    auto* waiting = new QLabel(tr("Loading…"), m_pages);
    waiting->setObjectName(QStringLiteral("basecampium.waiting"));
    waiting->setAlignment(Qt::AlignCenter);
    ThemeColours::bind(waiting, [waiting] {
        waiting->setStyleSheet(QStringLiteral("color: %1; font-size: %2px;")
            .arg(ThemeColours::css("textSecondary"))
            .arg(ThemeColours::metric("typography.primaryText")));
    });
    m_waiting = waiting;
    m_pages->addWidget(m_waiting);

    layout->addWidget(m_tabs);
    layout->addWidget(m_pages, 1);

    // What Basecamp's frame holds now, then each change.
    FrameClient* frame = api();
    if (const int rows = frame->count(); rows > 0) {
        placeApps(0, rows - 1);
        showStopped(0, rows - 1);
    }
    showSection();
    showFront();
    QAbstractItemModel* apps = frame->apps();
    connect(apps, &QAbstractItemModel::rowsInserted, this,
            [this](const QModelIndex&, int first, int last) { placeApps(first, last); });
    // Before the row goes, while its view is still the host's to delete.
    connect(apps, &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this](const QModelIndex&, int first, int last) { takeOutApps(first, last); });
    connect(apps, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex& from, const QModelIndex& to) { showStopped(from.row(), to.row()); });
    connect(frame, &FrameClient::frontChanged, this, &BasecampiumFrame::showFront);
    connect(frame, &FrameClient::sectionChanged, this, &BasecampiumFrame::showSection);
    connect(m_pages, &QStackedWidget::currentChanged, this, &ShellFrame::viewInFrontChanged);
    connect(m_workspace, &QStackedWidget::currentChanged, this, &ShellFrame::viewInFrontChanged);
}

QQuickWidget* BasecampiumFrame::makeView(const QString& objectName, const QString& file, const Wire& wire)
{
    auto* view = new QQuickWidget(this);
    view->setObjectName(objectName);
    view->setResizeMode(QQuickWidget::SizeRootObjectToView);
    view->rootContext()->setContextProperty(QStringLiteral("frame"), api()->service());
    // For Home's service (`backend.home`) and the UI suites.
    view->rootContext()->setContextProperty("backend", backend());
    ThemeColours::clearToBackground(view);
    if (ShellPicture* picture = ShellPicture::current()) picture->show(view);
    ShellDevQml::load(view,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Basecampium/Basecamp/Basecampium/") + file),
        [this, view, wire](QObject* root) {
            follow(view);
            auto* item = qobject_cast<QQuickItem*>(root);
            if (item && wire) wire(view, item);
        });
    if (view->status() == QQuickWidget::Error)
        qWarning() << "Basecampium:" << file << "failed to load:" << view->errors();
    return view;
}

QQuickWidget* BasecampiumFrame::viewInFront() const
{
    QWidget* page = m_pages->currentWidget();
    return quickViewOf(page == m_workspace ? m_workspace->currentWidget() : page);
}

QWidget* BasecampiumFrame::contentArea() const
{
    return m_pages;
}

QStackedWidget* BasecampiumFrame::stackFor(int section) const
{
    return section == ShellSection::Workspace ? m_workspace : m_pages;
}

QWidget* BasecampiumFrame::shownFor(const QString& name) const
{
    QWidget* panel = views().stoppedPanel(name);
    if (panel && (m_workspace->indexOf(panel) >= 0 || m_pages->indexOf(panel) >= 0)) return panel;
    return views().view(name);
}

// Each app's view goes on its stack; the host gave it to the core.
void BasecampiumFrame::placeApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QWidget* view = views().view(app.name);
        if (!view) continue;
        stackFor(app.section)->addWidget(view);
        follow(view);
        if (app.section != ShellSection::Workspace) m_sectionApps.insert(app.section, app.name);
    }
    showSection();
}

// Out of its stack, its stopped panel too, before the host deletes them.
void BasecampiumFrame::takeOutApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QStackedWidget* stack = stackFor(app.section);
        for (QWidget* widget : {views().view(app.name), views().stoppedPanel(app.name)}) {
            if (!widget) continue;
            // What showed goes: the New tab, or the section's waiting page,
            // until the app is here. First, or the stack shows the next
            // widget, another app maybe.
            if (stack->currentWidget() == widget)
                stack->setCurrentWidget(stack == m_workspace ? static_cast<QWidget*>(m_newTab) : m_waiting);
            stack->removeWidget(widget);
        }
        if (m_sectionApps.value(app.section) == app.name) m_sectionApps.remove(app.section);
    }
    showSection();
    showFront();
}

// A stopped app's panel, in its view's place.
void BasecampiumFrame::showStopped(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QWidget* panel = app.stopped ? views().stoppedPanel(app.name) : nullptr;
        QWidget* view = views().view(app.name);
        QStackedWidget* stack = stackFor(app.section);
        if (!panel || !view || stack->indexOf(panel) >= 0 || stack->indexOf(view) < 0) continue;
        stack->insertWidget(stack->indexOf(view), panel);
        // The panel first, or the stack shows the next widget a moment.
        if (stack->currentWidget() == view) stack->setCurrentWidget(panel);
        stack->removeWidget(view);
    }
}

void BasecampiumFrame::showFront()
{
    const QString front = api()->front();
    QWidget* shown = front.isEmpty() ? m_newTab : shownFor(front);
    // One on its way has no view yet: what shows stays until it comes.
    if (shown && m_workspace->indexOf(shown) >= 0) m_workspace->setCurrentWidget(shown);
    markShown();
}

// Whatever Basecamp answers: an app on its way keeps the front, and shows
// once it comes. The workspace's page changes before the section does, or the
// app behind Settings shows a moment.
void BasecampiumFrame::showNewTab()
{
    api()->bringToFront(QString());
    m_workspace->setCurrentWidget(m_newTab);
    api()->go(ShellSection::Workspace);
    markShown();
}

void BasecampiumFrame::showSection()
{
    const int section = api()->section();
    if (section == ShellSection::Workspace) {
        m_pages->setCurrentIndex(kWorkspacePage);
    } else if (section == ShellSection::Settings) {
        m_pages->setCurrentIndex(kSettingsPage);
    } else {
        const QString app = m_sectionApps.value(section);
        QWidget* page = app.isEmpty() ? nullptr : shownFor(app);
        m_pages->setCurrentWidget(page && m_pages->indexOf(page) >= 0 ? page : m_waiting);
    }
    markShown();
}

// What the pages show, not what Basecamp has in front: an app on its way is
// in front before it has a tab.
void BasecampiumFrame::markShown()
{
    QWidget* page = m_pages->currentWidget();
    if (page == m_workspace) page = m_workspace->currentWidget();
    QString key;
    if (page != m_newTab) {
        key = QStringLiteral("section:") + ShellSection::nameOf(api()->section());
        for (int row = 0; row < api()->count(); ++row) {
            const QString name = api()->at(row).name;
            if (shownFor(name) == page) key = name;
        }
    }
    if (QObject* strip = m_tabs->rootObject()) strip->setProperty("shown", key);
}
