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
// the Package Manager's then App Manager's.
class LegacyFrame : public ShellFrame
{
    Q_OBJECT

public:
    explicit LegacyFrame(const ShellFrameParts& parts);

    void showApp(const QString& name, QWidget* view) override;
    void focusApp(const QString& name) override;
    void removeApp(const QString& name) override;
    bool showStopped(const QString& name, QWidget* panel) override;
    bool keepsOpen(const QString& name) const override;
    void showWorkspace() override;
    void showSettings() override;
    QQuickWidget* viewInFront() const override;
    QWidget* contentArea() const override;
    // The docked layout's shortcut (WorkspaceArea's Ctrl+Shift+L).
    QUrl layoutHelp() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onSidebarTooltipRequested(const QString& text, qreal y);

private:
    // A default app shown as a section (DefaultApps.h): its page of the stack,
    // the app's view once it arrives.
    struct SectionPage {
        int section;
        int stackIndex;
        QString app;
        // QPointer: the host deleteLater()s the view on unload. As a raw
        // pointer it was read after the view had been freed and never became
        // null again, so the section could never reload.
        QPointer<QWidget> widget;
        // Shown in the page's place while the app's backend is stopped.
        QPointer<QWidget> stoppedPanel;
    };
    SectionPage* pageForApp(const QString& app);
    const SectionPage* pageForApp(const QString& app) const;
    bool offersSection(int section) const;
    // The page in front, and the host's section to match (for the sidebar).
    void show(int stackIndex, int section);
    void wireSidebar(QObject* sidebarRoot);

    // Not owned; outlives the frame.
    IShellHost* m_host;
    QQuickWidget* m_sidebarWidget = nullptr;
    QStackedWidget* m_contentStack = nullptr;
    WorkspaceArea* m_workspaceArea = nullptr;
    QList<SectionPage> m_sectionPages;
};
