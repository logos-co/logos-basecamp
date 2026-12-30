#include "UIPluginPresenter.h"

#include "UIPluginManager.h"
#include "utils/Frontmost.h"

UIPluginPresenter::UIPluginPresenter(UIPluginManager* uiPluginManager,
                                     SectionFn sectionProvider,
                                     QObject* parent)
    : QObject(parent)
    , m_uiPluginManager(uiPluginManager)
    , m_sectionProvider(std::move(sectionProvider))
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
    if (!m_uiPluginManager) return;
    m_uiPluginManager->onAppLauncherClicked(appName);
}

void UIPluginPresenter::presentApp(const QString& appName)
{
    if (!m_uiPluginManager) return;
    m_uiPluginManager->activateApp(appName);
}

// The app in front, as it decides who may ask for a file or a secret (Frontmost.h). Not the app that was asked for last, which the
// sidebar marks: that one may have no tab, and it stays marked in the settings.
bool UIPluginPresenter::isAppFrontmost(const QString& appName) const
{
    // No provider means we cannot tell which section is up. Answer false: the
    // only thing this gates is a navigation, and declining to move is the safe
    // direction.
    if (!m_uiPluginManager || !m_sectionProvider || appName.isEmpty())
        return false;
    return logos::appInFront(m_sectionProvider(), m_uiPluginManager->workspaceApp()) == appName;
}

bool UIPluginPresenter::anyDialogOpen() const
{
    return m_dialogProbe ? m_dialogProbe() : false;
}



