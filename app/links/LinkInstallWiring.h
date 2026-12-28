#pragma once

class FrameService;
class IntentsModuleHost;
class LinkInstallFlow;
class PackageCoordinator;
class QObject;
class UIPluginManager;

// The flow behind the link dialog (`backend.linkInstall`), handed Basecamp's
// calls: a link's "add this repository and install these apps" (#626). What
// happens is LinkInstallFlow's, the waits are LinkInstallHost's; here is only
// which of Basecamp's parts answers what. All of them outlive the flow, but
// `intents`, which may be null: then nothing can be handed to App Manager, and
// the flow says so.
LinkInstallFlow* makeLinkInstallFlow(PackageCoordinator* packages, UIPluginManager* apps, FrameService* frame,
                                     IntentsModuleHost* intents, QObject* parent);
