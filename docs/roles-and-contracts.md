# Basecamp's API and its contracts

*How Basecamp's screens reach Basecamp's own state through written contracts, and why. Built: `SettingsService` and its contract, which Basecamp's own Settings page (`SettingsPage`) uses. Serving Basecamp's API to apps, so Settings can become an app and people can swap Basecamp's screens, waits for the new core (section 9). Read this before changing `contracts/`, `app/SettingsService.*` or `SettingsHost`.*

---

## 1. Why

Settings' screens used to call about 30 members of `MainUIBackend`, Basecamp's catch-all object, which also runs installs, confirmations and tabs. Nothing said what Settings needed, and any screen could reach all of it.

Settings' part is now one object, `SettingsService` (`backend.settings` in QML), described by a contract file and held to it by a test. Settings' screens reach Basecamp's state only through it and the theme manager, both handed to one page, `SettingsPage`. That:

- **lets the shell change without touching Settings.** In 0.5 two shells show Settings: the sidebar shell and Basecampium (epic #541);
- **keeps Basecamp's rules for Settings in C++, in one place,** not in each shell's QML;
- **lets the logic be tested without Basecamp;**
- **is ready to be served to a Settings app later,** on the new core (section 9).

Settings is the first part. The rest of `MainUIBackend` splits the same way (section 3).

## 2. Words

| Word | Meaning |
|---|---|
| **Contract** | A small, versioned interface: methods and events, written in a `.lidl` file under `contracts/`. |
| **Service** | The object behind a contract: it holds the state and applies Basecamp's rules (`SettingsService`). |
| **Basecamp's API** | Basecamp's own state, split into contracts by who uses it: `basecamp.api.<part>.v1`. |
| **Role** | Later: a job one app fills, such as Settings or Home. Called a *slot* in `DefaultApps.h` today. |

## 3. Basecamp's API, split by who uses it

| Contract | Used by | What's in it |
|---|---|---|
| `basecamp.api.frame` | the shell | the open apps, the app in front, the section shown and those offered, launcher apps, loading and stopped apps, the build; open, close, reopen, bring to front, go to a section (section 5c); notices and overlay state later |
| `basecamp.api.presenter` | the shell draws, Basecamp decides | choosers, install, upgrade, uninstall and unload confirmations, the install gate |
| `basecamp.api.settings` | Settings | the Dashboard, the Apps and Module Inspectors (their lists and the Module Inspector's method calls), the download source, the package repositories, the trusted publishers and the shell choice (section 5); the themes come from the shell's theme manager |
| `basecamp.api.home` | Home, Search | the catalog (read-only), installed apps, recent apps (opened or installed), recently closed apps, search; the home page's requests: open or reopen an app, show or install a package, Discover apps, Manage packages, show all results (section 5b) |
| `basecamp.api.activity` | Activity | pending requests, later notifications |
| *(Basecamp only)* | onboarding | first-run choice, download source at first run, storage state |

The shell reaches every part in-process (`backend` and `IShellHost`). Writing each part down as a contract is the versioned shell API of epic #541 (S4.3). `basecamp.api.settings`, `basecamp.api.home` and `basecamp.api.frame` are built.

## 4. Rules

Each rule is here because something goes wrong without it.

1. **Contracts are the source of truth.** Each is a file; code follows it, and a test holds the code to it. Without this, the screens and Basecamp drift apart silently.
2. **Logic doesn't depend on the SDK; glue is thin.** The service asks the rest of Basecamp through a small interface (`SettingsHost`), so it can be unit-tested against a fake, and a new core replaces only the glue.
3. **Every action answers whether Basecamp took it.** A screen never has to guess from what changed afterwards.
4. **Confirmations stay with Basecamp.** No action answers or skips a person's decision: unloading a module others need still asks, in Basecamp's dialog.
5. **Events say only that something changed.** The data comes from a read. Today's core delivers module events to every module, whoever may call it, so once a contract is served outside Basecamp an event with data would leak it. Keeping to this now means the contract can be served as it is.
6. **Lists are read by size.** Small lists (tens of rows, as in Settings): the whole list, and an event per list. Big lists (the catalog): only the fields shown, and a read of one item for more. Lists that only grow (activity): read from a cursor, `items(after, limit)`. Every change means a read (rule 5), and a big read stalls Basecamp's window.

## 5. `basecamp.api.settings.v1` (built)

`contracts/basecamp_api_settings.lidl`, implemented by `SettingsService` (`app/SettingsService.h`), which Basecamp's own Settings page uses as `backend.settings`.

- **Each method of the contract is a property or method of `SettingsService`, and each event a signal,** with the same names, parameters and types. `tests/settings_contract_test.cpp` fails when the two drift apart in either direction. Lists of rows are JSON (`tstr`) in the contract; in-process the two inspector lists are Qt models, `buildCommits`, `repositories`, `trustedPublishers`, `shells` and `intentChoices` lists of maps, and `shellSetAside` a map.
- **Reads:**
  - the build (`buildVersion`, `portableBuild`, `devPortableBuild`, `reservesCatalogNames`, `buildCommits`), `userDirectory`, `repositoryManagement`, `protectedModules`;
  - the Apps and Module Inspectors' lists (`apps`, `modules`) and `loading`;
  - `downloadSource`, and the downloader's answer to the last `setDownloadSource` (`downloadSourceAccepted`, `downloadSourceError`);
  - `repositories`, `repositoriesLoading`, and the downloader's answer to the last repository operation (`repositoryOperation`: `list`, `refresh`, `add`, `remove` or `setEnabled`; `repositoryUrl`, `repositoryAccepted`, `repositoryError`);
  - `trustedPublishers`, `installedFromPublisher(did)`, and why the last change to them failed (`trustedPublisherChangeError`);
  - for the Module Inspector's Interface screen, a module's `moduleMethods` and `moduleEvents`, as JSON;
  - the shells this Basecamp ships (`shells`, `{id, name}`), the one running (`runningShell`), the one the next start loads (`chosenShell`), and the one this start set aside for Legacy, and why (`shellSetAside`: `unfinished` after a start that didn't finish, `failed` when it didn't load).
  - what the intent chooser was told to remember (`intentChoices`, newest first: `intent`, `requester` (`*` for any app), `requesterName`, `provider`, `providerName`, `createdAt`; the names as the person knows the apps, "any app" left to the screen to word). With them, how many choices a restart changes because that couldn't be saved (`intentChoicesUnsaved`, read after `intentChoicesChanged`): one a revoke or an uninstall took out comes back, a new one is gone, a replaced one is the old one again. Basecamp counts them by comparing the list with what the file last held, so a change that was saved, or undone since, doesn't count, and a save that works brings it to 0. The screen says so under the list, and Revoke all stays while the list is empty but the file isn't, to save that again.
- **Actions,** each answering at once whether Basecamp took it: `openUserDirectory`, `loadApp`, `unloadApp`, `refreshApps`, `loadModule`, `unloadModule`, `refreshModules`, `refreshDownloadSource`, `setDownloadSource`, `refreshRepositories`, `refreshCatalogs`, `addRepository`, `removeRepository`, `setRepositoryEnabled`, `refreshTrustedPublishers`, `removeTrustedPublisher`, `chooseShell` (refused for a shell this Basecamp doesn't ship; applies at the next start), `revokeIntentChoice(intent, requester)` and `revokeAllIntentChoices` (each refused when nothing was remembered for it; the next request opens the chooser). `callModuleMethod` answers with the module's answer, as JSON.
  - `loadModule` and `unloadModule` refuse Basecamp's own modules (`protectedModules`: `package_manager`, `package_downloader`, `capability_module`, `intents_module`) and apps' backends.
  - Where Basecamp manages no repositories (`repositoryManagement` false: standalone mode), the repository and publisher actions are refused and their lists are empty.
  - Unloading something others need still asks the person first, in Basecamp's dialog.
- **Events,** none carrying data (rule 5; the contract test fails on one that does): `appsChanged`, `modulesChanged`, `loadingChanged`, `downloadSourceChanged`, `downloadSourceAnswered`, `repositoriesChanged`, `repositoriesLoadingChanged`, `repositoryAnswered`, `trustedPublishersChanged`, `trustedPublisherChangeFailed`, `chosenShellChanged`, `intentChoicesChanged`. An answer is read after its event.
- **The page:** `SettingsPage` (`shell-common/Basecamp/Settings/`) wires Settings' screens to the service. The shell core places one for every shell (`ContentViews.qml`, which the frame shows) and hands it `settings` (`backend.settings`), `themes` (the core's theme manager) and the frame's help for its layout (`layoutHelp`, shown under Appearance); `ContentViews.qml` only places it and lands the shell's intents on it (`showRepositories`, from `NavigationIntents.qml`, which answers the shell's navigation intents by whether the frame's `go` took them, and refuses Repositories where they aren't managed here). Only the page holds the two: `SettingsView` and each screen under it take data, emit what they want and are answered through their `show…`/`report…` functions (a module's Interface: `moduleInterfaceRequested` → `showModuleInterface`, `moduleCallRequested` → `showModuleCallResult`; a publisher's apps: `appsFromPublisherRequested` → `showAppsFromPublisher`), so each is tested alone. Nothing in `Basecamp.Settings` imports the shell, names a shell file, or reads the global `backend` or `themeManager` (`tests/settings_boundary_test.cpp`). The screens do use Qt, the design system (its `Theme` lists the themes) and Basecamp's shared QML modules (`Basecamp.Common`, `Basecamp.Icons`, `Basecamp.Backend`'s filter proxies), which every shell inside Basecamp has.
- **The themes** stay with the shell's theme manager (`Logos::ThemeManager`), which the shell hands the page: the theme store lives in the shell's design-system library (decision 11).
- **The sidebar's build label** reads its own copy of the build facts from the frame (`frame.build`, section 5c): it is the shell's, not Settings'.

```mermaid
classDiagram
  class SettingsPage {
    shell-common/Basecamp/Settings
    placed by each shell
  }
  class SettingsService {
    backend.settings in QML
    basecamp.api.settings.v1
    rules: protectedModules, app backends
    loading state, the two lists
  }
  class SettingsHost {
    <<interface>>
    what Settings may ask of Basecamp
  }
  class ManagerSettingsHost {
    MainUIBackend.cpp
    builds the module rows
  }
  class FakeHost {
    settings_service_test.cpp
  }
  SettingsPage ..> SettingsService : settings
  SettingsService *-- SettingsHost : owns
  SettingsHost <|.. ManagerSettingsHost
  SettingsHost <|.. FakeHost
  ManagerSettingsHost ..> UIPluginManager
  ManagerSettingsHost ..> CoreModuleManager
  ManagerSettingsHost ..> PackageCoordinator
```

`SettingsService` holds the rules and is unit-tested against a fake host; `ManagerSettingsHost` only passes requests to the managers. `MainUIBackend` deletes the service before its managers on shutdown, because the managers still emit while Qt deletes them (children go in the order they were made).

## 5b. `basecamp.api.home.v1` (built)

`contracts/basecamp_api_home.lidl`, implemented by `HomeService` (`app/HomeService.h`), which a shell's home screen uses as `backend.home`: Legacy's Welcome tab today, Basecampium's New tab next.

- **Each method of the contract is a property or method of `HomeService`, and each event a signal,** held by `tests/home_contract_test.cpp` as Settings' is (both use `tests/contract_check.h`). In-process the catalog and each search's results are Qt models, and the app lists lists of maps.
- **Reads:** `catalogAvailable` (this Basecamp offers a package catalogue), `catalogLoading` (its first read hasn't finished), `catalog` (every app and package, installed and the catalogue's: `AppsModel`), `installedApps` (the launcher's rows), `recentApps` (opened or installed, newest first) and `recentlyClosedApps`, each filtered to what is still installed.
- **Search:** `search(query, kind)` answers the catalog's rows of a kind (`app` or `package`) that match, as a model of their own: two screens searching never share a query, and the rows follow the catalog while they are shown, so an install shows on them. Which rows match, and their order (running apps first, then installed, then the rest, each by how well it matches; running and installed as at the call), are `AppsFilterProxy`'s, which moved from the shell into Basecamp for it, so every shell's search ranks alike. QML owns what a search returns and collects it once nothing refers to it. A page searches again on each key, so it shows the results in a view that makes only the rows in sight (the Welcome page's `ListView`): a `Repeater` makes one per match each time, seconds a query with 500.
- **Actions,** each answering whether Basecamp took it: `refreshCatalog` (refused without a catalogue), `openApp` (an installed app opens; App Manager shows one that isn't), `reopenApp`, `showPackage` and `installPackage` (Package Manager shows it, from the repository its tile came from, since two can publish one name; Basecamp asks before anything installs, as before), `discoverApps` (App Manager), `managePackages` (Package Manager), `showAllResults(kind, query)` (App Manager searching for the query, or Package Manager). A request without a name, for another kind, or for a section this Basecamp hasn't (standalone mode can leave App Manager and Package Manager out) is refused. Basecamp, not the shell, decides where each goes: before, the Welcome page emitted seven signals and Legacy's `MainContainer` picked sidebar sections for them.
- **Events,** none carrying data: `catalogLoadingChanged`, `installedAppsChanged`, `recentAppsChanged`, `recentlyClosedAppsChanged`.
- **Recent apps** are kept like Recently Closed (`RecentAppsStore`, `<user dir>/recent-apps.ini`): an app goes to the front when it opens, also when it already runs, and when a read of the installed packages has it and the one before didn't (`InstalledAppsWatch`; what is there at launch wasn't just installed). It leaves both lists when a read no longer has it, open or closed: not when its widget goes, which also happens when a module it runs on is unloaded. Basecamp's own apps are never in either list.
- **The page:** `WelcomePage` (`shell-common/Basecamp/Home/`, the `Basecamp.Home` module, with its tiles) holds `home` and nothing else; Legacy places it as `Legacy/WelcomeTab.qml` (`WelcomePage { home: backend.home }`). Nothing in `Basecamp.Home` imports the shell, names a shell file, or reads the global `backend`, and only the page holds the service (`tests/home_boundary_test.cpp`, the same check as Settings', `tests/boundary_check.h`).
- **The host:** `HomeService` asks the rest of Basecamp through `HomeHost`; `MainUIBackend` gives it one over itself (`BackendHomeHost`, which opens apps through `openApp`, shows packages through `showPackageDetails` and `requestPackageInstall`, and searches App Manager through `searchApps`, as the shell did), and deletes it before its managers.

## 5c. `basecamp.api.frame.v1` (built)

`contracts/basecamp_api_frame.lidl`, implemented by `FrameService` (`app/FrameService.h`), which the shell uses as `backend.frame`: Legacy's sidebar and workspace today, Basecampium's tabs next. Basecamp decides what happens to apps and sections; the shell decides how it looks.

- **Each method of the contract is a property or method of `FrameService`, and each event a signal,** held by `tests/frame_contract_test.cpp` as Settings' is. In-process `apps` is a Qt model (`FrameApps`, whose rows are only added and removed), `launcherApps` a list of maps and `build` a map.
- **Reads:** `apps` (a row per open app, in the order they opened, one reopened by `restoreApps` in its old place: name, title, `section`, which is `workspace` or the section it is shown as, and `stopped`), `front` (the workspace app in front, or the one on its way there; kept while another section is shown; if the one on its way doesn't come, what was in front before, if still open (or, for one in front and on its way since the apps open at the last quit came back with none open behind it, the one in front at that quit), else none), `section` (the one shown), `sections` (those this Basecamp offers: standalone mode can leave App Manager and Package Manager out), `sectionApp(section)`, `launcherApps`, `loadingApps` (from when Basecamp is asked to start them), `stoppedApps`, and `build` (version, kind, standalone, mocked: the sidebar's label).
- **Actions,** each answering whether Basecamp took it: `open` (an app that isn't open starts, in front while on its way; one that is is shown where it is, and is a recent app again; a section's app shows its section), `close` (an open workspace app; Basecamp still asks first if others run on it), `reopen` (an open app, closed and started again: a stopped app's Reopen), `bringToFront` (an open workspace app the person put in front, or `""` for the frame's home; `""` is refused while the app in front is still loading, as it comes to the front once it arrives), `go` (a section this Basecamp offers; its app starts on the first visit, and again after it closed or didn't come), `restoreApps` (the workspace apps open when Basecamp last quit open again in their old places, once the installed apps are known, without taking the front or the section unless asked for meanwhile; the one in front at the quit is in front again, unless another app is by then or the person went from an app to the home meanwhile; if the app in front then is still on its way with none open behind it, and doesn't come, the one from the quit takes its place. Once a start, asked by a shell that wants it, whose frame places each row at its index and doesn't raise a new one on its own: Legacy doesn't ask. Refused where Basecamp keeps none, in standalone mode and beside another instance, when asked again, and after a start that reopened them and ended within 15 s of their coming, which Basecamp forgets as it starts, asked or not: an app that brings Basecamp down isn't reopened at every start; a start that can't mark itself reopening them reopens none).
- **Events,** none carrying data: `frontChanged`, `sectionChanged`, `launcherAppsChanged`, `loadingAppsChanged`, `stoppedAppsChanged`. The rows' own changes are the model's.
- **Basecamp's side,** not in the contract: `MainUIBackend` tells the service each view's arrival and going (`appGoing`, so an open app's old row goes before its old view, then `appOpened` once the shell has the new one; `appClosed` before a view goes), a stopped backend (`appStopped`), a load that failed, was refused, or was replaced while it waited for the installed packages to be read, unless the service was asked for the app since and hasn't asked the host yet (`appFailed`, as both intents brokers hear it, `utils/AppNotComing.h`: an app on its way to the front gives it back to what was there, if still open, and the app of the section shown, unless asked for again, leaves it for the workspace, which would otherwise wait on an empty page), a request to show an open app (`present`: loading one already open, an intent's provider) and standalone mode's first app (`startWith`, which leaves one whose load was refused); `UIPluginPresenter` opens apps through it and asks whether one is on screen (`isOnScreen`). The facade keeps no navigation members: the UI suites read and ask the service.
- **The shell:** `ShellCore` takes each app's view from the host by name (`IShellObserver` carries only views now) and reads the rows through `FrameClient` (`shell-common/FrameClient.h`), a typed client holding no state; a stopped app's panel asks the service to reopen or close it. A frame (`ShellFrame`) binds to the service through the same client: Legacy's shows `section` as the page in front and `front` as the dock raised, and asks `open`, `close`, `bringToFront` and `go`. Its sidebar reads `frame`, never `backend`. A frame's QML contexts still carry `backend`, as the UI suites (logos-blockchain-ui's too) evaluate `backend.*` in the sidebar's and the Welcome tab's, and Welcome hands on `backend.home`; `tests/shell_core_boundary_test.cpp` fails if a frame's own code uses it, if a frame or `FrameClient` names the host's interface, or if the sidebar's QML reads the global `backend`.
- **The host:** `FrameService` asks the rest of Basecamp through `FrameHost`; `MainUIBackend` gives it one over `UIPluginManager` (`BackendFrameHost`); the service asks `load` a turn after the call that asked, as a click's view may go with it, and counts the app as loading meanwhile, so it asks once, and deletes the service before its managers. For `restoreApps`, `MainUIBackend` hands the service an `OpenAppsStore` (`keepOpenApps`; none in standalone mode or with `LOGOS_NEW_INSTANCE=1`) and stops it first at a quit (`stopKeepingOpenApps`, in `beginShutdown`), and the host says when the installed apps are known (`whenAppsKnown`).
- **Why:** before, the shell held this state (`ShellModel`) and copied Basecamp's rules into it: a new app in front, a section's app starting on the first visit, the app in front kept for one on its way. Each new shell would have copied them again; now every shell draws the same answers.

## 6. What protects what

| Check | Where | Stops |
|---|---|---|
| **The service's own rules** | `SettingsService` (`protectedModules`, apps' backends, `repositoryManagement`) | any shell loading or unloading Basecamp's own modules or an app's backend through Settings, or changing repositories where Basecamp manages none |
| **Confirmations** | Basecamp's dialogs (`UIPluginManager`'s unload cascade) | a module others need being unloaded without the person |
| **The contract matches the service** | `settings_contract_test` | the contract file and the code saying different things |
| **Events carry no data** (rule 5) | `settings_contract_test` | a contract that couldn't be served as it is |
| **Settings reaches only what it's handed** | `settings_boundary_test` | a Settings screen importing the shell or reading the global `backend` or `themeManager`, which each shell would then have to provide |
| **Home's service decides where requests go** | `HomeService`, `BackendHomeHost` | each shell choosing its own section for Discover, Manage or a result, or skipping Basecamp's install confirmation |
| **Home's contract matches its service** | `home_contract_test` | as Settings' |
| **Home reaches only what it's handed** | `home_boundary_test` | a Home screen importing the shell or reading the global `backend` |
| **The frame's service decides what happens** | `FrameService`, `BackendFrameHost` | each shell deciding for itself which app is in front, when a section's app starts, or closing an app without Basecamp's confirmation |
| **The frame's contract matches its service** | `frame_contract_test` | as Settings' |
| **A frame reaches Basecamp only through its service** | `shell_core_boundary_test` | a frame or `FrameClient` naming the host's interface, a frame's code using the backend, or Legacy's QML reading the global `backend` |
| **A shell builds from the shell API alone** | `shell_core_boundary_test`; each shell's CMakeLists.txt sees only `shell-common/` and `app/interfaces/`; `.#test-shell` builds one that way and runs it (Settings, Repositories, the theme; its frame over the frame service) | `shell-common/` naming a shell, or a shell including or importing anything but its own files, shell-common's and the contract headers, so a new shell would need Legacy's or the host's |

## 7. How it's tested

| Layer | Test | Covers |
|---|---|---|
| The service's logic | `tests/settings_service_test.cpp`, against a fake host | actions reach Basecamp, refusals, the lists, loading, the answers (download source, repositories, publishers), the Module Inspector's calls, the host living as long as the service |
| Contract and service | `tests/settings_contract_test.cpp` | names, parameters, types and events, both ways; events carry no data |
| The page without a shell | `tests/qml/tst_SettingsPage.qml`, against a fake service with the contract's surface | what the service holds reaches the screens, each request reaches the service, each answer reaches the screen that asked, the Interface screen asks the service |
| Each screen alone | `tests/qml/tst_SettingsView.qml`, `tst_PluginInterfaceView.qml`, the publisher tests in `tst_InstallTrust.qml` | data in; what each asks for; answers reach the screen that asked, and late ones for another module or publisher are dropped |
| Settings' boundary | `tests/settings_boundary_test.cpp` | no shell import, no global `backend` or `themeManager` in `shell-common/Basecamp/Settings`; only `SettingsPage` holds the service and the theme manager, and hands neither down; no property bound to a function (`f: x => …`) |
| Basecamp's own page, through the service | the UI suite (`tests/ui-tests.mjs`, `.#integration-test`), the lifecycle suite, the doctests | the real app, through `backend.settings` |
| The shell without Basecamp | `shell-preview` (`FixtureSettings` and `FixtureHome` stand in for the services) | the shell's QML runs against the same surface |
| Home's service | `tests/home_service_test.cpp`, against a fake host | reads, each request reaching Basecamp, refusals, search by kind and query, a model per search that follows the catalog, QML owning what it searched |
| Home's contract and boundary | `tests/home_contract_test.cpp`, `tests/home_boundary_test.cpp` | as Settings' |
| Home's page without a shell | `tests/qml/tst_WelcomePage.qml`, against a fake service | the page from a phone to a desktop; each card, tile, result and "show all" asking the service; the filter chips |
| Recent apps | `tests/recent_apps_store_test.cpp` | both lists persisted apart, Recently Closed's file as it was, what counts as installed |
| The frame's service | `tests/frame_service_test.cpp`, against a fake host; `tests/open_apps_store_test.cpp` | rows added and removed in order (Qt's model tester), a new view of an open app replacing its row, the rules for `front` and `section`, close, reopen and stops, `present` and the first app, what is on screen, an app that won't come, the open apps kept and reopened, and the crash guard |
| The frame's contract | `tests/frame_contract_test.cpp` | as Settings' |
| The shell over the service | `tests/shell_core_test.cpp`, `tests/legacy_frame_test.cpp`, each with a real `FrameService` on a fake host | views kept by name, a stopped app's panel, Legacy's sidebar and pages following the service, each request reaching it |

The lifecycle suite runs nightly, not on PRs. When a change renames something it reads, run it on the branch: `gh workflow run nightly.yml --ref <branch>`.

A new rule should come with a test that fails without it.

## 8. Changing a contract

1. **Change the `.lidl` file first** (rule 1). Methods return a type; events take no parameters.
2. **Make the service match:** a property for each read, a `Q_INVOKABLE` for each action (returning whether Basecamp took it), a signal for each event. The contract test fails until the two agree.
3. **Mind the version.** Nothing outside Basecamp is served a contract yet, so change it freely. Once one is (section 9), adding a method or an optional field keeps the version; removing or changing anything means a new file and version, and the old one stays for one release.
4. **Mirror it in the fakes:** `shell-preview`'s `FixtureSettings`, `FixtureHome` and `FixtureFrame`, and the fake services in `tests/qml/tst_SettingsPage.qml`, `tst_WelcomePage.qml` and `tst_PageBackgrounds.qml` (the sidebar's `frame`).
5. **Rename what reads it:** `tests/*.mjs` and `doctests/` read `backend.settings.*`, `backend.home.*` and `backend.frame.*`. Search for the old name, including names built into strings (`backend("name")`), and run the lifecycle suite (section 7). In an app's view, `backend` is that app's own backend, not Basecamp's.
6. **Update its section of this document** (5, 5b or 5c).

## 9. Later, on the new core

Settings could become an app of its own, as App Manager and Package Manager did, and later Home, Search and Activity. People could then get Settings updated apart from Basecamp, or swap Basecamp's screens for ones whose look and feel they prefer, the way they install their own themes today. For that, Basecamp has to serve its API to an app's backend, not only to its own screens.

On today's core this was built as a prototype and parked: Basecamp served its API as a module from its own process, checked each caller itself, and fenced it with a `capability_module` rule. It worked. It waits for the new core because there it is:

- **Simpler.** The new core's access rules are per contract, per method and per event, and say who may even find a provider. Much of Settings' part (loaded apps and modules, loading and unloading them) is the core's own runtime control, which it can grant to Settings method by method and module by module. Basecamp would serve only what nobody else has: the build, the user folder, the themes. On today's core all of that is code Basecamp writes and then throws away.
- **Safer.** Today's rules cover whole modules; a module with no rule is open to every caller; access already handed out can't be taken back; a refusal has no code of its own; a module served from Basecamp's process receives Basecamp's own credential; and a crashed `capability_module` stays down.
- **Worth it only then.** On today's core Settings would still come only from Basecamp's bundle, and nobody could replace it, so as an app it would look and behave as it does now.

**Ready for it:** the contract, the service and their tests. Settings' screens reach Basecamp's state only through the contract and the theme manager (section 5), so any shell inside Basecamp places them now, and an app can be served the same contract later. As an app they would also need the shared QML modules they import (section 11).

**What swapping screens needs first:**
- the screens get only their contract, and every action that changes trust (repositories, a publisher's key, the download source) or loads modules goes through Basecamp's confirmation, naming the app that asked;
- the inspectors, which call any module, move to a developer mode of their own, which the person turns on and accepts a warning for;
- the person's choice of app is kept as its name and its signer: a different signer falls back to the default app, and safe mode resets the choice.

The new core's draft specs are in logos-co/logos-lips#317.

## 10. Decisions

*Now:* **holds**, or **parked** until Settings can be served as an app (decision 16, section 9).

| # | Date | Decision | Why | Now |
|---|---|---|---|---|
| 1 | 2026-12-02 | Settings becomes the app `settings_ui`, repo `logos-settings-ui`. | — | parked |
| 2 | 2026-12-02 | The Module and Apps Inspectors move into the Settings app as they are; a developer mode with a warning comes later. | Moving them is cheap; a separate developer-tools app needs developer mode first. | parked |
| 3 | 2026-12-02 | Settings' backend calls the package modules itself (repositories, trusted publishers, the download source), after Basecamp's confirmation where one is needed. | Basecamp keeps only consent. Safe only because only the copy Basecamp bundles may be Settings. | parked |
| 4 | 2026-12-03 | App Manager and Package Manager keep calling the package modules themselves. | Routing installs through Basecamp would bring the install code back into Basecamp. | holds |
| 5 | 2026-12-03 | Build now, on today's core, in the new core's shape. | The new core's date isn't known. | replaced by 16 |
| 6 | 2026-12-03 | Basecamp's API is named `basecamp.api.<part>.v1`, and served to apps as `basecamp_api`; "shell" means only the replaceable shell UI. | Keeps the API apart from the shell that someone may replace. | holds; `basecamp_api` parked |
| 7 | 2026-12-03 | `basecamp_api` runs inside Basecamp's process. | No extra process, no request loop, no copy of state. | parked |
| 8 | 2026-12-03 | One route per kind of action an app takes: intents for decisions and for what the person sees, Basecamp's API for what only Basecamp has, direct calls for package work. | Two routes to the same thing let one be used to get around the other's checks. | parked |
| 9 | 2026-12-03 | Restarting crashed modules is the core's job, not Basecamp's (logos-basecamp#616, closed). | A stopgap in Basecamp would be thrown away. | holds |
| 10 | 2026-12-03 | Only Home, Search, Activity and the shell UI are replaceable by users. | They hold no power; Settings and the installers do. | parked; see 18 |
| 11 | 2026-12-03 | The theme store moves into the host as a shared design-system library before Settings needs themes. | `Logos.Theme`'s `ThemeStore` is a static singleton linked only by `main_ui`; linked into the host too, there would be two. | parked: inside Basecamp, Settings uses the shell's store |
| 12 | 2026-12-03 | Settings' part of `MainUIBackend` becomes `SettingsService` first, and Basecamp's own Settings page switches onto it. | The contract is used for real before anything crosses a process boundary. | holds (done) |
| 13 | 2026-12-08 | Contracts every app may call live in a service module of their own, never in Basecamp's API. Notifications first: an activity module that stamps each item with its real caller. | Opening Basecamp's API to every module would leave Settings' part guarded by Basecamp's own check alone. | parked |
| 14 | 2026-12-08 | A person's choice of app for a role is stored by Basecamp as the app's name and its signer; a different signer falls back to the default; safe mode resets every choice. | A name alone would let any package with that name in. | parked |
| 15 | 2026-12-08 | Lists are read by size (rule 6). | Events carry no data, so every change means a read, on Basecamp's main thread. | holds |
| 16 | 2026-12-15 | **Settings stays inside Basecamp, behind `SettingsService`.** Serving Basecamp's API to apps, and Settings as an app, wait for the new core. 0.5 ships on today's core. | Simpler and safer there, and nothing to gain before (section 9). | holds |
| 17 | 2026-12-15 | **Everything Settings uses moves into `SettingsService`** (repositories, trusted publishers, the inspector's method calls), **and Settings' wiring moves from the shell into Settings' own module** (`SettingsPage`). The themes stay with the shell's theme manager, which the shell hands the page (decision 11). | Two shells show Settings in 0.5 (epic #541); each should place one page, not copy its wiring. | holds (done) |
| 18 | 2026-12-15 | **Later, people may swap Basecamp's screens** for ones whose look and feel they prefer, as they install themes, once it's safe (section 9). | Taste differs. Screens hold no power once every change to trust goes through Basecamp. | direction |

## 11. Known limitations and open points

**In what's built:**
- **The themes** come from the shell's theme manager, not the service (decision 11). A Settings app would need the theme store in the host first.
- **Settings' screens import Basecamp's shared QML modules** (`Basecamp.Common`, `Basecamp.Icons`, and `Basecamp.Backend`'s filter proxies, built into `main_ui`) and read the themes from the design system's `Theme`. Every shell inside Basecamp has them; a Settings app would have to bring them along.
- **The Module Inspector calls any method of any module,** Basecamp's own included. Section 9 moves it to a developer mode before Settings' screens can be swapped.
- **The Apps Inspector's `loading` ends on any change to the app list,** not on the answer to the refresh that started it, so a failed refresh can show an empty list with no error.
- **Every 2 s stats tick rebuilds the whole module list,** even with the inspector closed. Stats should arrive as their own update that patches CPU and memory.
- **The module rows are built in `ManagerSettingsHost`,** outside what the unit test covers.

**For section 9:**
1. **Contract format on the new core:** how `.lidl` files convert to its interface format.
2. **For the core team:** can app backends implement interface contracts? Can the host choose which app provides a contract, per user?
3. **Who draws confirmations once the shell is replaceable:** Basecamp in its own layer above any shell, or the shell?
4. **Settings pages from apps,** or does each app keep its settings inside itself?
