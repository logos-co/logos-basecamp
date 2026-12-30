#pragma once

#include "../interfaces/DefaultApps.h"

#include <QString>

// Whether `app` is the one on screen. Header-only, so it is under test.
namespace logos {

// `appSection`: the section `app` is shown as (HostProfile::sectionOfApp),
// or -1 for an app docked in the workspace; `section`: the one selected;
// `currentVisibleApp`: the workspace app last shown, kept while another
// section is up.
inline bool isFrontmost(const QString& app, int appSection, int section, int workspaceSection,
                        const QString& currentVisibleApp)
{
    if (app.isEmpty()) return false;
    // A section app is up when its section is, whichever workspace app was
    // shown last.
    if (appSection >= 0) return section == appSection;
    return currentVisibleApp == app && section == workspaceSection;
}

// The app that is on screen: the one whose page the section selected is, or the workspace's front tab. Empty in the settings,
// and in the workspace while the app shown last is one with a page of its own: an intent opened it, and it has no tab here.
inline QString appInFront(int section, const QString& currentVisibleApp)
{
    if (const auto* page = defaultapps::appInSection(section)) return page->app;
    if (section != ShellSection::Workspace || defaultapps::sectionOf(currentVisibleApp) >= 0) return QString();
    return currentVisibleApp;
}

}  // namespace logos
