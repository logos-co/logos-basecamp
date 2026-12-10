// srcdeps: AppsModel.cpp InstallEnums.cpp
// libdeps: basecamp_installer_model
//
// Unit tests for AppsModel's per-row install-status compute. Built and
// driven the same way the sandbox-test is — plain QtTest, standalone
// CMakeLists in this directory, run via `nix build .#unit-tests`. No
// logos-test-framework dependency: AppsModel is a pure Qt model, not a
// Logos module.
//
// What's tested: recomputeInstallStatus + markInstalled + setMissingDeps
// + replaceCatalog via the public model API. No IPC, no display, no
// PackageCoordinator. Run locally:
//
//   nix build .#unit-tests -L

#include "AppsModel.h"
#include "InstallEnums.h"

#include <QtTest/QtTest>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

namespace {

// ── DSL: small builders so each test reads like its scenario ──────────────

QVariantMap makeDep(const QString& name, const QString& version = {})
{
    QVariantMap d;
    d.insert(QStringLiteral("name"), name);
    if (!version.isEmpty()) d.insert(QStringLiteral("version"), version);
    return d;
}

// Shape returned by package_manager.getInstalledPackages() — matches the
// InstalledPackage JSON in logos-package-manager. Only the fields
// mergeLocalOnlyInstalled reads are populated here.
QVariantMap makeInstalledPackage(const QString& name,
                                 const QString& version,
                                 const QString& rootHash,
                                 const QString& category = {},
                                 const QString& installType = QStringLiteral("user"),
                                 const QString& manifestVersion = {})
{
    QVariantMap hashes;
    hashes.insert(QStringLiteral("root"), rootHash);

    QVariantMap pkg;
    pkg.insert(QStringLiteral("name"),        name);
    pkg.insert(QStringLiteral("version"),     version);
    pkg.insert(QStringLiteral("hashes"),      hashes);
    pkg.insert(QStringLiteral("installType"), installType);
    if (!category.isEmpty())
        pkg.insert(QStringLiteral("category"), category);
    if (!manifestVersion.isEmpty())
        pkg.insert(QStringLiteral("manifestVersion"), manifestVersion);
    return pkg;
}

QVariantMap makeCatalogRow(const QString& repo,
                           const QString& name,
                           const QString& version,
                           const QString& rootHash,
                           const QVariantList& deps = {})
{
    // Matches the real catalog index shape used by logos-modules-release
    // (see https://raw.githubusercontent.com/dlipicar/logos-modules-release/
    // refs/heads/main/logos-repo.json → indexUrl). Version lives INSIDE
    // manifest, rootHash sits at the top of the version entry. Earlier
    // tests put `version` at the top of the version entry which let
    // AppsModel's version-in-manifest read miss silently — the prod
    // bug we're now catching.
    QVariantMap manifest;
    manifest.insert(QStringLiteral("version"),      version);
    manifest.insert(QStringLiteral("dependencies"), deps);

    QVariantMap versionEntry;
    versionEntry.insert(QStringLiteral("rootHash"), rootHash);
    versionEntry.insert(QStringLiteral("manifest"), manifest);

    QVariantMap row;
    row.insert(QStringLiteral("name"),          name);
    row.insert(QStringLiteral("repositoryUrl"), repo);
    row.insert(QStringLiteral("versions"),
               QVariantList{versionEntry});
    return row;
}

// A catalog row whose newest version publishes exactly `variants` in its
// manifest's `main` map — the availability input.
QVariantMap variantRow(const QString& repo,
                       const QString& name,
                       const QStringList& variants)
{
    QVariantMap mainMap;
    for (const QString& v : variants)
        mainMap.insert(v, QStringLiteral("lib/entry.so"));

    QVariantMap manifest;
    manifest.insert(QStringLiteral("version"), QStringLiteral("1.0"));
    manifest.insert(QStringLiteral("main"),    mainMap);

    QVariantMap versionEntry;
    versionEntry.insert(QStringLiteral("rootHash"), QStringLiteral("H"));
    versionEntry.insert(QStringLiteral("manifest"), manifest);

    QVariantMap row;
    row.insert(QStringLiteral("name"),          name);
    row.insert(QStringLiteral("repositoryUrl"), repo);
    row.insert(QStringLiteral("versions"),      QVariantList{versionEntry});
    return row;
}

void setManifestType(QVariantMap& row, const QString& type)
{
    QVariantList versions = row.value(QStringLiteral("versions")).toList();
    QVariantMap entry = versions.first().toMap();
    QVariantMap manifest = entry.value(QStringLiteral("manifest")).toMap();
    manifest.insert(QStringLiteral("type"), type);
    entry.insert(QStringLiteral("manifest"), manifest);
    versions[0] = entry;
    row.insert(QStringLiteral("versions"), versions);
}

// `row` with an older release after its newest.
void appendRelease(QVariantMap& row, const QString& version, const QVariantList& deps = {})
{
    QVariantMap manifest{{QStringLiteral("version"), version}, {QStringLiteral("dependencies"), deps}};
    QVariantList versions = row.value(QStringLiteral("versions")).toList();
    versions.append(QVariantMap{{QStringLiteral("rootHash"), QStringLiteral("H_") + version},
                                {QStringLiteral("manifest"), manifest}});
    row.insert(QStringLiteral("versions"), versions);
}

// A module Basecamp ships, as getInstalledPackages() lists it.
QVariantMap embedded(const QString& name)
{
    return makeInstalledPackage(name, "1.0.0", "H_" + name, {}, QStringLiteral("embedded"));
}

// Whether a dataChanged a spy caught named `role`.
bool toldOf(const QSignalSpy& spy, int role)
{
    for (const QList<QVariant>& args : spy)
        if (args.value(2).value<QList<int>>().contains(role)) return true;
    return false;
}

// Read an availability role for `name` through the public role API.
QVariant availabilityRole(const AppsModel& model,
                          const QString& name,
                          const QByteArray& roleName)
{
    int wanted = -1, nameRole = -1;
    const auto& roles = model.roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        if (it.value() == roleName)  wanted = it.key();
        if (it.value() == "name")    nameRole = it.key();
    }
    if (wanted < 0 || nameRole < 0) return {};
    for (int i = 0; i < model.rowCount(); ++i) {
        const QModelIndex idx = model.index(i, 0);
        if (model.data(idx, nameRole).toString() == name)
            return model.data(idx, wanted);
    }
    return {};
}

bool availableOf(const AppsModel& model, const QString& name)
{
    return availabilityRole(model, name, "hasInstallableVersion").toBool();
}

int reasonOf(const AppsModel& model, const QString& name)
{
    return availabilityRole(model, name, "notAvailableReason").toInt();
}

// Read InstallStatus for a (name, repo) row through the public role API.
// The legacy runtime's model: it offers version changes. The model itself starts with them off
// (Fable's F2), so every case written for the legacy profile turns them on first.
struct LegacyAppsModel : AppsModel {
    LegacyAppsModel() { setVersionChangesOffered(true); }
};

InstallStatus::Value statusOf(const AppsModel& model,
                                  const QString& name,
                                  const QString& repo)
{
    int statusRole = -1, nameRole = -1, repoRole = -1;
    const auto& roles = model.roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        if      (it.value() == "installStatus")  statusRole = it.key();
        else if (it.value() == "name")           nameRole   = it.key();
        else if (it.value() == "repositoryUrl")  repoRole   = it.key();
    }
    Q_ASSERT(statusRole >= 0 && nameRole >= 0 && repoRole >= 0);

    const int n = model.rowCount();
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = model.index(i);
        if (model.data(idx, nameRole).toString() != name) continue;
        if (model.data(idx, repoRole).toString() != repo) continue;
        return static_cast<InstallStatus::Value>(
            model.data(idx, statusRole).toInt());
    }
    qFatal("statusOf: row not found for (%s, %s)",
           qPrintable(name), qPrintable(repo));
    return InstallStatus::NotInstalled;
}

// Read iconUrl for a (name, repo) row through the public role API.
QString iconUrlOf(const AppsModel& model,
                  const QString& name,
                  const QString& repo)
{
    int iconRole = -1, nameRole = -1, repoRole = -1;
    const auto& roles = model.roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        if      (it.value() == "iconUrl")        iconRole = it.key();
        else if (it.value() == "name")           nameRole = it.key();
        else if (it.value() == "repositoryUrl")  repoRole = it.key();
    }
    Q_ASSERT(iconRole >= 0 && nameRole >= 0 && repoRole >= 0);

    const int n = model.rowCount();
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = model.index(i);
        if (model.data(idx, nameRole).toString() != name) continue;
        if (model.data(idx, repoRole).toString() != repo) continue;
        return model.data(idx, iconRole).toString();
    }
    qFatal("iconUrlOf: row not found for (%s, %s)",
           qPrintable(name), qPrintable(repo));
    return {};
}

} // namespace

class AppsModelTest : public QObject {
    Q_OBJECT

private slots:
    // ── Fresh state ─────────────────────────────────────────────────────
    void notInstalledByDefault()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui"),
        });
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::NotInstalled);
    }

    // ── Single repo, identity & version ─────────────────────────────────
    void singleRepoInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_ui");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
    }

    void singleRepoUpgradeAvailable()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "2.0", "H_v2"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_v1");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::UpgradeAvailable);
    }

    void singleRepoDowngradeAvailable()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_v1"),
        });
        model.markInstalled("wallet_ui", "2.0", "H_v2");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::DowngradeAvailable);
    }

    // The owner's "7 yes": under Logos Core no version change is offered until its work (b) keeps
    // an app's data across one. An upgrade and a downgrade show as installed, with no update; a
    // different build at the same version still shows (a reinstall changes no version). Planted
    // control: the same rows with version changes on, before and after.
    void versionChangesOffNoUpgradeOrDowngradeIsShown()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "2.0", "H_v2"),
            makeCatalogRow("repo1", "chat_ui", "1.0", "H_c1"),
            makeCatalogRow("repo1", "notes_ui", "1.0", "H_n1"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_v1");
        model.markInstalled("chat_ui", "2.0", "H_c2");
        model.markInstalled("notes_ui", "1.0", "H_otherBuild");
        auto hasUpdate = [&](const QString& name) {
            int role = -1, nameRole = -1;
            const auto roles = model.roleNames();
            for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
                if (it.value() == "hasUpdate") role = it.key();
                if (it.value() == "name") nameRole = it.key();
            }
            for (int i = 0; i < model.rowCount(); ++i)
                if (model.data(model.index(i), nameRole).toString() == name)
                    return model.data(model.index(i), role).toBool();
            return false;
        };
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"), InstallStatus::UpgradeAvailable);
        QCOMPARE(statusOf(model, "chat_ui", "repo1"), InstallStatus::DowngradeAvailable);
        QVERIFY(hasUpdate("wallet_ui"));

        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        model.setVersionChangesOffered(false);
        QVERIFY(!changed.isEmpty());
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"), InstallStatus::Installed);
        QCOMPARE(statusOf(model, "chat_ui", "repo1"), InstallStatus::Installed);
        QVERIFY(!hasUpdate("wallet_ui"));
        QCOMPARE(statusOf(model, "notes_ui", "repo1"), InstallStatus::DifferentHash);
        // A release that arrives while they are off is not offered either.
        model.markInstalled("wallet_ui", "0.9", "H_v09");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"), InstallStatus::Installed);

        model.setVersionChangesOffered(true);
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"), InstallStatus::UpgradeAvailable);
        QCOMPARE(statusOf(model, "chat_ui", "repo1"), InstallStatus::DowngradeAvailable);
    }

    // Fable's F2: a model nobody switched offers no version change, so a Basecamp whose intents_module
    // was never claimed cannot offer one. Planted control: the legacy runtime's model, with the same
    // rows, does.
    void aModelNobodySwitchedOffersNoVersionChange()
    {
        for (const bool legacy : {false, true}) {
            std::unique_ptr<AppsModel> model = legacy ? std::make_unique<LegacyAppsModel>()
                                                      : std::make_unique<AppsModel>();
            model->replaceCatalog({
                makeCatalogRow("repo1", "wallet_ui", "2.0", "H_v2"),
                makeCatalogRow("repo1", "chat_ui", "1.0", "H_c1"),
            });
            model->markInstalled("wallet_ui", "1.0", "H_v1");
            model->markInstalled("chat_ui", "2.0", "H_c2");
            QCOMPARE(model->versionChangesOffered(), legacy);
            QCOMPARE(statusOf(*model, "wallet_ui", "repo1"),
                     legacy ? InstallStatus::UpgradeAvailable : InstallStatus::Installed);
            QCOMPARE(statusOf(*model, "chat_ui", "repo1"),
                     legacy ? InstallStatus::DowngradeAvailable : InstallStatus::Installed);
        }
    }

    void singleRepoDifferentHash_topLevel()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_repo1"),
        });
        // Same version, different binary.
        model.markInstalled("wallet_ui", "1.0", "H_otherBuild");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::DifferentHash);
    }

    // ── Multi-repo: identical builds → both Installed ───────────────────
    void twoReposSameHash_bothInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_shared"),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H_shared"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_shared");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::Installed);
    }

    // ── Multi-repo: different top-level hash ────────────────────────────
    void twoReposDifferentTopLevelHash()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H1"),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H2"),
        });
        model.markInstalled("wallet_ui", "1.0", "H1");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::DifferentHash);
    }

    // ── Multi-repo: same top-level, different dep hash ──────────────────
    // The reported bug: wallet_ui shared between repos, wallet_modules
    // differs. Installing from repo1 must mark repo2's tile Reinstall.
    void twoReposDifferentDepHash()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui_shared",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H_ui_shared",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo1", "wallet_modules", "1.0", "H_mods_repo1"),
            makeCatalogRow("repo2", "wallet_modules", "1.0", "H_mods_repo2"),
        });
        model.markInstalled("wallet_ui",      "1.0", "H_ui_shared");
        model.markInstalled("wallet_modules", "1.0", "H_mods_repo1");

        QCOMPARE(statusOf(model, "wallet_ui",      "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_ui",      "repo2"),
                 InstallStatus::DifferentHash);
        QCOMPARE(statusOf(model, "wallet_modules", "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_modules", "repo2"),
                 InstallStatus::DifferentHash);
    }

    // ── A dependency's state propagates to the parent's ACTION ──────────
    //
    // recomputeInstallStatus ends by looking at dependencies, and that status
    // becomes the Add Application dialog's primary button verb. It therefore
    // has to say WHICH action would fix things, not merely that something is
    // wrong. The bug these pin: an outdated dependency reported DifferentHash,
    // so the button offered "Reinstall" — which reinstalls the parent at the
    // same version and leaves the dependency exactly as it was. Observed with
    // Radicle: app row v0.2.3 INSTALLED, module row v0.2.3 UPGRADE, footer
    // "1 out of 2 ... have become outdated", button "Reinstall".
    //
    // The parent's OWN state always wins — these only apply once its version
    // and hash both match the catalog.

    // Dependency on an older build → the fix is an update, not a reinstall.
    void outdatedDependencyMakesParentUpgradeable()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "radicle", "0.2.3", "H_radicle_023",
                           { makeDep("radicle_module") }),
            makeCatalogRow("repo1", "radicle_module", "0.2.3", "H_mod_023"),
        });
        model.markInstalled("radicle", "0.2.3", "H_radicle_023");
        model.markInstalled("radicle_module", "0.2.2", "H_mod_022");

        QCOMPARE(statusOf(model, "radicle_module", "repo1"),
                 InstallStatus::UpgradeAvailable);
        QCOMPARE(statusOf(model, "radicle", "repo1"),
                 InstallStatus::UpgradeAvailable);
    }

    // The app's range holds the dependency back: installing it changes
    // nothing, so it isn't an update. It was one for good while the newest
    // release was what counted.
    void dependencyHeldBackByItsRangeLeavesParentInstalled()
    {
        LegacyAppsModel model;
        QVariantMap lez = makeCatalogRow("repo1", "lez_core", "0.5.1", "H_051");
        QVariantList versions = lez.value("versions").toList();
        versions.append(makeCatalogRow("repo1", "lez_core", "0.4.3", "H_043").value("versions").toList().first());
        lez.insert("versions", versions);
        model.replaceCatalog({
            makeCatalogRow("repo1", "token_ui", "1.0.0", "H_ui", { makeDep("lez_core", "0.4.3") }),
            lez,
        });
        model.markInstalled("token_ui", "1.0.0", "H_ui");
        model.markInstalled("lez_core", "0.4.3", "H_043");
        QCOMPARE(statusOf(model, "lez_core", "repo1"), InstallStatus::UpgradeAvailable);
        QCOMPARE(statusOf(model, "token_ui", "repo1"), InstallStatus::Installed);

        // The range's newest is what counts, hash included.
        model.markInstalled("lez_core", "0.4.3", "H_043_TAMPERED");
        QCOMPARE(statusOf(model, "token_ui", "repo1"), InstallStatus::DifferentHash);
    }

    // Dependency ahead of the catalog → downgrade, mirroring the parent's own
    // newer-version case.
    void newerDependencyMakesParentDowngradeable()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "radicle", "0.2.3", "H_radicle_023",
                           { makeDep("radicle_module") }),
            makeCatalogRow("repo1", "radicle_module", "0.2.3", "H_mod_023"),
        });
        model.markInstalled("radicle", "0.2.3", "H_radicle_023");
        model.markInstalled("radicle_module", "0.3.0", "H_mod_030");

        QCOMPARE(statusOf(model, "radicle_module", "repo1"),
                 InstallStatus::DowngradeAvailable);
        QCOMPARE(statusOf(model, "radicle", "repo1"),
                 InstallStatus::DowngradeAvailable);
    }

    // Dependency at the RIGHT version but the wrong payload — corruption, or a
    // rebuild under the same tag. Reinstall is genuinely the fix here, and this
    // is the one case the old blanket DifferentHash got right.
    void corruptDependencyKeepsParentReinstallable()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "radicle", "0.2.3", "H_radicle_023",
                           { makeDep("radicle_module") }),
            makeCatalogRow("repo1", "radicle_module", "0.2.3", "H_mod_023"),
        });
        model.markInstalled("radicle", "0.2.3", "H_radicle_023");
        model.markInstalled("radicle_module", "0.2.3", "H_mod_TAMPERED");

        QCOMPARE(statusOf(model, "radicle_module", "repo1"),
                 InstallStatus::DifferentHash);
        QCOMPARE(statusOf(model, "radicle", "repo1"),
                 InstallStatus::DifferentHash);
    }

    // Everything current → nothing to offer but Launch.
    void healthyDependencyLeavesParentInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "radicle", "0.2.3", "H_radicle_023",
                           { makeDep("radicle_module") }),
            makeCatalogRow("repo1", "radicle_module", "0.2.3", "H_mod_023"),
        });
        model.markInstalled("radicle", "0.2.3", "H_radicle_023");
        model.markInstalled("radicle_module", "0.2.3", "H_mod_023");

        QCOMPARE(statusOf(model, "radicle", "repo1"), InstallStatus::Installed);
    }

    // Worst-wins across several dependencies: corruption outranks a version
    // change, because no version change repairs a bad payload.
    void worstDependencyStateWins()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "radicle", "0.2.3", "H_radicle_023",
                           { makeDep("mod_old"), makeDep("mod_broken") }),
            makeCatalogRow("repo1", "mod_old",    "0.2.3", "H_old_023"),
            makeCatalogRow("repo1", "mod_broken", "0.2.3", "H_broken_023"),
        });
        model.markInstalled("radicle", "0.2.3", "H_radicle_023");
        model.markInstalled("mod_old",    "0.2.2", "H_old_022");        // upgrade
        model.markInstalled("mod_broken", "0.2.3", "H_broken_TAMPERED"); // reinstall

        QCOMPARE(statusOf(model, "radicle", "repo1"),
                 InstallStatus::DifferentHash);
    }

    // The parent's own state is decided before dependencies are consulted, so
    // a dependency can never mask a problem with the package itself.
    void parentOwnStateOutranksItsDependencies()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "radicle", "0.2.3", "H_radicle_023",
                           { makeDep("radicle_module") }),
            makeCatalogRow("repo1", "radicle_module", "0.2.3", "H_mod_023"),
        });
        // Parent itself is behind; dependency is merely corrupt.
        model.markInstalled("radicle", "0.2.2", "H_radicle_022");
        model.markInstalled("radicle_module", "0.2.3", "H_mod_TAMPERED");

        QCOMPARE(statusOf(model, "radicle", "repo1"),
                 InstallStatus::UpgradeAvailable);
    }

    // ── Partial install (deps missing) ──────────────────────────────────
    void missingDepsForcesNotInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo1", "wallet_modules", "1.0", "H_mods_repo1"),
            makeCatalogRow("repo2", "wallet_modules", "1.0", "H_mods_repo2"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_ui");
        model.setMissingDeps("wallet_ui", { "wallet_modules" });

        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::NotInstalled);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::NotInstalled);
    }

    // ── markInstalled cascades to dependents ────────────────────────────
    void markInstalledCascadesToDependents()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo1", "wallet_modules", "1.0", "H_mods_repo1"),
            makeCatalogRow("repo2", "wallet_modules", "1.0", "H_mods_repo2"),
        });
        model.markInstalled("wallet_ui",      "1.0", "H_ui");
        model.markInstalled("wallet_modules", "1.0", "H_mods_repo1");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::DifferentHash);

        // Swap wallet_modules to repo2's hash.
        model.markInstalled("wallet_modules", "1.0", "H_mods_repo2");

        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::DifferentHash);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_modules", "repo1"),
                 InstallStatus::DifferentHash);
        QCOMPARE(statusOf(model, "wallet_modules", "repo2"),
                 InstallStatus::Installed);
    }

    // ── Uninstall ───────────────────────────────────────────────────────
    void uninstallReturnsToNotInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui"),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H_ui"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_ui");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);

        model.markInstalled("wallet_ui", "", "");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::NotInstalled);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::NotInstalled);
    }

    // ── Resolver-fallback: dep only in one repo ─────────────────────────
    void resolverFallbackDepNotInThisRepo()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo1", "wallet_modules", "1.0", "H_mods"),
        });
        model.markInstalled("wallet_ui",      "1.0", "H_ui");
        model.markInstalled("wallet_modules", "1.0", "H_mods");

        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
        // repo2 doesn't publish wallet_modules — can't compare hashes; top-
        // level matches, so we don't downgrade.
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::Installed);
    }

    // ── Regression: version lives in manifest.version, not at the top ─
    // Previously AppsModel read versions[i].version, which is empty for the
    // real catalog shape (the index puts version inside manifest). That
    // made latestVersion = "" → recomputeInstallStatus's best-effort branch
    // returned Installed for every row regardless of state, skipping
    // version/hash/dep checks entirely. This test constructs a row by hand
    // (no helper) with version ONLY in manifest, then asserts the model
    // picks it up — older installedVersion ⇒ UpgradeAvailable, only
    // reachable when latestVersion is non-empty.
    void versionReadFromManifestNotTopLevel()
    {
        QVariantMap manifest;
        manifest.insert(QStringLiteral("version"), "1.0.0");
        manifest.insert(QStringLiteral("dependencies"), QVariantList{});

        QVariantMap versionEntry;
        // Deliberately omit top-level "version" — that's how the real index
        // looks. rootHash sits at the top of the version entry.
        versionEntry.insert(QStringLiteral("rootHash"), "H_v1");
        versionEntry.insert(QStringLiteral("manifest"), manifest);

        QVariantMap row;
        row.insert(QStringLiteral("name"),          "wallet_ui");
        row.insert(QStringLiteral("repositoryUrl"), "repo1");
        row.insert(QStringLiteral("versions"), QVariantList{versionEntry});

        LegacyAppsModel model;
        model.replaceCatalog({ row });

        // Installed at older version. With the bug, latestVersion was ""
        // so the compute returned Installed (best-effort). With the fix,
        // latestVersion="1.0.0", installedVersion="0.9.0" → UpgradeAvailable.
        model.markInstalled("wallet_ui", "0.9.0", "H_v0");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::UpgradeAvailable);

        // Same version, different hash → DifferentHash. Same story —
        // unreachable with the bug because the function bailed before
        // the hash check.
        model.markInstalled("wallet_ui", "1.0.0", "H_otherBuild");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::DifferentHash);
    }

    // ── End-to-end: actual logos-modules-release shape ─────────────────
    // Pins the exact (repo, package) layout the field hit — two repos
    // each publishing wallet_ui (depends on wallet_module) at the same
    // version but DIFFERENT root hashes. Installing repo1's binaries
    // must leave repo2's tile in DifferentHash. The row data here mirrors
    // (key-for-key) the JSON shape served by
    // https://raw.githubusercontent.com/dlipicar/logos-modules-release/
    // refs/heads/main/logos-repo.json → indexUrl, so any future schema
    // drift surfaces here first.
    void realCatalogShape_walletAcrossTwoRepos()
    {
        auto makeRealShape = [](const QString& repo,
                                const QString& name,
                                const QString& version,
                                const QString& rootHash,
                                const QVariantList& deps) {
            QVariantMap manifest;
            manifest.insert(QStringLiteral("version"),      version);
            manifest.insert(QStringLiteral("dependencies"), deps);
            // The real index also nests hashes here under
            // manifest.hashes.root — same value as the top-level rootHash.
            QVariantMap hashes;
            hashes.insert(QStringLiteral("root"), rootHash);
            manifest.insert(QStringLiteral("hashes"), hashes);

            QVariantMap versionEntry;
            versionEntry.insert(QStringLiteral("rootHash"),    rootHash);
            versionEntry.insert(QStringLiteral("releasedAt"),  "2025-01-01");
            versionEntry.insert(QStringLiteral("size"),        QVariant::fromValue<qlonglong>(123456));
            versionEntry.insert(QStringLiteral("url"),         "https://example/pkg.lgx");
            versionEntry.insert(QStringLiteral("sha256"),      rootHash);
            versionEntry.insert(QStringLiteral("manifest"),    manifest);

            QVariantMap row;
            row.insert(QStringLiteral("name"),          name);
            row.insert(QStringLiteral("repositoryUrl"), repo);
            row.insert(QStringLiteral("description"),   "");
            row.insert(QStringLiteral("type"),          name.endsWith("_ui") ? "ui_qml" : "core");
            row.insert(QStringLiteral("category"),      "");
            row.insert(QStringLiteral("versions"),      QVariantList{ versionEntry });
            return row;
        };

        LegacyAppsModel model;
        model.replaceCatalog({
            // repo1's wallet_ui depends on wallet_module — strings, like
            // the real manifest uses (["wallet_module"]).
            makeRealShape("repo1", "wallet_ui", "1.0.0",
                          "831f345bd9c9bc1b204be74b2b4b9b7f0b306aa0663662f15e18cd2244a78854",
                          QVariantList{ QVariant("wallet_module") }),
            makeRealShape("repo1", "wallet_module", "1.0.1",
                          "cf2f3db583f3ba9e60893ce8898d2400e769583166df00b1d90e032351f7033f",
                          QVariantList{}),
            // repo2 publishes the same packages but at different hashes
            // (the multi-repo case the user reported).
            makeRealShape("repo2", "wallet_ui", "1.0.0",
                          "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
                          QVariantList{ QVariant("wallet_module") }),
            makeRealShape("repo2", "wallet_module", "1.0.1",
                          "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB",
                          QVariantList{}),
        });

        // User installs the wallet from repo1.
        model.markInstalled("wallet_ui", "1.0.0",
            "831f345bd9c9bc1b204be74b2b4b9b7f0b306aa0663662f15e18cd2244a78854");
        model.markInstalled("wallet_module", "1.0.1",
            "cf2f3db583f3ba9e60893ce8898d2400e769583166df00b1d90e032351f7033f");

        QCOMPARE(statusOf(model, "wallet_ui",     "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_module", "repo1"),
                 InstallStatus::Installed);
        // The bug we just fixed: this row was returning Installed in
        // production because latestVersion read empty and the compute
        // bailed before checking hashes.
        QCOMPARE(statusOf(model, "wallet_ui",     "repo2"),
                 InstallStatus::DifferentHash);
        QCOMPARE(statusOf(model, "wallet_module", "repo2"),
                 InstallStatus::DifferentHash);
    }

    // ── missingDeps cleared → flips back to Installed ───────────────────
    void missingDepsClearedFlipsBackToInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui",
                           { makeDep("wallet_modules") }),
            makeCatalogRow("repo1", "wallet_modules", "1.0", "H_mods"),
        });
        model.markInstalled("wallet_ui", "1.0", "H_ui");
        model.setMissingDeps("wallet_ui", { "wallet_modules" });
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::NotInstalled);

        model.markInstalled("wallet_modules", "1.0", "H_mods");
        model.setMissingDeps("wallet_ui", {});
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
    }

    // ── Catalog icon: only resolvable URLs are accepted ─────────────────
    // The catalog's `icon` is historically a bare filename relative to the
    // installed package root ("modules.png"), which QML cannot load. Letting
    // it through would flip AppTile.hasIcon true, suppress the monogram, and
    // render an empty Image over the backplate — worse than no icon. Only
    // values that are already URLs may reach the model.
    void catalogIconRejectsBareFilename()
    {
        LegacyAppsModel model;
        QVariantMap row = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        row.insert(QStringLiteral("icon"), QStringLiteral("modules.png"));
        model.replaceCatalog({row});
        QCOMPARE(iconUrlOf(model, "wallet_ui", "repo1"), QString());
    }

    void catalogIconAcceptsResolvedUrl()
    {
        LegacyAppsModel model;
        QVariantMap row = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        row.insert(QStringLiteral("icon"),
                   QStringLiteral("file:///cache/logos/icons/abc123.png"));
        model.replaceCatalog({row});
        QCOMPARE(iconUrlOf(model, "wallet_ui", "repo1"),
                 QStringLiteral("file:///cache/logos/icons/abc123.png"));
    }

    // An installed row's resolved file:// icon comes from the binary on disk
    // via setIconUrl(). A later catalog refresh carrying no usable icon must
    // not wipe it.
    void catalogRefreshDoesNotClobberResolvedIcon()
    {
        LegacyAppsModel model;
        model.replaceCatalog({makeCatalogRow("repo1", "wallet_ui", "1.0", "H")});
        model.markInstalled("wallet_ui", "1.0", "H");
        model.setIconUrl("wallet_ui", "file:///installed/assets/icon.png", "0.3.0");
        // Refresh with a bare-filename icon, as today's downloader emits.
        QVariantMap row = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        row.insert(QStringLiteral("icon"), QStringLiteral("modules.png"));
        model.replaceCatalog({row});
        QCOMPARE(iconUrlOf(model, "wallet_ui", "repo1"),
                 QStringLiteral("file:///installed/assets/icon.png"));
    }

    void catalogRefreshClearsStaleIconWhenNotInstalled()
    {
        LegacyAppsModel model;
        QVariantMap withIcon = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        withIcon.insert(QStringLiteral("icon"),
                        QStringLiteral("file:///cache/abc.png"));
        model.replaceCatalog({withIcon});
        QCOMPARE(iconUrlOf(model, "wallet_ui", "repo1"),
                 QStringLiteral("file:///cache/abc.png"));

        // Refresh with a bare filename — no longer a usable URL.
        QVariantMap bare = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        bare.insert(QStringLiteral("icon"), QStringLiteral("modules.png"));
        model.replaceCatalog({bare});
        QCOMPARE(iconUrlOf(model, "wallet_ui", "repo1"), QString());
    }

    // ── Full-bleed icon gate ────────────────────────────────────────────
    // The bundler refuses to emit a 0.4.0 package whose icon is not a
    // validated 256x256 assets/icon.png, so the version is a guarantee the
    // artwork is safe to render edge-to-edge. UIPluginManager's sidebar path
    // calls this same static, so the rule exists once.
    void supportsFullBleedIcon_versionGate()
    {
        QVERIFY(AppsModel::supportsFullBleedIcon("0.4.0"));
        QVERIFY(AppsModel::supportsFullBleedIcon("0.4.1"));
        QVERIFY(AppsModel::supportsFullBleedIcon("1.0.0"));

        QVERIFY(!AppsModel::supportsFullBleedIcon("0.3.0"));
        QVERIFY(!AppsModel::supportsFullBleedIcon("0.2.9"));
        // Unparseable fails CLOSED — an unknown manifest has promised
        // nothing, so it gets the safe inset rendering.
        QVERIFY(!AppsModel::supportsFullBleedIcon(""));
        QVERIFY(!AppsModel::supportsFullBleedIcon("0.bad"));
        QVERIFY(!AppsModel::supportsFullBleedIcon("garbage"));
    }

    void catalogRowCarriesFullBleedFlag()
    {
        LegacyAppsModel model;
        QVariantMap legacy = makeCatalogRow("repo1", "legacy_ui", "1.0", "H1");
        legacy.insert(QStringLiteral("manifestVersion"), QStringLiteral("0.3.0"));
        QVariantMap modern = makeCatalogRow("repo1", "modern_ui", "1.0", "H2");
        modern.insert(QStringLiteral("manifestVersion"), QStringLiteral("0.4.0"));
        model.replaceCatalog({legacy, modern});

        int flagRole = -1, nameRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "supportsFullBleedIcon") flagRole = it.key();
            else if (it.value() == "name")                  nameRole = it.key();
        }
        QVERIFY(flagRole >= 0 && nameRole >= 0);

        auto flagFor = [&](const QString& name) {
            for (int i = 0; i < model.rowCount(); ++i) {
                const QModelIndex idx = model.index(i);
                if (model.data(idx, nameRole).toString() == name)
                    return model.data(idx, flagRole).toBool();
            }
            return false;
        };
        QCOMPARE(flagFor("legacy_ui"), false);
        QCOMPARE(flagFor("modern_ui"), true);
    }

    // A row with no manifestVersion (older producer, or a repo predating the
    // field) must not claim full-bleed support — inset is the safe default.
    void missingManifestVersionDefaultsToInset()
    {
        LegacyAppsModel model;
        model.replaceCatalog({makeCatalogRow("repo1", "wallet_ui", "1.0", "H")});
        int flagRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            if (it.value() == "supportsFullBleedIcon") flagRole = it.key();
        QVERIFY(flagRole >= 0);
        QCOMPARE(model.data(model.index(0), flagRole).toBool(), false);
    }

    // Regression: a locally-installed app (no catalog row) rendered inset in
    // the App Manager while the sidebar showed it full-bleed, because
    // mergeLocalOnlyInstalled built its Row without reading manifestVersion.
    // getInstalledPackages carries the field; this locks that it is used.
    void mergeLocalOnly_carriesFullBleedFlag()
    {
        LegacyAppsModel model;
        model.replaceCatalog({});
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("modern_ui", "1.0", "H1", "misc", "user", "0.5.0"),
            makeInstalledPackage("legacy_ui", "1.0", "H2", "misc", "user", "0.3.0"),
            // No manifestVersion at all → inset, same as the catalog path.
            makeInstalledPackage("silent_ui", "1.0", "H3", "misc", "user"),
        });

        int flagRole = -1, nameRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "supportsFullBleedIcon") flagRole = it.key();
            else if (it.value() == "name")                  nameRole = it.key();
        }
        QVERIFY(flagRole >= 0 && nameRole >= 0);

        auto flagFor = [&](const QString& name) {
            for (int i = 0; i < model.rowCount(); ++i) {
                const QModelIndex idx = model.index(i);
                if (model.data(idx, nameRole).toString() == name)
                    return model.data(idx, flagRole).toBool();
            }
            return false;
        };
        QCOMPARE(flagFor("modern_ui"), true);
        QCOMPARE(flagFor("legacy_ui"), false);
        QCOMPARE(flagFor("silent_ui"), false);
    }

    // setIconUrl swaps a row's artwork to the installed binary's icon. The
    // full-bleed flag describes THAT icon, so it has to move with it —
    // otherwise a stale catalog entry keeps a 0.4.0+ icon rendering inset.
    void setIconUrl_updatesFullBleedFlagWithIcon()
    {
        LegacyAppsModel model;
        QVariantMap stale = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        stale.insert(QStringLiteral("manifestVersion"), QStringLiteral("0.3.0"));
        model.replaceCatalog({stale});

        int flagRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            if (it.value() == "supportsFullBleedIcon") flagRole = it.key();
        QVERIFY(flagRole >= 0);
        QCOMPARE(model.data(model.index(0), flagRole).toBool(), false);

        QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
        model.setIconUrl("wallet_ui", "file:///installed/assets/icon.png", "0.5.0");
        QCOMPARE(model.data(model.index(0), flagRole).toBool(), true);

        // The flag role must be in the changed set or the delegate binding
        // never re-evaluates and the tile stays inset on screen.
        QCOMPARE(spy.count(), 1);
        const QList<int> changed = spy.at(0).at(2).value<QList<int>>();
        QVERIFY(changed.contains(flagRole));
    }

    // Same icon path, newer manifest (an in-place upgrade re-resolving to the
    // same file). The early-out used to key on iconUrl alone and skip the row.
    void setIconUrl_updatesFlagEvenWhenIconUnchanged()
    {
        LegacyAppsModel model;
        QVariantMap stale = makeCatalogRow("repo1", "wallet_ui", "1.0", "H");
        stale.insert(QStringLiteral("manifestVersion"), QStringLiteral("0.3.0"));
        stale.insert(QStringLiteral("icon"),
                     QStringLiteral("file:///installed/assets/icon.png"));
        model.replaceCatalog({stale});

        int flagRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            if (it.value() == "supportsFullBleedIcon") flagRole = it.key();
        QVERIFY(flagRole >= 0);
        QCOMPARE(model.data(model.index(0), flagRole).toBool(), false);

        model.setIconUrl("wallet_ui", "file:///installed/assets/icon.png", "0.5.0");
        QCOMPARE(model.data(model.index(0), flagRole).toBool(), true);
    }

    // ── Regression: multi-repo setInstallType / setIconUrl ─────────────
    // installType and iconUrl come from the installed binary, not the
    // catalog row. Every (repo, name) tile must show them; previously
    // the setters used rowOf(name) and only updated the first match.
    void installTypeAndIconUrlPropagateAcrossRepos()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H"),
            makeCatalogRow("repo2", "wallet_ui", "1.0", "H"),
        });
        model.setInstallType("wallet_ui", "user");
        model.setIconUrl("wallet_ui", "file:///path/to/icon.png", "0.3.0");

        int typeRole = -1, iconRole = -1, nameRole = -1, repoRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "installType")   typeRole = it.key();
            else if (it.value() == "iconUrl")       iconRole = it.key();
            else if (it.value() == "name")          nameRole = it.key();
            else if (it.value() == "repositoryUrl") repoRole = it.key();
        }
        QVERIFY(typeRole >= 0 && iconRole >= 0 && nameRole >= 0 && repoRole >= 0);

        auto fieldFor = [&](int role, const QString& name, const QString& repo) {
            const int n = model.rowCount();
            for (int i = 0; i < n; ++i) {
                const QModelIndex idx = model.index(i);
                if (model.data(idx, nameRole).toString() != name) continue;
                if (model.data(idx, repoRole).toString() != repo) continue;
                return model.data(idx, role).toString();
            }
            return QString();
        };

        QCOMPARE(fieldFor(typeRole, "wallet_ui", "repo1"), QStringLiteral("user"));
        QCOMPARE(fieldFor(typeRole, "wallet_ui", "repo2"), QStringLiteral("user"));
        QCOMPARE(fieldFor(iconRole, "wallet_ui", "repo1"),
                 QStringLiteral("file:///path/to/icon.png"));
        QCOMPARE(fieldFor(iconRole, "wallet_ui", "repo2"),
                 QStringLiteral("file:///path/to/icon.png"));
    }

    // ── Regression: dep-walk needs the DEP'S installedHash populated.
    // Reproduces the runtime bug where wallet_module (a core module, not a
    // UI plugin) never had its installedHash set on the AppsModel row, so
    // wallet_ui's dep walk skipped the per-dep DifferentHash check. The
    // fix in populateAppsModel iterates the full installed set, not just
    // the UI-plugin subset. This test stays at the model layer by simply
    // omitting the markInstalled call for the dep — same observable
    // effect.
    void dependentTileStaysInstalledWhenDepNotMarked()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0.0", "H_ui_same",
                           { makeDep("wallet_module") }),
            makeCatalogRow("repo1", "wallet_module", "1.0.1", "H_mod_a"),
            makeCatalogRow("repo2", "wallet_ui", "1.0.0", "H_ui_same",
                           { makeDep("wallet_module") }),
            makeCatalogRow("repo2", "wallet_module", "1.0.1", "H_mod_b"),
        });
        // Mark wallet_ui installed but NOT wallet_module — the prod bug
        // shape (PackageCoordinator's UI-only replay loop).
        model.markInstalled("wallet_ui", "1.0.0", "H_ui_same");

        // With dep installedHash missing, both wallet_ui rows incorrectly
        // resolve to Installed — captures the buggy behaviour.
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::Installed);

        // After the full replay (now done by populateAppsModel), the dep
        // walk has data and repo2 correctly demotes to DifferentHash.
        model.markInstalled("wallet_module", "1.0.1", "H_mod_a");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_ui", "repo2"),
                 InstallStatus::DifferentHash);
    }

    // ── Mirrors EXACT runtime data from the user's restart-loses-Reinstall
    // report: both repos publish wallet_ui at the SAME hash, but
    // wallet_module differs. Tile state must be Installed on both wallet_ui
    // rows AND DifferentHash on dlipicar's wallet_module row AND
    // DifferentHash on dlipicar's wallet_ui row (via dep walk against the
    // mismatched wallet_module).
    void userRuntimeData_walletMultiRepoDepWalk()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("logos-co", "wallet_ui", "1.0.0",
                           "831f345bd9c9...",
                           { makeDep("wallet_module") }),
            makeCatalogRow("logos-co", "wallet_module", "1.0.1",
                           "73a30234d0f7..."),
            makeCatalogRow("dlipicar", "wallet_ui", "1.0.0",
                           "831f345bd9c9...",   // SAME as logos-co
                           { makeDep("wallet_module") }),
            makeCatalogRow("dlipicar", "wallet_module", "1.0.1",
                           "cf2f3db583f3..."),  // DIFFERENT from logos-co
        });
        // Installed binaries (per user's runtime log).
        model.markInstalled("wallet_ui",     "1.0.0", "831f345bd9c9...");
        model.markInstalled("wallet_module", "1.0.1", "73a30234d0f7...");

        // logos-co matches on-disk binary for both → Installed.
        QCOMPARE(statusOf(model, "wallet_ui",     "logos-co"),
                 InstallStatus::Installed);
        QCOMPARE(statusOf(model, "wallet_module", "logos-co"),
                 InstallStatus::Installed);
        // dlipicar's wallet_module differs from on-disk → DifferentHash.
        QCOMPARE(statusOf(model, "wallet_module", "dlipicar"),
                 InstallStatus::DifferentHash);
        // dlipicar's wallet_ui: same top-level hash as on-disk, BUT its
        // declared dep wallet_module differs against dlipicar's catalog →
        // dep walk must demote it to DifferentHash.
        QCOMPARE(statusOf(model, "wallet_ui",     "dlipicar"),
                 InstallStatus::DifferentHash);
    }

    // ── Idempotence + role notification contracts ──────────────────────
    // These lock the "calling a setter with the same value is a silent
    // no-op" contract that QML bindings depend on — a redundant
    // dataChanged emit can re-trigger expensive QML re-renders, and a
    // missing emit hides real changes from the view.

    void markInstalled_idempotent_no_op_when_unchanged()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H"),
        });
        model.markInstalled("wallet_ui", "1.0", "H");

        // Spy on dataChanged. A second mark with identical (version, hash)
        // must not emit — the row already holds those values.
        QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
        model.markInstalled("wallet_ui", "1.0", "H");
        QCOMPARE(spy.count(), 0);
    }

    void replaceCatalog_removes_rows_not_in_incoming()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui",     "1.0", "H1"),
            makeCatalogRow("repo1", "wallet_module", "1.0", "H2"),
        });
        QCOMPARE(model.rowCount(), 2);
        // wallet_module disappears from the catalog.
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H1"),
        });
        QCOMPARE(model.rowCount(), 1);
    }

    void replaceCatalog_preserves_installState_on_existing_row_update()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H"),
        });
        model.markInstalled("wallet_ui", "1.0", "H");
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);

        // Re-issue the catalog — same shape, same row identity. The
        // installed state must survive the refresh; we shouldn't see a
        // tile blink to NotInstalled mid-refresh.
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H"),
        });
        QCOMPARE(statusOf(model, "wallet_ui", "repo1"),
                 InstallStatus::Installed);
    }

    void setMissingDeps_unknownName_is_silent_noop()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H"),
        });
        QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
        // No row with this name — must not crash, must not emit.
        model.setMissingDeps("does_not_exist", { "foo" });
        QCOMPARE(spy.count(), 0);
    }

    void recomputeInstallStatus_emptyCatalogVersion_falls_back_to_Installed()
    {
        // Catalog row exists but has no usable version data (older publishers,
        // partial entries). Once installed, recomputeInstallStatus has nothing
        // to compare against — best-effort Installed, NOT NotInstalled.
        LegacyAppsModel model;
        QVariantMap row;
        row.insert("name",          "ghost_app");
        row.insert("repositoryUrl", "repo1");
        row.insert("versions",      QVariantList{});  // empty
        model.replaceCatalog({ row });
        model.markInstalled("ghost_app", "1.0", "H");
        QCOMPARE(statusOf(model, "ghost_app", "repo1"),
                 InstallStatus::Installed);
    }

    void emptyCatalog_zero_rows_no_crash()
    {
        LegacyAppsModel model;
        model.replaceCatalog({});
        QCOMPARE(model.rowCount(), 0);
        // Mutators against empty model are no-ops — no row for AppsModel to
        // mutate.
        model.markInstalled("anything", "1.0", "H");
        model.setMissingDeps("anything", { "x" });
        QCOMPARE(model.rowCount(), 0);
    }

    // ── Role-name contract ────────────────────────────────────────────
    // QML reads roles by NAME (e.g. `model.installStatus`), so renaming any
    // of these silently breaks every binding. Locks the exact string each
    // role serialises to.
    void roleNames_stable()
    {
        LegacyAppsModel model;
        const auto roles = model.roleNames();
        QHash<QByteArray, bool> seen;
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) seen.insert(it.value(), true);
        const QList<QByteArray> required{
            "name", "repositoryUrl", "displayName", "description", "category",
            "type", "iconUrl", "supportsFullBleedIcon", "versions", "dependencies", "installedVersion",
            "latestVersion", "hasUpdate", "isInstalled", "missingDeps",
            "installStatus", "installType", "provides", "webProvides",
            "hasInstallableVersion", "notAvailableReason",
        };
        for (const QByteArray& r : required)
            QVERIFY2(seen.contains(r), qPrintable("missing role: " + r));
    }

    // ── Schema: every produced row's dependencies field is a normalised
    // list of {name, version} maps regardless of input shape (string vs
    // object). The dialog filter + dep walk both read `dep.name`; a row
    // dropped silently here cascades into every multi-repo Reinstall
    // detection downstream.
    void dependencies_normalise_string_and_object_inputs()
    {
        LegacyAppsModel model;
        QVariantMap manifestStr;
        manifestStr.insert("version",      "1.0");
        manifestStr.insert("dependencies", QVariantList{ QVariant("wallet_module") });
        QVariantMap manifestObj;
        manifestObj.insert("version",      "1.0");
        manifestObj.insert("dependencies", QVariantList{
            QVariantMap{ {"name", "wallet_module"}, {"version", ">=1.0"} },
        });
        QVariantMap rowStr;
        rowStr.insert("name", "uses_string_dep");
        rowStr.insert("repositoryUrl", "r");
        rowStr.insert("versions", QVariantList{ QVariantMap{
            {"rootHash", "H"}, {"manifest", manifestStr}
        }});
        QVariantMap rowObj;
        rowObj.insert("name", "uses_object_dep");
        rowObj.insert("repositoryUrl", "r");
        rowObj.insert("versions", QVariantList{ QVariantMap{
            {"rootHash", "H"}, {"manifest", manifestObj}
        }});
        model.replaceCatalog({ rowStr, rowObj });

        int depsRole = -1, nameRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "dependencies") depsRole = it.key();
            else if (it.value() == "name")         nameRole = it.key();
        }
        QVERIFY(depsRole >= 0 && nameRole >= 0);

        for (int i = 0; i < model.rowCount(); ++i) {
            const QModelIndex idx = model.index(i);
            const QVariantList deps = model.data(idx, depsRole).toList();
            QCOMPARE(deps.size(), 1);
            QCOMPARE(deps.first().toMap().value("name").toString(),
                     QStringLiteral("wallet_module"));
        }
    }

    // ── mergeLocalOnlyInstalled + replaceCatalog local-preservation ────
    // Locks the "installed-but-uncatalogued" behaviour: names in the
    // installed-set that the catalog doesn't publish get a synthetic row
    // with empty repositoryUrl (rendered under a "Local" section). Names
    // the catalog does publish are the catalog's job — mergeLocalOnly
    // must not double-insert.

    void mergeLocalOnly_adds_row_for_uncatalogued_installed()
    {
        LegacyAppsModel model;
        model.replaceCatalog({});   // no repos configured
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("side_loaded_module", "1.2.3", "H_side", "utilities"),
        });
        QCOMPARE(model.rowCount(), 1);

        int nameRole = -1, repoRole = -1, catRole = -1, verRole = -1,
            typeRole = -1, statusRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "name")             nameRole   = it.key();
            else if (it.value() == "repositoryUrl")    repoRole   = it.key();
            else if (it.value() == "category")         catRole    = it.key();
            else if (it.value() == "installedVersion") verRole    = it.key();
            else if (it.value() == "installType")      typeRole   = it.key();
            else if (it.value() == "installStatus")    statusRole = it.key();
        }
        const QModelIndex idx = model.index(0);
        QCOMPARE(model.data(idx, nameRole).toString(),
                 QStringLiteral("side_loaded_module"));
        // Repo empty = the "Local" bucket marker.
        QCOMPARE(model.data(idx, repoRole).toString(), QString());
        // Module's own category survives — Local is a repo slot, not a
        // category override.
        QCOMPARE(model.data(idx, catRole).toString(),  QStringLiteral("utilities"));
        QCOMPARE(model.data(idx, verRole).toString(),  QStringLiteral("1.2.3"));
        QCOMPARE(model.data(idx, typeRole).toString(), QStringLiteral("user"));
        // No catalog version to compare against → Installed best-effort.
        QCOMPARE(static_cast<InstallStatus::Value>(model.data(idx, statusRole).toInt()),
                 InstallStatus::Installed);
    }

    void mergeLocalOnly_skips_names_covered_by_catalog()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui",  "1.0", "H_repo"),
        });
        model.mergeLocalOnlyInstalled({
            // Catalog already has wallet_ui → NO synthetic row.
            makeInstalledPackage("wallet_ui",       "1.0", "H_repo",  "wallet"),
            // No catalog row for orphan_mod → gets a Local row.
            makeInstalledPackage("orphan_mod", "1.0", "H_orphan", "misc"),
        });
        // 1 catalog row + 1 local row (wallet_ui not duplicated).
        QCOMPARE(model.rowCount(), 2);

        int nameRole = -1, repoRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "name")          nameRole = it.key();
            else if (it.value() == "repositoryUrl") repoRole = it.key();
        }
        // wallet_ui stays on its catalog row (repo1). orphan_mod is Local.
        bool sawWalletOnRepo = false, sawOrphanOnLocal = false;
        for (int i = 0; i < model.rowCount(); ++i) {
            const QModelIndex idx = model.index(i);
            const QString n = model.data(idx, nameRole).toString();
            const QString r = model.data(idx, repoRole).toString();
            if (n == "wallet_ui"  && r == "repo1") sawWalletOnRepo = true;
            if (n == "orphan_mod" && r == "")      sawOrphanOnLocal = true;
        }
        QVERIFY(sawWalletOnRepo);
        QVERIFY(sawOrphanOnLocal);
    }

    void mergeLocalOnly_is_idempotent()
    {
        LegacyAppsModel model;
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("orphan_mod", "1.0", "H", "misc"),
        });
        QCOMPARE(model.rowCount(), 1);
        // Second call with the same input must not duplicate.
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("orphan_mod", "1.0", "H", "misc"),
        });
        QCOMPARE(model.rowCount(), 1);
    }

    // ── Regression: uninstalling a local-only module removes its row ────
    //
    // Bug: mergeLocalOnlyInstalled is called by PackageCoordinator after
    // every install/uninstall/reload with the FRESH installed-packages
    // list. When a user uninstalls a local-only module via PMUI:
    //   - PMUI removes it from its own state (row disappears from PMUI).
    //   - PackageCoordinator's uiPluginUninstalled handler fires refresh.
    //   - refreshDependencyInfo repopulates m_installedPackagesCache with
    //     the fresh list (module gone).
    //   - AppsModel::mergeLocalOnlyInstalled(fresh_cache) runs.
    // The row must vanish. Before the fix, mergeLocalOnlyInstalled was
    // add-only — the previously-inserted local row survived because the
    // merge iterates the fresh list and only adds; there was no removal
    // pass for names that dropped out. Reload runs the same code path so
    // nothing recovered until an app restart.
    void mergeLocalOnly_removes_row_when_installed_set_drops_the_name()
    {
        LegacyAppsModel model;
        model.replaceCatalog({});
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("orphan_mod", "1.0", "H", "misc"),
        });
        QCOMPARE(model.rowCount(), 1);

        // User uninstalls orphan_mod → next merge sees an empty user set.
        // The Local row for it must disappear.
        model.mergeLocalOnlyInstalled({});
        QCOMPARE(model.rowCount(), 0);
    }

    // Same reconciliation with a catalog present: catalog rows are the
    // catalog's job (replaceCatalog owns them), so they must NOT be
    // affected by the local-only prune. Only rows with empty
    // repositoryUrl whose name is no longer in the fresh installed set
    // are dropped.
    void mergeLocalOnly_removes_only_local_rows_leaves_catalog_intact()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui"),
        });
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("orphan_mod", "1.0", "H_orphan", "misc"),
        });
        QCOMPARE(model.rowCount(), 2);   // catalog + local

        // Uninstall orphan_mod. wallet_ui is not user-installed either
        // (empty fresh set) — its catalog row must still survive because
        // catalog rows are managed by replaceCatalog, not by the local
        // merge.
        model.mergeLocalOnlyInstalled({});
        QCOMPARE(model.rowCount(), 1);

        int nameRole = -1, repoRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "name")          nameRole = it.key();
            else if (it.value() == "repositoryUrl") repoRole = it.key();
        }
        const QModelIndex idx = model.index(0);
        QCOMPARE(model.data(idx, nameRole).toString(), QStringLiteral("wallet_ui"));
        QCOMPARE(model.data(idx, repoRole).toString(), QStringLiteral("repo1"));
    }

    // Embedded packages ship inside the app bundle, not under Application
    // Support. They're already surfaced through the built-in module list —
    // synthesising a Local row for them would double-list. Gate: only
    // installType == "user" packages become Local rows.
    void mergeLocalOnly_skips_embedded_installType()
    {
        LegacyAppsModel model;
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("embedded_mod", "1.0", "H_emb", "misc",
                                 QStringLiteral("embedded")),
            makeInstalledPackage("user_mod",     "2.0", "H_usr", "misc",
                                 QStringLiteral("user")),
        });
        QCOMPARE(model.rowCount(), 1);

        int nameRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if (it.value() == "name") { nameRole = it.key(); break; }
        }
        QCOMPARE(model.data(model.index(0), nameRole).toString(),
                 QStringLiteral("user_mod"));
    }

    void replaceCatalog_preserves_local_row_when_catalog_still_lacks_it()
    {
        LegacyAppsModel model;
        model.replaceCatalog({});
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("orphan_mod", "1.0", "H", "misc"),
        });
        QCOMPARE(model.rowCount(), 1);

        // A subsequent catalog refresh — different repos come and go — must
        // not sweep away the local row that no repo has adopted yet.
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_ui"),
        });
        QCOMPARE(model.rowCount(), 2);   // catalog row + local row

        int nameRole = -1, repoRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "name")          nameRole = it.key();
            else if (it.value() == "repositoryUrl") repoRole = it.key();
        }
        bool sawOrphanLocal = false;
        for (int i = 0; i < model.rowCount(); ++i) {
            const QModelIndex idx = model.index(i);
            if (model.data(idx, nameRole).toString() == "orphan_mod"
                && model.data(idx, repoRole).toString().isEmpty()) {
                sawOrphanLocal = true;
                break;
            }
        }
        QVERIFY(sawOrphanLocal);
    }

    void replaceCatalog_drops_local_row_when_catalog_adopts_the_name()
    {
        LegacyAppsModel model;
        model.replaceCatalog({});
        model.mergeLocalOnlyInstalled({
            makeInstalledPackage("wallet_ui", "1.0", "H_installed", "wallet"),
        });
        QCOMPARE(model.rowCount(), 1);

        // A repo is added and now publishes wallet_ui — the local row must
        // go away, replaced by the catalog row.
        model.replaceCatalog({
            makeCatalogRow("repo1", "wallet_ui", "1.0", "H_installed"),
        });
        QCOMPARE(model.rowCount(), 1);

        int nameRole = -1, repoRole = -1;
        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if      (it.value() == "name")          nameRole = it.key();
            else if (it.value() == "repositoryUrl") repoRole = it.key();
        }
        const QModelIndex idx = model.index(0);
        QCOMPARE(model.data(idx, nameRole).toString(), QStringLiteral("wallet_ui"));
        // Now under repo1, not the Local bucket.
        QCOMPARE(model.data(idx, repoRole).toString(), QStringLiteral("repo1"));
    }

    // The `color` role is deliberately gone. It was read by AppsModel and
    // rendered by AppTile, but no producer anywhere in the stack ever emitted
    // it — not the LGX manifest, not the downloader's catalog synthesis. With
    // full-bleed icons on a fixed theme-grey plate there is no author-
    // controlled tile colour to carry, so the role was removed rather than
    // left as a permanently-empty field.
    void replaceCatalog_hasNoColorRole()
    {
        LegacyAppsModel model;
        model.replaceCatalog({makeCatalogRow("repo1", "storage_ui", "1.0", "H")});

        const auto& roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            QVERIFY2(it.value() != "color",
                     "AppsModel must not expose a `color` role");
    }

    // ── Availability on this host ──────────────────────────────────────────
    //
    // Catalogs are published per OS/arch and build flavor. computeAvailability
    // decides whether ANY version of a package is one this machine could
    // install; the App Manager filters on it.

    // ── Intents from the catalog ────────────────────────────────────────
    // `web` decides whether a basecamp:// link may reach a package that is not
    // installed. Only a real boolean true counts, as for an installed record.
    void provides_keepsWhichIntentsArePublishedToTheWeb()
    {
        QVariantMap row = variantRow("repo1", "forum_ui", {"linux-x86_64"});
        QVariantList versions = row.value("versions").toList();
        QVariantMap entry = versions.first().toMap();
        QVariantMap manifest = entry.value("manifest").toMap();
        manifest.insert("provides", QVariantList{
            QVariantMap{{"intent", "forum.open"}, {"web", true}},
            QVariantMap{{"intent", "forum.post"}},
            QVariantMap{{"intent", "forum.admin"}, {"web", "true"}},   // a string: not an opt-in
            QStringLiteral("forum.legacy"),                           // bare name: never web
        });
        entry.insert("manifest", manifest);
        versions[0] = entry;
        row.insert("versions", versions);

        LegacyAppsModel model;
        model.replaceCatalog({row});
        QCOMPARE(availabilityRole(model, "forum_ui", "provides").toStringList(),
                 (QStringList{"forum.open", "forum.post", "forum.admin", "forum.legacy"}));
        QCOMPARE(availabilityRole(model, "forum_ui", "webProvides").toStringList(),
                 QStringList{"forum.open"});
    }

    void availability_permissiveUntilTheVariantListArrives()
    {
        // getValidVariants is a separate round trip from the catalog. Starting
        // at "unavailable" would blank the grid until it lands.
        LegacyAppsModel model;
        model.replaceCatalog({variantRow("repo1", "a", {"windows-x86_64"})});
        QVERIFY2(availableOf(model, "a"),
                 "rows must stay available while the valid-variant list is unknown");
    }

    void availability_foreignPlatformIsUnavailable()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        model.replaceCatalog({variantRow("repo1", "a", {"windows-x86_64"})});

        QVERIFY(!availableOf(model, "a"));
        QCOMPARE(reasonOf(model, "a"), int(AppsModel::PlatformMismatch));
    }

    // A dev-flavor host accepts ONLY "-dev" variants, so a release-only
    // package is as uninstallable there as a foreign OS is.
    void availability_buildFlavorMismatchIsUnavailable()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64-dev"});
        model.replaceCatalog({variantRow("repo1", "a", {"linux-x86_64"})});

        QVERIFY(!availableOf(model, "a"));
        QCOMPARE(reasonOf(model, "a"), int(AppsModel::BuildFlavorMismatch));
    }

    void availability_matchingVariantIsAvailable()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        model.replaceCatalog({variantRow("repo1", "a", {"linux-x86_64"})});

        QVERIFY(availableOf(model, "a"));
        QCOMPARE(reasonOf(model, "a"), int(AppsModel::Available));
    }

    void availability_noVariantsPublished()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        model.replaceCatalog({variantRow("repo1", "a", {})});

        QVERIFY(!availableOf(model, "a"));
        QCOMPARE(reasonOf(model, "a"), int(AppsModel::NoVariantsPublished));
    }

    // A QML-only app can carry an empty `main` (no backend plugin) and
    // installs everywhere.
    void availability_uiQmlWithoutMainInstallsAnywhere()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        QVariantMap row = variantRow("repo1", "a", {});
        setManifestType(row, "ui_qml");
        model.replaceCatalog({row});

        QVERIFY(availableOf(model, "a"));
    }

    // The list arrives AFTER the catalog in practice, so the late setter has
    // to move rows that were already built — and say so, or the proxies over
    // this model never re-filter.
    void availability_lateVariantListRecomputesAndSignals()
    {
        LegacyAppsModel model;
        model.replaceCatalog({variantRow("repo1", "a", {"windows-x86_64"})});
        QVERIFY(availableOf(model, "a"));

        QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
        model.setValidVariants({"linux-x86_64"});

        QVERIFY(!availableOf(model, "a"));
        QCOMPARE(spy.count(), 1);
    }

    // Idempotent: re-setting the same list must not churn the views.
    void availability_settingTheSameVariantListIsQuiet()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        model.replaceCatalog({variantRow("repo1", "a", {"windows-x86_64"})});

        QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
        model.setValidVariants({"linux-x86_64"});
        QCOMPARE(spy.count(), 0);
    }

    // Per version, so one servable version keeps the package: filtering on the
    // newest alone would hide a package whose older release is installable.
    void availability_oneServableVersionKeepsThePackage()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        QVariantMap row = variantRow("repo1", "a", {"linux-x86_64"});
        QVariantList versions = row.value("versions").toList();
        QVariantMap newest = versions.first().toMap();
        newest.insert("sourceAvailable", false);
        versions[0] = newest;
        QVariantMap older = newest;
        older.insert("sourceAvailable", true);
        versions.append(older);
        row.insert("versions", versions);
        model.replaceCatalog({row});

        QVERIFY(availableOf(model, "a"));
    }

    void availability_everyVersionRefusedByTheSourceIsUnavailable()
    {
        LegacyAppsModel model;
        model.setValidVariants({"linux-x86_64"});
        QVariantMap row = variantRow("repo1", "a", {"linux-x86_64"});
        QVariantList versions = row.value("versions").toList();
        QVariantMap only = versions.first().toMap();
        only.insert("sourceAvailable", false);
        versions[0] = only;
        row.insert("versions", versions);
        model.replaceCatalog({row});

        QVERIFY(!availableOf(model, "a"));
    }

    // ── Blocked: its newest release can't be planned (#595) ─────────────
    // Read from basecamp-installer-common's own list, so the welcome page
    // says what App Manager does. Installed lists below carry an embedded
    // module, as every real one does.

    // Chat 0.4.0 needs Delivery 0.4.0 or newer, and the newest is 0.3.3.
    void blockedWhenNoReleaseFitsWhatItNeeds()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "chat_ui", "0.4.0", "C4", {makeDep("delivery_module", ">=0.4.0")}),
            makeCatalogRow("repo1", "delivery_module", "0.3.3", "D33"),
            makeCatalogRow("repo1", "maps_ui", "1.0.0", "M1", {makeDep("delivery_module", ">=0.3.0")}),
        });
        model.mergeLocalOnlyInstalled({makeInstalledPackage("chat_ui", "0.3.0", "C3"), embedded("capability_module")});
        model.markInstalled("chat_ui", "0.3.0", "C3");
        QVERIFY(availabilityRole(model, "chat_ui", "blocked").toBool());
        QCOMPARE(statusOf(model, "chat_ui", "repo1"), InstallStatus::UpgradeAvailable);
        QVERIFY(!availabilityRole(model, "maps_ui", "blocked").toBool());
    }

    // What it needs needs what no release fits: Chat UI → Chat Module → Delivery.
    void blockedThroughWhatItsDependenciesNeed()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "chat_ui", "0.4.0", "C4", {makeDep("chat_module", ">=0.4.0")}),
            makeCatalogRow("repo1", "chat_module", "0.4.0", "CM4", {makeDep("delivery_module", ">=0.4.0")}),
            makeCatalogRow("repo1", "delivery_module", "0.3.3", "D33"),
        });
        model.mergeLocalOnlyInstalled({embedded("capability_module")});
        QVERIFY(availabilityRole(model, "chat_ui", "blocked").toBool());
    }

    // Two packages ask ranges no one release fits.
    void blockedWhenNoReleaseFitsEveryRangeAsked()
    {
        LegacyAppsModel model;
        QVariantMap shared = makeCatalogRow("repo1", "shared", "2.0.0", "S2");
        appendRelease(shared, "1.0.0");
        model.replaceCatalog({
            makeCatalogRow("repo1", "app_ui", "1.0.0", "A1",
                           {makeDep("shared", ">=2.0.0"), makeDep("helper")}),
            makeCatalogRow("repo1", "helper", "1.0.0", "H1", {makeDep("shared", "<2.0.0")}),
            shared,
        });
        model.mergeLocalOnlyInstalled({embedded("capability_module")});
        QVERIFY(availabilityRole(model, "app_ui", "blocked").toBool());
    }

    // A range asked later moves what is picked: Lib 2.0.0 needs what no
    // repository has, but Helper asks for Lib 1, which needs nothing. App
    // Manager plans that; a single pass said blocked.
    void aLaterRangeCanPickAReleaseThatFits()
    {
        LegacyAppsModel model;
        QVariantMap lib = makeCatalogRow("repo1", "lib", "2.0.0", "L2", {makeDep("ghost")});
        appendRelease(lib, "1.0.0");
        model.replaceCatalog({
            makeCatalogRow("repo1", "app_ui", "1.0.0", "A1", {makeDep("lib"), makeDep("helper")}),
            makeCatalogRow("repo1", "helper", "1.0.0", "H1", {makeDep("lib", "<2.0.0")}),
            lib,
        });
        model.mergeLocalOnlyInstalled({embedded("capability_module")});
        QVERIFY(!availabilityRole(model, "app_ui", "blocked").toBool());
    }

    // Listed nowhere: blocked unless installed, a module Basecamp ships
    // included; it says so when that changes. Until what is installed is
    // known, nothing is: a shipped module would read as missing.
    void aPackageListedNowhereBlocksUnlessInstalled()
    {
        LegacyAppsModel model;
        model.replaceCatalog({
            makeCatalogRow("repo1", "notes_ui", "1.0.0", "N1", {makeDep("capability_module")}),
        });
        QVERIFY(!availabilityRole(model, "notes_ui", "blocked").toBool());
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        model.mergeLocalOnlyInstalled({embedded("logos_core")});
        QVERIFY(availabilityRole(model, "notes_ui", "blocked").toBool());
        QVERIFY(toldOf(changed, AppsModel::BlockedRole));
        changed.clear();
        model.mergeLocalOnlyInstalled({embedded("logos_core"), embedded("capability_module")});
        QVERIFY(!availabilityRole(model, "notes_ui", "blocked").toBool());
        QVERIFY(toldOf(changed, AppsModel::BlockedRole));
    }

    // The catalog catching up unblocks it, and says so; a refresh that
    // changes nothing says nothing.
    void theCatalogCatchingUpUnblocksIt()
    {
        LegacyAppsModel model;
        const QVariantMap chat =
            makeCatalogRow("repo1", "chat_ui", "0.4.0", "C4", {makeDep("delivery_module", ">=0.4.0")});
        model.mergeLocalOnlyInstalled({embedded("capability_module")});
        model.replaceCatalog({chat, makeCatalogRow("repo1", "delivery_module", "0.3.3", "D33")});
        QVERIFY(availabilityRole(model, "chat_ui", "blocked").toBool());
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        model.replaceCatalog({chat, makeCatalogRow("repo1", "delivery_module", "0.3.3", "D33")});
        QVERIFY(!toldOf(changed, AppsModel::BlockedRole));
        model.replaceCatalog({chat, makeCatalogRow("repo1", "delivery_module", "0.4.0", "D40")});
        QVERIFY(!availabilityRole(model, "chat_ui", "blocked").toBool());
        QVERIFY(toldOf(changed, AppsModel::BlockedRole));
    }
};

QTEST_GUILESS_MAIN(AppsModelTest)
#include "apps_model_test.moc"
