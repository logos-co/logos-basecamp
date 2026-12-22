#include "UIPluginPresenter.h"

#include "FrameService.h"
#include "UIPluginManager.h"

UIPluginPresenter::UIPluginPresenter(UIPluginManager* uiPluginManager, FrameService* frame,
                                     QObject* parent)
    : QObject(parent)
    , m_uiPluginManager(uiPluginManager)
    , m_frame(frame)
{
}

void UIPluginPresenter::setDialogProbe(std::function<bool()> probe)
{
    m_dialogProbe = std::move(probe);
}

bool UIPluginPresenter::isAppLoaded(const QString& appName) const
{
    return m_uiPluginManager && m_uiPluginManager->isUiAppLoaded(appName);
}

void UIPluginPresenter::ensureAppLoaded(const QString& appName)
{
    if (m_frame) m_frame->open(appName);
}

void UIPluginPresenter::presentApp(const QString& appName)
{
    if (m_frame) m_frame->present(appName);
}

// BEING THE APP IN FRONT AND BEING ON SCREEN ARE DIFFERENT QUESTIONS. The
// frame keeps its app in front while the person is in Settings — the sidebar
// keeps highlighting the app they were last in — so the name alone would
// report a backgrounded app as frontmost and let a request drag someone out
// of Settings.
bool UIPluginPresenter::isAppFrontmost(const QString& appName) const
{
    // Without the frame there is no telling. Answer false: the only thing this
    // gates is a navigation, and declining to move is the safe direction.
    return m_frame && m_frame->isOnScreen(appName);
}

bool UIPluginPresenter::anyDialogOpen() const
{
    return m_dialogProbe ? m_dialogProbe() : false;
}
