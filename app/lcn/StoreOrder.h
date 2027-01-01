#pragma once

// The shell's own store step for an approved `basecamp.confirm_install` (Fable's (b),
// tier5-plans/fable-checks/basecamp-builtin-backends.md; basecamp-app-clients-brief.md: "The shell's
// own order (install, compare, pin, grant, uninstall) is basecamp-ui's, in Basecamp"). The backends
// only read and ask; once the person approves the sheet, the shell itself:
//
//   1. installs the package through lcn_call (`install_package`; basecamp_shell's Package Manager
//      target only reads), unless that exact version is installed already,
//   2. compares the installed record's manifest commitment with the one the sheet was shown for
//      (`inspect_package` before the sheet); on a mismatch it creates nothing, removes the package
//      if this install added it, and the requester has to ask again,
//   3. pins the module to the package with that commitment (`set-package-pin`'s
//      `expected_manifest_root`; logosd retires an instance whose verified handoff carries another),
//      but never under a running instance of that module: moving a running app's pin is an
//      upgrade, which first closes its screen and stops it (Fable's upgrade order) and is not built,
//   4. creates the instance (`create_module`); for a UI app logosd pairs its view (G975) and issues
//      the automatic grants. Where the person chose what the app stored before (KeptState.h), logosd makes
//      the instance with it instead (`upgrade-instance`), and never an empty one if that fails,
//   5. configures the installed modules, and 6. issues the app's grants (StoreOps),
//   7. lets the app's views into the window's shared program, where views share it: the approved install
//      is the person's consent to run the app there [G1476]. It starts nothing. If it fails, the app is
//      installed all the same, and its first opening does this step again.
//
// A failure in the steps 4 to 6 takes back what this install made, in the uninstall's order (UninstallOrder.h):
// its instances with their configuration, grants and pins, and the package if this install added it. Left
// behind, they made every new try end with "is set up already", for an app that was never set up whole.
//
// Never `update_package`, and never a version change: an installed app keeps its data across an
// upgrade only through Logos Core work (b), which comes later (the owner's decision, 2026-12-10, "7
// yes"). Until then the shell offers no upgrade: confirm_upgrade is refused (confirmationRefusal),
// no upgrade or downgrade is shown, and an install of another version of a package that is
// installed already is refused before anything is written. The uninstall order is
// LcnCoreRuntime::uninstallModuleCleanup's (G979, with Fable's stop first). Where the package comes
// from is the confirmation's `source` when it has one (intents 4fd7529, Fable's condition 1),
// passed to the inspection and the install as it is; without one the catalog resolves the name. Everything here is pure over StoreOps, so the
// tests can plant a package that changes between the sheet and the store.

#include "KeptState.h"
#include "UninstallOrder.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace logos::lcn {

// A `logos.package_manager.manifest_commitment` (PM's CDDL): the model, profile and suite names and
// the manifest's value root. Two are the same commitment only when all four are equal.
struct ManifestCommitment {
    QString model;
    QString profile;
    QString suite;
    QByteArray valueRoot;  // 32 bytes

    bool operator==(const ManifestCommitment& o) const {
        return model == o.model && profile == o.profile && suite == o.suite && valueRoot == o.valueRoot;
    }
    bool operator!=(const ManifestCommitment& o) const { return !(*this == o); }
    QString valueRootHex() const { return QString::fromLatin1(valueRoot.toHex()); }
};

// A manifest commitment as lcn_call renders it (byte strings as lower-case hex). Nullopt, with
// `errorOut` saying why, when a field is missing or the root is not 32 bytes.
std::optional<ManifestCommitment> commitmentFromJson(const QJsonObject& commitment, QString* errorOut = nullptr);

// `intents.package_source`, the Package Manager's `package_source` `lgx` arm: the storage binding
// and that binding's locator, and the provenance object's when there is one.
struct PackageSource {
    QString storage;           // 1..128 characters
    QByteArray object;         // 1..4096 bytes
    QByteArray provenance;     // empty, or 1..4096 bytes
    bool operator==(const PackageSource& o) const {
        return storage == o.storage && object == o.object && provenance == o.provenance;
    }
};
// From a pending record's `source` as the shell's presenter wire renders it (PresenterAnswer.h:
// byte strings as lower-case hex). Nullopt with `errorOut` set when it is not an `lgx` source of the
// sizes above; an absent source is the caller's to tell apart (an empty object).
std::optional<PackageSource> sourceFromJson(const QJsonObject& source, QString* errorOut = nullptr);
// What kind of provider a Package Manager storage binding is, as managed mode wrote the bindings:
// the sheet shows a locator the way that provider reads it.
enum class BindingKind { Unknown, LocalStore, Https };
// The host of an https_fetch locator (the URL's UTF-8 bytes), in lower case, under that provider's
// rules (basecamp-fixes, 2026-12-10): `https://` only, at most 4096 bytes, no userinfo, no
// fragment; the host is the text between `https://` and the first `/`, `?` or `:`, the same host its
// allowlist checks. A DNS name only (letters, digits, `-`, `.`; an IDN as its xn-- form), at most
// 253 characters. Nullopt when the URL breaks one of these: the provider would refuse it.
std::optional<QString> httpsHost(const QByteArray& url);
// What the sheet shows for it, never a local path: for an HTTPS binding the host, then the whole
// URL (the owner's "5 yes": the sheet shows the source's host); for the local store, its digest
// shortened; for any other, the binding and the locator shortened. Nullopt when an HTTPS locator
// breaks the provider's rules: the confirmation is refused as bad-request.
// How much of an address the sheet shows: whole up to kShownUrlChars, else its first kShownUrlHead and
// last kShownUrlTail characters around an ellipsis.
inline constexpr int kShownUrlChars = 96;
inline constexpr int kShownUrlHead = 64;
inline constexpr int kShownUrlTail = 24;
std::optional<QString> sourceLabel(const PackageSource& source, BindingKind kind);

// What `package inspect` says before the sheet: the commitment the person approves, and the
// verified signer's public key (the Package Manager's `signer`, never the requester's `signer_kid`).
struct PackageInspection {
    ManifestCommitment commitment;
    QByteArray signerPublicKey;  // 48 bytes
    PackageModules modules;      // of its manifest; an installed record has none
    KeptOffer kept;              // what logosd says of it, where somebody asked
};
// From lcn_call's `package inspect` result (`{inspection: {signer, manifest_commitment, …}}`).
std::optional<PackageInspection> inspectionFromJson(const QJsonObject& result, QString* errorOut = nullptr);

// The same of package@version as it is installed, from lcn_call's `package list` records: whom the person
// is asked to trust with the shared window, and the contents an admission is bound to. Never one without
// the other.
std::optional<PackageInspection> installedInspection(const QVariantList& records, const QString& package,
                                                     const QString& version, QString* errorOut = nullptr);

// The module an installed package's instance is created for: a UI app's `backend_module`, read
// from its installed `basecamp-app-meta` artifact (logosd checks it again when it pairs the view),
// which must be one of the package's modules; otherwise the package's one module. Nullopt when the
// package declares several modules and no app metadata names one: Basecamp creates one instance
// per package. `readMeta(localPath)` returns the backend_module the metadata file names, or
// nullopt with an error.
std::optional<QString> moduleToCreate(
    const QJsonObject& installedRecord,
    const std::function<std::optional<QString>(const QString& localPath, QString* errorOut)>& readMeta,
    QString* errorOut = nullptr);

struct InstallPlan {
    QString package;
    QString version;
    ManifestCommitment approved;  // what the sheet was shown for
    QString requestKey;           // create_module's; one per approved request
    std::optional<PackageSource> source;  // as the confirmation carried it
    QByteArray signer;            // the inspection's verified signer key, shown on the sheet (F7)
    KeptOffer kept;               // what the sheet offers of what the app stored before
    std::optional<KeptState> take;  // what the person chose of it; none: the app starts empty
};

// An instance of one of the package's modules, as one reading of it says.
struct LeftInstance {
    QString instance;
    QString package;   // that it was made from, and the version; empty: from none
    QString version;
    // It has nothing of its own: no start of it was ever asked for, it was not stopped, and it did not take over what the app stored before.
    bool isUntouched = false;
    std::uint64_t revision = 0;
};

// The calls the store step makes, so tests can stand in for logosd. Each returns false or nullopt,
// with `err` set, when it fails.
struct StoreOps {
    // The versions of `package` that are installed (lcn_call `package list`); nullopt when the list
    // could not be read.
    std::function<std::optional<QStringList>(const QString& package, QString* err)> installedVersions;
    // package@version's installed record, or an empty object when it is not installed (lcn_call
    // `package list`); nullopt when the list could not be read.
    std::function<std::optional<QJsonObject>(const QString& package, const QString& version, QString* err)>
        installedRecord;
    // lcn_call `package install`, from `source` when there is one: the installed record
    // (`result.installed`).
    std::function<std::optional<QJsonObject>(const QString& package, const QString& version,
                                             const std::optional<PackageSource>& source, QString* err)>
        install;
    // lcn_call `package remove`.
    std::function<bool(const QString& package, const QString& version, QString* err)> remove;
    // [G1267, B1-C6] Pre-write trust verification of any view modules in the installed package
    // (no qt_view.config default, liblcn_stubcheck format-1 stub digest, lcn_view_kit_core
    // resource/QML checks) BEFORE any pin, instance, channel, or permission is written!
    // Null when unused (Stage-2 unit tests). Returns false with `err` to fail closed and undo.
    std::function<bool(const QString& package, const QString& version,
                       const QByteArray& expectedManifestRoot, QString* err)> verifyViewPackage;
    // The module to create for the installed record (Stage-2 single-module path).
    std::function<std::optional<QString>(const QJsonObject& installedRecord, QString* err)> module;
    // [B1A-R9] Optional multi-module selector returning ALL modules declared by the package
    // in creation order (backend(s) first, then view(s)). When null, falls back to `module`.
    std::function<std::optional<QStringList>(const QJsonObject& installedRecord, QString* err)> modules;
    // logosctl.sock `set-package-pin` with `expected_manifest_root`.
    std::function<bool(const QString& module, const QString& package, const QString& version,
                       const QByteArray& expectedRoot, QString* err)> setPin;
    // logosctl.sock `clear-package-pin`.
    std::function<bool(const QString& module, QString* err)> clearPin;
    // Whether any instance of `module` exists (the Runtime's module records).
    std::function<std::optional<bool>(const QString& module, QString* err)> hasInstance;
    // The instances of `module`, for an install that goes on over what a stopped one left (G1507); nullopt when one cannot be read.
    std::function<std::optional<std::vector<LeftInstance>>(const QString& module, QString* err)> instancesOf;
    // logosctl.sock `rc retire_module`, of the instance as it was at `revision`: one that was started since stays.
    std::function<bool(const QString& instance, std::uint64_t revision, QString* err)> retireAt;
    // logosctl.sock `rc create_module` `{request_key, module}`: the new instance's id.
    std::function<std::optional<QString>(const QString& module, const QString& requestKey, QString* err)> create;
    // logosctl.sock `upgrade-instance` from `plan.take`, once.
    std::function<TakeAnswer(const InstallPlan& plan)> take;
    // [G1268, B1-C1, B1-C6, P6-C8] Optional post-create D1 `configure-module-install` step
    // (Linux/macOS view modules + Windows both backend `"plain"` and view `"qt-host"` modules).
    std::function<bool(const QString& module, const QString& instance, QString* err)> configureInstall;
    // [P6-C8] The uninstall's calls, for taking back what a failed install made. Null when unused.
    std::optional<UninstallOps> takeBack;
    // [B1A-R9] Optional post-create/configure grant issuance across all created module instances
    // (Option A2 `grant-provider-access` for `<app>_view -> <app>_backend` + `lcn_call grant issue`
    // for statically known companion contracts like `consent_prompt` and `intents_module`).
    std::function<bool(const QJsonObject& installedRecord, const QMap<QString, QString>& createdInstances,
                       QString* err)> issueGrants;
    // [G1476] logosctl.sock `admit-group-member` for each of the package's views, with the signer and the
    // manifest root that the person approved. Null where views have programs of their own.
    std::function<bool(const InstallPlan& plan, const QMap<QString, QString>& createdInstances, QString* err)> admitViews;
};

// What the modules of an installed package have of an earlier setup, for an install that goes on over it (G1507).
struct LeftOver {
    // Nothing: no instance. Free: what an install that stopped in between made, and nobody used; it can go. Kept: a whole app, or something
    // of it that ran, was stopped, or came with another package; an install leaves it as it is. Unknown: it could not be read, and `why`.
    enum class Is { Nothing, Free, Kept, Unknown } is = Is::Nothing;
    std::vector<UninstallInstance> instances;   // the views first
    QHash<QString, std::uint64_t> revisions;    // of the reading that says so, by instance
    QString why;
};
LeftOver leftOver(const StoreOps& ops, const QString& package, const QString& version, const QStringList& modules);

enum class InstallStep { Installing, Comparing, Pinning, Creating };

struct InstallOutcome {
    bool ok = false;
    // An intents error code (`intents.error_code`) when not ok.
    QString errorCode;
    // What to tell the requester and the person; display-safe, no paths.
    QString message;
    // What only the person is told: whether an app stored something is not the requester's to know. Empty: nothing.
    QString toPerson;
    // The installed package was not the approved one.
    bool changedSinceApproval = false;
    // This install added the package, and the failure removed it again, with all that was made for it.
    bool removedAgain = false;
    // An instance of the module runs already, so its pin was left as it is (an upgrade's case).
    bool alreadyRunning = false;
    // Another version of the package is installed: this install would change it, so nothing was
    // written. That version.
    QString otherVersionInstalled;
    // The create did not report, an instance of the module may be the one it made, and the create
    // sent once more with the same request key did not report either: the package and the pin are
    // left as they are (Fable's F3). The same with `upgrade-instance`.
    bool startUnconfirmed = false;
    // The version was installed before with another manifest commitment than the one shown: no try
    // can set it up until it is uninstalled.
    bool installedDiffers = false;
    QString module;
    QString instance;
    QMap<QString, QString> instances;  // [B1A-R9] module -> created instance id for all modules
    QString viewsNotAdmitted;          // why step 7 failed; the install is ok all the same
};

// Text for a requester, with every local file path taken out (Fable's smaller point on 70b4d0a): the
// Package Manager's, lcn_call's and logosd's failure text can name a socket, a store file or a home
// directory, and none of that is the requester's to know. An absolute POSIX path of two segments or
// more, a `~/` path, a Windows drive path and a file: URL each become "<local path>"; an https URL's
// path is not one.
QString withoutPaths(const QString& text);

// The Package Manager's words, and what the person can do where there is no list of apps or an app's file is gone [G1479].
QString withWayOut(const QString& failure);

// What the person and the requester are told while version changes are off.
QString noVersionChangeYet(const QString& package);

// Fable's F5 ruling on a request that ends while the person decides. Right before the shell carries
// out an approved install or uninstall it lists the pending requests once and goes on only if the
// request is still there; a change the person approved that was made while the app that asked
// withdrew is told on screen, since nobody else hears of it.
struct ChangeNotice {
    QString title;
    QString message;
};
// The request was no longer pending: nothing was done.
ChangeNotice withdrawnBeforeChange(const QString& package, bool install);
// A1 on 8d64782: the pending list could not be read, so nothing was done and the request was answered
// failed. It does not say the app withdrew: that is not known.
ChangeNotice uncheckedBeforeChange(const QString& package, bool install);
// The change was made (`made`) and its answer was not taken (`taken` false): what to tell the person.
// Nullopt when there is nothing to tell.
std::optional<ChangeNotice> madeButNotHeard(const QString& package, bool install, bool made, bool taken);
// `toPerson` with its title, which does not say that the app is not set up where that is not known.
std::optional<ChangeNotice> onlyForThePerson(const InstallOutcome& outcome);
// The same for a request of the shell's own, whose end no app hears: why the app is not set up. Nullopt when it is.
std::optional<ChangeNotice> toldWhole(const InstallOutcome& outcome);

// What the shell does with the person's answer to a confirmation (Fable's smaller points on
// 70b4d0a, the first). A confirm_install from intents_module is "store-ordered": the approval is
// what installs, so it runs the store step for the inspected plan. Approved with no plan held, it
// answers `failed`: never a plain approval. Anything else (a denial, an uninstall's approval, a
// request on the in-shell broker) is answered as it is.
enum class ConfirmRoute { StoreStep, FailClosed, AsIs };
ConfirmRoute routeAnswer(bool approved, bool storeOrdered, bool planHeld);

// The refusal for a package confirmation the shell does not take while it offers no version
// change (`versionChangesOffered` false: under Logos Core): `basecamp.confirm_upgrade`. Nullopt for
// any other, so install and uninstall go on.
std::optional<QString> confirmationRefusal(const QString& intent, const QString& package, bool versionChangesOffered);

// The approved install, in the order above. `progress` is told each step as it starts.
InstallOutcome runApprovedInstall(const StoreOps& ops, const InstallPlan& plan,
                                  const std::function<void(InstallStep)>& progress = {});

}  // namespace logos::lcn
