#pragma once

#include "ShellFrame.h"

#include <QList>
#include <QPointer>

class QQuickWidget;
class QStackedWidget;
class WorkspaceArea;

// LegacyFrame — Legacy's layout: the sidebar, and beside it a stack of pages
// (objectName "contentStack", which UI tests read): 0 the workspace (docked
// apps, or the Welcome tab), 1 Settings, then a page per section app from 2,
// the Package Manager's then App Manager's. Bound to Basecamp's frame
// service: an app in the workspace is a dock, one in a section is that
// section's page, and the section shown is the page in front.
class LegacyFrame : public ShellFrame
{
    Q_OBJECT

public:
    explicit LegacyFrame(const ShellFrameParts& parts);

    QQuickWidget* viewInFront() const override;
    QWidget* contentArea() const override;
    // The docked layout's shortcut (WorkspaceArea's Ctrl+Shift+L).
    QUrl layoutHelp() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onSidebarSectionRequested(const QString& section);
    void onSidebarTooltipRequested(const QString& text, qreal y);

private:
    // A default app shown as a section (DefaultApps.h): its page of the stack,
    // the app's view once it arrives.
    struct SectionPage {
        int section;
        int stackIndex;
        QString app;
        // QPointer: the host deleteLater()s the view on unload.
        QPointer<QWidget> widget;
        // Shown in the page's place while the app's backend is stopped.
        QPointer<QWidget> stoppedPanel;
    };
    SectionPage* pageForSection(int section);
    // The page the app's view is on; null for a docked app.
    SectionPage* pageHolding(const QString& app);

    // Basecamp's frame, shown.
    void placeApps(int first, int last);
    void takeOutApps(int first, int last);
    void showStoppedApps(int first, int last);
    void showFront();
    void showSection();

    void placeInPage(SectionPage& page, QWidget* view);
    void takeOutOfPage(SectionPage& page);
    void wireSidebar(QObject* sidebarRoot);

    QQuickWidget* m_sidebarWidget = nullptr;
    QStackedWidget* m_contentStack = nullptr;
    WorkspaceArea* m_workspaceArea = nullptr;
    QList<SectionPage> m_sectionPages;
    // While the frame says which app is in front: it shows it already.
    bool m_reportingFront = false;
};
