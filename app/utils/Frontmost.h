#pragma once

#include "../interfaces/DefaultApps.h"

#include <QString>

// Header-only, so it is under test.
namespace logos {

// The app that is on screen: the one whose page the section selected is, or `workspaceApp`, the one in the workspace's front tab as
// the workspace says it (UIPluginManager::workspaceApp). Empty in the settings.
inline QString appInFront(int section, const QString& workspaceApp)
{
    if (const auto* page = defaultapps::appInSection(section)) return page->app;
    return section == ShellSection::Workspace ? workspaceApp : QString();
}

}  // namespace logos
