#include "TestShellFrame.h"

#include "FrameClient.h"
#include "ShellDevQml.h"
#include "ShellPicture.h"
#include "ShellSections.h"
#include "ShellViews.h"
#include "ThemeColours.h"
#include "ViewPlacement.h"

#include <QAbstractItemModel>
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

TestShellFrame::TestShellFrame(const ShellFrameParts& parts)
    : ShellFrame(parts)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // The bar's QML binds to Basecamp's frame service itself, and is as tall
    // as its buttons at the density in use.
    m_bar = new QQuickWidget(this);
    m_bar->setObjectName(QStringLiteral("testShell.barView"));
    m_bar->setResizeMode(QQuickWidget::SizeRootObjectToView);
    m_bar->rootContext()->setContextProperty(QStringLiteral("frame"), api()->service());
    ThemeColours::clearToBackground(m_bar);
    ViewPlacement::follow(m_bar);
    if (ShellPicture* picture = ShellPicture::current()) picture->show(m_bar);
    ShellDevQml::load(m_bar,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/TestShell/Basecamp/TestShell/TestBar.qml")),
        [this](QObject* root) {
            auto* item = qobject_cast<QQuickItem*>(root);
            if (!item) return;
            const auto fit = [this, item]() { m_bar->setFixedHeight(qCeil(item->implicitHeight())); };
            fit();
            connect(item, &QQuickItem::implicitHeightChanged, m_bar, fit);
        });

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("testShell.pages"));
    m_workspace = new QStackedWidget(m_pages);
    m_workspace->setObjectName(QStringLiteral("testShell.workspace"));
    m_home = new QWidget(m_workspace);
    m_home->setObjectName(QStringLiteral("testShell.home"));
    m_workspace->addWidget(m_home);
    m_pages->insertWidget(kWorkspacePage, m_workspace);
    QWidget* settings = views().settings();
    m_pages->insertWidget(kSettingsPage, settings ? settings : new QWidget(m_pages));
    m_waiting = new QWidget(m_pages);
    m_waiting->setObjectName(QStringLiteral("testShell.waiting"));
    m_pages->addWidget(m_waiting);

    layout->addWidget(m_bar);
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
    connect(frame, &FrameClient::frontChanged, this, &TestShellFrame::showFront);
    connect(frame, &FrameClient::sectionChanged, this, &TestShellFrame::showSection);
    connect(m_pages, &QStackedWidget::currentChanged, this, &ShellFrame::viewInFrontChanged);
    connect(m_workspace, &QStackedWidget::currentChanged, this, &ShellFrame::viewInFrontChanged);
}

QQuickWidget* TestShellFrame::viewInFront() const
{
    QWidget* page = m_pages->currentWidget();
    return qobject_cast<QQuickWidget*>(page == m_workspace ? m_workspace->currentWidget() : page);
}

QWidget* TestShellFrame::contentArea() const
{
    return m_pages;
}

QStackedWidget* TestShellFrame::stackFor(int section) const
{
    return section == ShellSection::Workspace ? m_workspace : m_pages;
}

QWidget* TestShellFrame::shownFor(const QString& name) const
{
    QWidget* panel = views().stoppedPanel(name);
    if (panel && (m_workspace->indexOf(panel) >= 0 || m_pages->indexOf(panel) >= 0)) return panel;
    return views().view(name);
}

// Each app's view goes on its stack; the host gave it to the core.
void TestShellFrame::placeApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QWidget* view = views().view(app.name);
        if (!view) continue;
        stackFor(app.section)->addWidget(view);
        if (app.section != ShellSection::Workspace) m_sectionApps.insert(app.section, app.name);
    }
    showSection();
}

// Out of its stack, its stopped panel too, before the host deletes them.
void TestShellFrame::takeOutApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = api()->at(row);
        QStackedWidget* stack = stackFor(app.section);
        for (QWidget* widget : {views().view(app.name), views().stoppedPanel(app.name)}) {
            if (!widget) continue;
            // What showed goes: the home, or the section's waiting page, until
            // the app is here. First, or the stack shows the next widget,
            // another app maybe.
            if (stack->currentWidget() == widget)
                stack->setCurrentWidget(stack == m_workspace ? m_home : m_waiting);
            stack->removeWidget(widget);
        }
        if (m_sectionApps.value(app.section) == app.name) m_sectionApps.remove(app.section);
    }
    showSection();
    showFront();
}

// A stopped app's panel, in its view's place.
void TestShellFrame::showStopped(int first, int last)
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

void TestShellFrame::showFront()
{
    const QString front = api()->front();
    QWidget* shown = front.isEmpty() ? m_home : shownFor(front);
    // One on its way has no view yet: what shows stays until it comes.
    if (shown && m_workspace->indexOf(shown) >= 0) m_workspace->setCurrentWidget(shown);
}

void TestShellFrame::showSection()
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
}
