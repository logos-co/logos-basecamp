# Roles and contracts in Logos Basecamp

*How Basecamp's own screens become apps, and why it is built this way. Partly built: `SettingsService` and its contract exist; the door that lets apps call it, and the apps themselves, don't yet. Read this before changing `contracts/`, `app/SettingsService.*` or the default-app table (`app/interfaces/DefaultApps.h`).*

---

## 1. Why

Basecamp is moving its own screens out into apps. Package Manager became its own app first (#564), then App Manager (#578). Settings is next, then Home, Search and Activity. Two goals drive this:

- **What stays in Basecamp should be a small, clean shell** that can be redesigned or swapped without touching the rest.
- **People should be able to replace some parts with apps of their choice,** such as Home or Search, without those apps gaining power over installs or trust.

App Manager could leave with what apps already have: its backend calls the package modules, and anything a person must approve goes through an intent to Basecamp's dialog. **Settings can't.** It is a window onto Basecamp's own state: which apps and modules are loaded, the build, the user folder, the download source, the themes. No module holds those, so an app has no way to read or change them. Home, Search and Activity have the same problem.

This document describes the answer: **roles, contracts, and Basecamp serving its own API to the apps that fill a role.**

## 2. Words

| Word | Meaning |
|---|---|
| **Kernel** | What stays in Basecamp and is never replaced by an app: the host (runs the core, loads apps), the confirmation dialogs and choosers, the role table, safe mode, first-run onboarding. |
| **Role** | A job in Basecamp that one app fills: Settings, App Manager, Home, and so on. Called a *slot* in `DefaultApps.h` today. |
| **Role app** | The app filling a role. Basecamp ships a default for each. |
| **Contract** | A small, versioned interface: methods and events. It is the only way two parts talk. |
| **Service** | Something that keeps state, so swapping an app loses nothing: Basecamp's own services (`SettingsService`), and modules such as `intents_module` and the package modules. |
| **Role table** | One table saying which app fills each role, who may replace it, which contracts it may use and which it offers. |
| **`basecamp_api`** | The module name under which Basecamp serves its own API to role apps, from inside its own process. Reserved. |

## 3. The layers

```
┌ Kernel (Basecamp; never replaced by an app) ───────────────────────────────┐
│ host · confirmations and choosers · role table · safe mode · onboarding    │
└────────────────────────────────────────────────────────────────────────────┘
┌ Shell UI (replaceable as a whole) ─────────────────────────────────────────┐
│ the main_ui plugin today: sidebar, tabs, the frame                         │
└────────────────────────────────────────────────────────────────────────────┘
┌ Role apps ─────────────────────────────────────────────────────────────────┐
│ Settings · App Manager · Package Manager · Home · Search · Activity        │
└────────────────────────────────────────────────────────────────────────────┘
┌ Services (keep state; outlive any app) ────────────────────────────────────┐
│ Basecamp's services · intents_module · package modules · later: activity   │
│ store, search index                                                        │
└────────────────────────────────────────────────────────────────────────────┘
```

## 4. Rules

Each rule is here because something goes wrong without it.

1. **Contracts are the source of truth.** Each is a file; code follows it, and a test holds the code to it. Without this, an app and Basecamp drift apart silently.
2. **One role table drives every rule.** Who fills a role, who may replace it, what it may call and what it offers are read from one place. Nothing else names apps. Otherwise a rule gets updated in one place and not another.
3. **Access is granted by contract, not by method.** Every method belongs to exactly one contract, and a role either may use a contract or may not. Per-method lists rot; the new core also grants by contract.
4. **Logic doesn't depend on the SDK; glue is thin.** Logic calls small interfaces, and the glue implements them with SDK calls (`basecamp-installer-common` already works this way). The logic can then be unit-tested, and the new core replaces only the glue.
5. **Events say only that something changed.** The data comes from a call, after the checks. Today's core delivers module events to every module, whoever may call it, so an event must never carry data.
6. **State lives in services, never only in a role app.** Swapping Search keeps the index; swapping Activity keeps the history.
7. **Ask for a role, never for an app.** `apps.install` goes to whoever fills App Manager's role; nobody writes `app_manager_ui`.
8. **Confirmations stay with the kernel.** A role app asks, and the kernel shows the dialog. No role app draws consent or can answer it.
9. **One route per kind of action,** so no route can be used to get around another:

   | What the app wants | Route | Examples |
   |---|---|---|
   | A person must decide (confirm, choose) | intent → the kernel's dialog | `confirm_install`, add a repository, install a theme |
   | Change what the person sees, or ask whoever fills a role | intent (goes through only after a real click in the app) | `basecamp.apps.launch`, `settings.show`, `apps.install` |
   | Something only Basecamp has, invisible, needing no decision | `basecamp_api` call | list loaded modules, load a module, pick a theme |
   | Package work | direct call to the package modules | catalog, download, install after approval |

   `basecamp_api` never carries anything that needs a confirmation or that opens or shows UI.

## 5. The roles

| Role | Default app | Lives today | Replaceable by | Holds power over |
|---|---|---|---|---|
| **Shell UI** | `main_ui` | Basecamp (`main_ui` plugin) | users, later | everything on screen |
| **Settings** | `settings_ui` (to build, `logos-settings-ui`) | Basecamp, `src/Basecamp/Settings/` | Logos only | repositories, trusted publishers, loading modules, themes |
| **App Manager** | `app_manager_ui` | own app | Logos only | installs, after approval |
| **Package Manager** | `package_manager_ui` | own app | Logos only | installs, local `.lgx` files |
| **Home** | `home_ui` (to build) | Basecamp, the welcome page | users | none |
| **Search** | `search_ui` (to build) | Basecamp, the welcome page's search box | users | none |
| **Activity** | `activity_ui` (to build) | not built (epic #543) | users | none |

| Role | Part of Basecamp's API it uses | Offers (role contract) | State it needs, and where it lives |
|---|---|---|---|
| **Shell UI** | `basecamp.api.frame` | — | layout choice: kernel preferences |
| **Settings** | `basecamp.api.settings` | `settings.show` | none of its own: preferences and theme in the kernel, repositories and keys in the package modules |
| **App Manager** | none | `apps.install`, `apps.search` | none of its own (the package modules) |
| **Package Manager** | none | `packages.install`, `packages.show` | none of its own (the package modules) |
| **Home** | `basecamp.api.home` | — | recently closed apps: kernel |
| **Search** | `basecamp.api.home` (installed apps) | `search.open` | the index: a search service (to design) |
| **Activity** | `basecamp.api.activity` | `activity.open` | the activity store: a service (to design) |

The Module and Apps Inspectors stay inside Settings until a developer mode exists; then they become a role of their own, turned on by the person with a warning.

### Who may replace what

| Part | Replaced by | How |
|---|---|---|
| Kernel | nobody | — |
| Shell UI | users, later | a signed shell package, a warning before it's turned on, safe mode back to the default |
| Home, Search, Activity | users, first | an installed app declares the role; the person picks it; the kernel confirms and stores the choice (app and signer); safe mode resets it |
| Settings, App Manager, Package Manager | Logos only | only the copy Basecamp bundles may hold the role; copies elsewhere are set aside (today's rule for default apps) |

**Why the split:** Home, Search and Activity are where taste matters, and they hold no power. Letting a third party fill Settings or an installer would hand it repositories, trust and installs. Revisit once the core can grant single methods.

## 6. Contracts

### 6.1 Naming, format and versions

- **Names:**
  - `basecamp.api.<part>` for the parts of Basecamp's API, provided only by the kernel through `basecamp_api`;
  - plain domain names for role contracts (`settings.show`, `apps.install`), as intents already are;
  - `<role>.source` for contributions.
- **Format today:** one `.lidl` file per contract, under `contracts/` in the repo that provides it. Callers use typed wrappers, as backends already do with `intents_module`'s `intents.lidl`. On the new core, each file converts to its interface format.
- **Versions:** the version is part of the contract's name (`basecamp.api.settings.v1`). Adding a method or an optional field keeps the version. Removing or changing anything makes a new version, and the old one stays for one release.
- **Each contract states** its methods, its events (which say only what changed, rule 5), which roles may use it, and its errors.

### 6.2 Basecamp's API, split by role

`MainUIBackend`'s members split along the roles that use them:

| Contract | Used by | What's in it |
|---|---|---|
| `basecamp.api.frame` | Shell UI | sections, launcher apps, the visible app, loading and stopped apps, open or present an app, notices, overlay state |
| `basecamp.api.presenter` | Shell UI draws, kernel decides | choosers, install, upgrade, uninstall and unload confirmations, the install gate |
| `basecamp.api.settings` | Settings | the Dashboard, both inspectors, the download source; later Appearance (6.3) |
| `basecamp.api.home` | Home, Search | installed apps, recently closed apps; read-only catalog |
| `basecamp.api.activity` | Activity | pending requests, later notifications |
| *(kernel only)* | onboarding | first-run choice, download source at first run, storage state |

The shell UI reaches its parts in-process (`IShellHost` and `backend`); their contracts are written down so a replacement shell can use them later. Only `basecamp.api.settings` is built.

### 6.3 `basecamp.api.settings.v1` (built)

`contracts/basecamp_api_settings.lidl`, implemented by `SettingsService` (`app/SettingsService.h`), which Basecamp's own Settings page already uses as `backend.settings`.

- **Each method of the contract is a property or method of `SettingsService`, and each event a signal,** with the same names, parameters and types. `tests/settings_contract_test.cpp` fails when the two drift apart in either direction. Lists of rows cross the contract as JSON (`tstr`); in-process they are Qt models.
- **Reads:** the build (`buildVersion`, `portableBuild`, `buildCommits`), `userDirectory`, `repositoryManagement`, `protectedModules`, the Apps and Module Inspectors' lists (`apps`, `modules`), `loading`, `downloadSource`, and the downloader's answer to the last `setDownloadSource` (`downloadSourceAccepted`, `downloadSourceError`).
- **Actions,** each answering at once whether Basecamp took it: `openUserDirectory`, `loadApp`, `unloadApp`, `refreshApps`, `loadModule`, `unloadModule`, `refreshModules`, `refreshDownloadSource`, `setDownloadSource`.
  - `loadModule` and `unloadModule` refuse Basecamp's own modules (`protectedModules`: `package_manager`, `package_downloader`, `capability_module`, `intents_module`) and apps' backends.
  - Unloading something others need still asks the person first, in Basecamp's dialog.
- **Events,** none carrying data (rule 5; the contract test fails on one that does): `appsChanged`, `modulesChanged`, `loadingChanged`, `downloadSourceChanged`, `downloadSourceAnswered`.
- **Coming:** the themes (`themes`, `selectTheme`, `setDensity`, `removeTheme`), once the theme store lives in the host (section 13, decision 11).
- **Not in this contract,** by rule 9:
  - through confirmation intents, both still to add: adding a repository (`basecamp.repositories.confirm_add`), installing a theme (`basecamp.themes.install`, with Basecamp's file picker);
  - direct to the package modules, by Settings' own backend: repositories, trusted publishers, reading the download source;
  - direct to any module, under Settings' own name: the Module Inspector's method calls.

```mermaid
classDiagram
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
  SettingsService *-- SettingsHost : owns
  SettingsHost <|.. ManagerSettingsHost
  SettingsHost <|.. FakeHost
  ManagerSettingsHost ..> UIPluginManager
  ManagerSettingsHost ..> CoreModuleManager
  ManagerSettingsHost ..> PackageCoordinator
```

`SettingsService` holds the rules and is unit-tested against a fake host; `ManagerSettingsHost` only passes requests to the managers. `MainUIBackend` deletes the service before its managers on shutdown, because the managers still emit while Qt deletes them (children go in the order they were made).

### 6.4 Role contracts

These go through `intents_module`. The role table names the default provider, so no chooser appears.

| Contract | Offered by | Used by | Today |
|---|---|---|---|
| `settings.show {section}` | Settings | the kernel (`basecamp.settings.open`, `basecamp.repositories.manage`), any app | not yet: the shell answers those two intents itself (`ContentViews.qml`) |
| `apps.install {name, repo}`, `apps.search {query}` | App Manager | the kernel, Home, Search, any app | exists |
| `packages.install`, `packages.show` | Package Manager | the kernel, Home, any app | exists |
| `search.open {query}` | Search | the shell UI, any app | the welcome page's box |
| `activity.open {item}` | Activity | notifications, Home | — |

### 6.5 Contributions (later)

What any app may add to a role; the role app gathers it.

| Contract | Role | An app provides |
|---|---|---|
| `search.source` | Search | results for a query |
| `activity.source` | Activity | items, written into the activity **service**, not into the Activity app |
| `settings.page` | Settings | maybe a page of its own in Settings (open point 7) |

## 7. The role table

Today the role table is `app/interfaces/DefaultApps.h`: the slot, the app, the section it's shown as, the confirmations it may ask for, whether its backend may call the package modules, and the intents it answers by default. The plan is one file, read at build time, from which every rule is generated. A person's choice of app for a replaceable role is kept apart from it, by the kernel (decision 14). A sketch:

```json
{
  "settings": {
    "default_app": "settings_ui",
    "replaceable_by": "logos",
    "shown_as": "section",
    "uses": ["basecamp.api.settings.v1", "package_manager", "package_downloader"],
    "asks": ["basecamp.repositories.confirm_add", "basecamp.themes.install"],
    "offers": ["settings.show"]
  },
  "home": {
    "default_app": "home_ui",
    "replaceable_by": "user",
    "shown_as": "new_tab",
    "uses": ["basecamp.api.home.v1"],
    "asks": [],
    "offers": []
  }
}
```

| What it drives | Today's core | New core |
|---|---|---|
| Which app fills a role | `DefaultApps.h` rows | routing selection, set by the host |
| What it may call | `capability_module` rules plus `basecamp_api`'s check by contract | Capability Authority rules per contract |
| Which confirmations it may ask for | intent restrictions | the same, through `intents_module` |
| What it offers | intent default providers | routing selection for the role contract |
| Bundled-only | set-aside copies and reserved names (`BuiltInApps`) | instances the host declares |

## 8. How it works on today's core

### 8.1 Basecamp is the door

A role app's backend runs in its own process and can only call **modules**, through the core. Basecamp isn't a module. Two ways were considered:

- **A go-between module** in its own process, which Basecamp claims, copies its state into, and pulls requests from, as it does with `intents_module`. It works, but costs a process, a request loop and a copy of Basecamp's state.
- **Basecamp serves a module from inside its own process.** Simpler, and how the new core works. A spike on 2026-12-03 showed today's core allows it.

**Chosen: the second.** `basecamp_api` is registered inside Basecamp's process and carries all the contracts of Basecamp's API. `BasecampApiHost` (to build) registers it, checks each caller's role against the contract, and hands the call to the service for that part.

What the spike established, against Basecamp's master of the time:
- **An ordinary module in its own process can call it by name,** through the core.
- **Basecamp knows who is calling** (`{"kind":"module","name":"…"}`), which the role check needs.
- **`capability_module`'s rules apply:** a caller left out of the rule is refused before Basecamp's code runs; an unregistered provider is refused too.
- **Basecamp's own calls keep working.**

Its limits:
- **One such module.** Today's SDK gives a module inside a host no token store of its own (a known gap in `logos-plugin-qt`, about two lines to fix, only worth it if a second one is ever needed). So `basecamp_api` shares Basecamp's store, and all of Basecamp's API goes through this one door.
- **Calls arrive on Basecamp's main thread,** so methods answer at once; long work, such as loading a module, runs later and shows up as an event.
- **Rules come before tokens.** A token is cached once handed out, so the caller rules are registered at startup, before any app loads.
- **If `capability_module` crashes,** today's core doesn't restart it: access already handed out keeps working, new access to `basecamp_api` is refused until Basecamp registers it again with its *current* credential. Decided: left to the new core (decision 9).

Why Basecamp doesn't get a module backend like App Manager's: a `ui_qml` app's module backend, as generated today, answers only `view_endpoint` (and `deliver` for intent providers), on purpose, so it can't offer public methods to other modules.

### 8.2 The connections

```mermaid
flowchart LR
  SCR[Settings screen] -- private socket --> BE[settings_ui backend]
  BE -- intent --> INT[intents_module]
  BE -- module call --> PKG[package modules]
  BE -- module call, capability rule --> API
  subgraph BC[Basecamp process]
    API[basecamp_api<br/>role check by contract] --> SVC[SettingsService, later HomeService …]
    DLG[confirmation dialogs]
  end
  DLG -- claims, pulls requests, answers --> INT
```

| Between | How | Who decides |
|---|---|---|
| An app's screen ↔ its own backend | private socket | Basecamp: only that screen may connect |
| App backend → `basecamp_api` | module call through the core, into Basecamp's process | `capability_module` (only backends of roles that use Basecamp's API) plus `basecamp_api`'s check by contract |
| App backend → other modules | module call through the core | `capability_module`, from the role table |
| App backend → "whoever fills role X" | intent through `intents_module` | the role table names the default provider |
| App backend → "ask the person" | `confirm_*` intent → Basecamp's dialog | the role table names who may ask |

### 8.3 At startup

1. Basecamp starts the core, and the core starts `capability_module`.
2. Basecamp registers the caller rules before anything else loads: the package modules (as today), and `basecamp_api` for the backends of roles that use it.
3. Basecamp registers `basecamp_api` inside its own process and tells `capability_module` it exists.
4. `intents_module` loads; Basecamp claims it and sets who may ask for which confirmation and the default provider of each role contract.
5. Apps load. Each app backend may be called only by its own screen, Basecamp and `intents_module` (as today).

### 8.4 Flows

**Settings loads a module**
```
settings_ui backend ─call→ basecamp_api.loadModule("chat_module")
   capability_module: may this backend call basecamp_api?  yes
   basecamp_api: does the caller's role hold basecamp.api.settings?  yes
   SettingsService: not protected, not an app backend → Basecamp loads it → true
SettingsService → modulesChanged; Settings reads the list again
```

**Settings adds a repository**
```
settings_ui backend ─intent→ basecamp.repositories.confirm_add {url}
   intents_module: may the Settings role ask this?  yes
Basecamp draws the dialog → the person approves → answer
settings_ui backend → package_downloader.addRepository(url) itself
```

**Home installs an app** (Home holds no install power)
```
home_ui backend ─intent→ apps.install {name}
   default provider for apps.install = App Manager
app_manager_ui backend ─intent→ basecamp.packages.confirm_install
Basecamp draws the dialog → approved → App Manager installs
```

## 9. Today's core and the new core

| Concept | Today (glue we write) | New core |
|---|---|---|
| Contract | `.lidl` file + typed wrappers | interface contract (converted) |
| Basecamp provides its API | `basecamp_api`, inside Basecamp's process, one provider | a module in Basecamp's own process |
| Who may call | whole-module rule + our check by contract | Capability Authority, per contract and method |
| Events | counters only, data by checked call | scoped events; the counter pattern still works |
| Who fills a role | role table → `DefaultApps.h`, intent defaults | role table → routing selection and policy |
| Contributions | declared in `metadata.json`, listed by the kernel | implemented interfaces, discovery |
| A crashed module | stays down | restarted by the core |

**What the new core replaces:** the glue column, roughly a quarter of the work. **What stays:** the contracts (converted), the role table, the services' logic and the screens. The new core's draft specs are in logos-co/logos-lips#317.

## 10. What protects what

Each check, where it sits, and what it stops. A review of a change here starts from this table.

| Check | Where | Stops |
|---|---|---|
| **Caller rule on `basecamp_api`** | `capability_module`, registered by Basecamp at startup from the role table | any module whose role doesn't use Basecamp's API from calling it at all. Whole module today; per contract on the new core. |
| **Role check by contract** (to build) | `basecamp_api`, on every call, from the caller's identity | a role app using another role's part, such as App Manager calling Settings' part |
| **The service's own rules** | `SettingsService` (`protectedModules`, apps' backends) | even Settings loading or unloading Basecamp's own modules or an app's backend |
| **Bundled-only** | at load (`BuiltInApps`: copies elsewhere set aside, reserved names) | another package taking a Logos-only role (Settings, App Manager, Package Manager) by using its name |
| **The chosen app's signer** (decision 14, to build) | at load and on every call | a package with the same name taking a role the person gave to another app |
| **Confirmations** | `intents_module` and Basecamp's dialogs; which role may ask for which confirmation comes from the role table | a role app installing, trusting a key or adding a repository without the person; a role app asking for a confirmation its role may not ask for |
| **Each app backend's caller rule** | `PluginLoader::restrictBackendToView` | any module other than the app's own screen, Basecamp and `intents_module` calling an app's backend |
| **Package-module rules** | `capability_module`, from the role table (`callsPackageModules`) | roles without package power (Home, Search, Activity) reaching the package modules |
| **Events carry no data** (rule 5) | every contract; enforced for `basecamp.api.settings` by `settings_contract_test` | modules that may not call a contract learning its data from its events, which today's core delivers to every module |
| **Contracts every app may call live elsewhere** (decision 13) | design | opening `basecamp_api`, and with it Settings' part, to every module |

What a user-chosen role holds if it's hostile: only what its contract gives (no package power, no confirmations it may answer), and the person can reset it in safe mode.

## 11. How it's tested

| Layer | Test | Covers | For the next role |
|---|---|---|---|
| The service's logic | `tests/settings_service_test.cpp`, against a fake host | actions reach Basecamp, refusals, the lists, loading, the download source's answer, the host living as long as the service | a `HomeService` test against a fake `HomeHost` |
| Contract and service | `tests/settings_contract_test.cpp` | names, parameters, types and events, both ways; events carry no data | the same test for the new contract; make it a shared helper when the second one comes |
| The door (step 3, to build) | a fixture app holding the role | it gets in; a module outside the caller rule is refused by `capability_module`; a module inside it but without the role is refused by the role check | a row in the same test |
| Basecamp's own page, through the service | the UI suite (`tests/ui-tests.mjs`, `.#integration-test`), the lifecycle suite, the doctests | the real app, through `backend.settings` | hooks through `backend.home` |
| The shell without Basecamp | `shell-preview` (`FixtureSettings` stands in for the service) | the shell's QML runs against the same surface | a `FixtureHome` |

The lifecycle suite runs nightly, not on PRs. When a change renames something it reads, run it on the branch: `gh workflow run nightly.yml --ref <branch>`.

A new rule should come with a test that fails without it. For this work, each rule was also broken on purpose to check a test caught it.

## 12. Changing a contract

1. **Change the `.lidl` file first** (rule 1). Methods return a type; events take no parameters.
2. **Make the service match:** a property for each read, a `Q_INVOKABLE` for each action (returning whether Basecamp took it), a signal for each event. The contract test fails until the two agree.
3. **Mind the version.** Until something serves the contract, change it freely: `basecamp.api.settings.v1` is served from step 3 on. After that, adding a method or an optional field keeps the version; removing or changing anything means a new file and version, and the old one stays for one release.
4. **Keep the shell preview building:** mirror the change in `shell-preview`'s fixture (`FixtureSettings`).
5. **Rename what reads it:** `tests/*.mjs` and `doctests/` read `backend.settings.*`. Search for the old name, including names built into strings (`backend("name")`), and run the lifecycle suite (section 11).
6. **Update section 6.3 of this document.**

## 13. Decisions

| # | Date | Decision | Why |
|---|---|---|---|
| 1 | 2026-12-02 | Settings becomes the app `settings_ui`, repo `logos-settings-ui`. | — |
| 2 | 2026-12-02 | The Module and Apps Inspectors move into the Settings app as they are; a developer mode with a warning comes later. | Moving them is cheap; a separate developer-tools app needs developer mode first. |
| 3 | 2026-12-02 | Settings' backend calls the package modules itself (repositories, trusted publishers, the download source), after Basecamp's confirmation where one is needed. | The work belongs with the app that does it; Basecamp keeps only consent. It's safe because only the copy Basecamp bundles may hold the Settings role. |
| 4 | 2026-12-03 | App Manager and Package Manager keep calling the package modules themselves. | Routing installs through Basecamp would bring the install code back into Basecamp. The new core's per-method grants solve the remaining exposure more cleanly. |
| 5 | 2026-12-03 | Build now, on today's core, in the new core's shape. | The new core's date isn't known. Only the glue changes when it lands. |
| 6 | 2026-12-03 | Basecamp's API is `basecamp_api`, its contracts `basecamp.api.<part>.v1`; "shell" means only the replaceable shell UI. | Keeps the API apart from the shell that someone may replace. |
| 7 | 2026-12-03 | `basecamp_api` runs inside Basecamp's process (8.1). | No extra process, no request loop, no copy of state; matches the new core. |
| 8 | 2026-12-03 | One route per kind of action (rule 9). | Two routes to the same thing let one be used to get around the other's checks. |
| 9 | 2026-12-03 | Restarting crashed modules is the core's job, not Basecamp's (logos-basecamp#616, closed). | The new core restarts modules and keeps capability rules across restarts; a stopgap in Basecamp would be thrown away. |
| 10 | 2026-12-03 | Only Home, Search, Activity and the shell UI are replaceable by users. | They hold no power (section 5). |
| 11 | 2026-12-03 | The theme store moves into the host as a shared design-system library before Settings needs themes; no host-to-shell theme interface in the meantime. | `Logos.Theme` is a static library with a singleton `ThemeStore`, linked only by `main_ui`. Linking it into the host too would make two stores in one process. A shared library gives one store, owned by the host, which also survives a swapped shell. |
| 12 | 2026-12-03 | Step one carves Settings' part out of `MainUIBackend` (`SettingsService`) before any app exists, and Basecamp's own Settings page switches onto it. | The contract is then tested by a real user, inside Basecamp, before anything crosses a process boundary. |
| 13 | 2026-12-08 | **Contracts that every app may call live in a service module of their own, never in `basecamp_api`.** `basecamp_api`'s caller rule only ever lists the backends of roles that use Basecamp's API. Notifications are the first case: an activity module, open to every module for posting, that stamps each item with its real caller (never a name from the item), keeps text plain, limits how much one app may post, and holds the history; Basecamp posts its own notices there too. | `basecamp_api` is the only door into Basecamp (8.1). Opening it to every module would leave Settings' part guarded by Basecamp's own check alone. The history is state, so it belongs in a service (rule 6). |
| 14 | 2026-12-08 | **A person's choice of app for a replaceable role is stored by the kernel, as the app's name and its signer.** The role table keeps the default and what the role may do; the choice only says who fills it. Choosing goes through a kernel confirmation. The choice holds while the running copy has that name and is signed by that signer: an update from the same signer keeps it; a different signer or no valid signature falls back to the default app and the person is asked again. Safe mode resets every choice. | Default apps are protected by being bundled. A replaceable role can only be protected by who signed it: a name alone would let any package with that name in. |
| 15 | 2026-12-08 | **How a contract's lists are read depends on their size.** Small lists (tens of rows, as in Settings): the whole list, and an event per list. Big lists (the catalog, for Home and Search): only the fields the role shows, and a read of one item for more. Lists that only grow (activity history): read from a cursor, `items(after, limit)` returning the items and the next cursor, with an event that carries nothing, after which the reader reads on from its last cursor; the service keeps a bounded history. | Events carry no data (rule 5), so every change means a read. Calls into `basecamp_api` run on Basecamp's main thread (8.1), so a big read stalls Basecamp's window. |

## 14. Built so far, and what's next

| Step | | State |
|---|---|---|
| 1 | Spikes: Basecamp serves a module in-process; what a crashed `capability_module` does | done |
| 2 | `SettingsService` and `basecamp.api.settings.v1`; Basecamp's Settings page uses it | done (#628) |
| 3 | `BasecampApiHost`: serve `basecamp_api`, register the caller rule, check each caller's role by contract; a `settings` row in the role table; a test where a Settings fixture gets in and other callers are refused | next |
| — | The theme store in the host (decision 11) | before step 4 |
| 4 | `logos-settings-ui`: the Settings screens and a backend that uses `basecamp_api`, the package modules and intents | |
| 5 | Basecamp drops its own Settings page; repositories, trusted publishers and the inspector's calls leave `MainUIBackend` | |

Home, Search and Activity then follow the same steps, each adding one contract and one row.

## 15. Known limitations and open points

**In what's built:**
- **The Apps Inspector's `loading` ends on any change to the app list,** not on the answer to the refresh that started it, so a failed refresh can show an empty list with no error. The Settings app's cross-process refresh needs each answer matched to its request anyway; fix it there.
- **Every 2 s stats tick rebuilds the whole module list,** even with the inspector closed. Stats should arrive as their own update that patches CPU and memory.
- **The module rows are built in `ManagerSettingsHost`,** outside what the unit test covers.

**Before Home, Search or Activity move** (decisions 13–15 set the direction):
- **How Search reaches other apps' results** (`search.source`). App backends accept calls only from their own screen, Basecamp and `intents_module`, so something must pass the query on: Basecamp, `intents_module`, or a search service (decision 13).
- **Where a person picks an app for a role** (decision 14): in Settings, through a kernel confirmation, and what the person sees when a signer changes.
- **What a replaceable role may see.** Whatever `basecamp.api.home` returns goes to third-party code: only what Home shows, no trust details or file paths.

**Open questions:**
1. **Catalog reads for Home and Search** without package-module access: a read-only `basecamp.api.catalog`, or part of `basecamp.api.home`?
2. **Who draws confirmations once the shell is replaceable:** the kernel in its own layer above any shell, or the shell?
3. **The activity model** (epic #543): what apps publish, which service stores it, whether content may be private.
4. **Contract format on the new core:** how `.lidl` files convert to its interface format.
5. **For the core team:** can app backends implement interface contracts? Can the host choose which app provides a contract, per user?
6. **Developer mode:** when the inspectors leave Settings for a role of their own.
7. **Settings pages from apps,** or does each app keep its settings inside itself?
