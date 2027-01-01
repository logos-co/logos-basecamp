#include "StoreOrder.h"

#include <QJsonArray>
#include <QStringList>
#include <QRegularExpression>

namespace logos::lcn {

namespace {

void setError(QString* errorOut, const QString& text) {
    if (errorOut) *errorOut = text;
}

std::optional<QByteArray> hexBytes(const QJsonValue& v, int size) {
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]*$"));
    const QString s = v.toString();
    if (s.size() != size * 2 || !hex.match(s).hasMatch()) return std::nullopt;
    return QByteArray::fromHex(s.toLatin1());
}

}  // namespace

std::optional<PackageSource> sourceFromJson(const QJsonObject& source, QString* errorOut) {
    static const QRegularExpression hex(QStringLiteral("^([0-9a-f]{2})+$"));
    const QString storage = source.value(QStringLiteral("storage")).toString();
    const QString object = source.value(QStringLiteral("object")).toString();
    const QJsonValue provenance = source.value(QStringLiteral("provenance_object"));
    const bool provenanceOk = provenance.isUndefined()
        || (provenance.isString() && hex.match(provenance.toString()).hasMatch()
            && provenance.toString().size() <= 8192);
    if (source.value(QStringLiteral("kind")).toString() != QLatin1String("lgx") || storage.isEmpty()
        || storage.size() > 128 || !hex.match(object).hasMatch() || object.size() > 8192 || !provenanceOk) {
        setError(errorOut, QStringLiteral("the package source is not one the Package Manager takes"));
        return std::nullopt;
    }
    PackageSource out;
    out.storage = storage;
    out.object = QByteArray::fromHex(object.toLatin1());
    if (provenance.isString()) out.provenance = QByteArray::fromHex(provenance.toString().toLatin1());
    return out;
}

std::optional<QString> httpsHost(const QByteArray& url) {
    static const QByteArray scheme("https://");
    if (url.size() > 4096 || !url.startsWith(scheme) || url.contains('#')) return std::nullopt;
    for (const char c : url)
        if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7e) return std::nullopt;
    const QByteArray rest = url.mid(scheme.size());
    qsizetype end = rest.size();
    for (const char stop : {'/', '?', ':'}) {
        const qsizetype at = rest.indexOf(stop);
        if (at >= 0 && at < end) end = at;
    }
    const QByteArray authority = rest.left(rest.indexOf('/') >= 0 ? rest.indexOf('/') : rest.size());
    if (authority.contains('@')) return std::nullopt;  // userinfo
    const QString host = QString::fromLatin1(rest.left(end)).toLower();
    static const QRegularExpression dns(QStringLiteral("^[a-z0-9]([a-z0-9-]*[a-z0-9])?(\\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)*$"));
    if (host.isEmpty() || host.size() > 253 || !dns.match(host).hasMatch()) return std::nullopt;
    return host;
}

std::optional<QString> sourceLabel(const PackageSource& source, BindingKind kind) {
    const QString locator = QString::fromLatin1(source.object.toHex());
    const QString shortLocator = locator.size() > 16 ? locator.left(16) + QStringLiteral("…") : locator;
    switch (kind) {
    case BindingKind::Https: {
        const auto host = httpsHost(source.object);
        if (!host) return std::nullopt;
        // The host first, then the URL, shortened in the middle past kShownUrlChars (Fable's smaller
        // point on 70b4d0a): its start and its end (the file) stay. Printable ASCII, so any cut is
        // between characters.
        const QString url = QString::fromLatin1(source.object);
        const QString shown = url.size() <= kShownUrlChars
            ? url
            : url.left(kShownUrlHead) + QStringLiteral("…") + url.right(kShownUrlTail);
        return QStringLiteral("%1 (%2)").arg(*host, shown);
    }
    case BindingKind::LocalStore:
        return QStringLiteral("the package store on this device (%1)").arg(shortLocator);
    case BindingKind::Unknown:
        break;
    }
    return QStringLiteral("%1, %2").arg(source.storage, shortLocator);
}

std::optional<ManifestCommitment> commitmentFromJson(const QJsonObject& c, QString* errorOut) {
    ManifestCommitment m;
    m.model = c.value(QStringLiteral("commitment_model")).toString();
    m.profile = c.value(QStringLiteral("hash_profile")).toString();
    m.suite = c.value(QStringLiteral("hash_suite")).toString();
    const auto root = hexBytes(c.value(QStringLiteral("value_root")), 32);
    if (m.model.isEmpty() || m.profile.isEmpty() || m.suite.isEmpty() || !root) {
        setError(errorOut, QStringLiteral("the package's manifest commitment is incomplete"));
        return std::nullopt;
    }
    m.valueRoot = *root;
    return m;
}

std::optional<PackageInspection> inspectionFromJson(const QJsonObject& result, QString* errorOut) {
    const QJsonObject inspection = result.value(QStringLiteral("inspection")).toObject();
    if (inspection.isEmpty()) {
        setError(errorOut, QStringLiteral("the Package Manager gave no inspection"));
        return std::nullopt;
    }
    PackageInspection out;
    const auto c = commitmentFromJson(inspection.value(QStringLiteral("manifest_commitment")).toObject(), errorOut);
    if (!c) return std::nullopt;
    out.commitment = *c;
    const auto key =
        hexBytes(inspection.value(QStringLiteral("signer")).toObject().value(QStringLiteral("public_key")), 48);
    if (!key) {
        setError(errorOut, QStringLiteral("the package's signer is missing"));
        return std::nullopt;
    }
    out.signerPublicKey = *key;
    out.modules = modulesIn(inspection.value(QStringLiteral("manifest")).toObject());
    return out;
}

std::optional<PackageInspection> installedInspection(const QVariantList& records, const QString& package,
                                                     const QString& version, QString* errorOut) {
    for (const QVariant& v : records) {
        const QJsonObject record = QJsonObject::fromVariantMap(v.toMap());
        const QJsonObject id = record.value(QStringLiteral("identity")).toObject();
        if (id.value(QStringLiteral("package")).toString() == package
            && id.value(QStringLiteral("version")).toString() == version)
            return inspectionFromJson(QJsonObject{{QStringLiteral("inspection"), record}}, errorOut);
    }
    setError(errorOut, QStringLiteral("the Package Manager has no record of %1 %2").arg(package, version));
    return std::nullopt;
}

std::optional<QString> moduleToCreate(
    const QJsonObject& record,
    const std::function<std::optional<QString>(const QString& localPath, QString* errorOut)>& readMeta,
    QString* errorOut) {
    QStringList modules;
    for (const QJsonValue& m : record.value(QStringLiteral("modules")).toArray()) {
        const QString name = m.toObject().value(QStringLiteral("module")).toString();
        if (!name.isEmpty()) modules << name;
    }
    for (const QJsonValue& a : record.value(QStringLiteral("artifacts")).toArray()) {
        const QJsonObject art = a.toObject();
        if (art.value(QStringLiteral("id")).toString() != QLatin1String("basecamp-app-meta")) continue;
        const QString path = art.value(QStringLiteral("local_path")).toString();
        if (path.isEmpty() || !readMeta) {
            setError(errorOut, QStringLiteral("the app's metadata is not readable"));
            return std::nullopt;
        }
        QString metaErr;
        const auto backend = readMeta(path, &metaErr);
        if (!backend || backend->isEmpty()) {
            setError(errorOut, QStringLiteral("the app's metadata names no backend module: %1").arg(metaErr));
            return std::nullopt;
        }
        if (!modules.contains(*backend)) {
            setError(errorOut, QStringLiteral("the app's metadata names %1, which the package does not declare")
                                   .arg(*backend));
            return std::nullopt;
        }
        return backend;
    }
    if (modules.size() == 1) return modules.first();
    setError(errorOut, modules.isEmpty()
                           ? QStringLiteral("the package declares no module")
                           : QStringLiteral("the package declares %1 modules and no app metadata names one")
                                 .arg(modules.size()));
    return std::nullopt;
}

QString noVersionChangeYet(const QString& package) {
    return QStringLiteral("Logos Basecamp can't change the version of an installed app yet, so %1 stays at the "
                          "version it has.")
        .arg(package.isEmpty() ? QStringLiteral("the app") : package);
}

QString withoutPaths(const QString& text) {
    // Not after a word character, a dot, a colon or a slash, so `https://host/a/b`, `a/b` and
    // `x.y/z` are left as they are.
    static const QRegularExpression posix(QStringLiteral(R"((?<![\w.:/~])/[^\s/:'"`,;()]+(?:/[^\s/:'"`,;()]*)+)"));
    static const QRegularExpression home(QStringLiteral(R"((?<![\w.:/])~/[^\s'"`,;()]*)"));
    static const QRegularExpression windows(QStringLiteral(R"((?<![\w])[A-Za-z]:\\[^\s'"`,;()]*)"));
    static const QRegularExpression fileUrl(QStringLiteral(R"(file://[^\s'"`,;()]*)"), QRegularExpression::CaseInsensitiveOption);
    QString out = text;
    out.replace(fileUrl, QStringLiteral("<local path>"));
    out.replace(posix, QStringLiteral("<local path>"));
    out.replace(home, QStringLiteral("<local path>"));
    out.replace(windows, QStringLiteral("<local path>"));
    return out;
}

QString withWayOut(const QString& failure) {
    if (!failure.contains(QLatin1String("package-unavailable"))) return failure;
    // Core does not say yet which of the two it is, nor why a server's list cannot be read (its G1455) [G1486].
    if (failure.contains(QLatin1String("no catalog is in use")))
        return failure + QStringLiteral(". There is no list of apps yet, or it cannot be read. If there is no list yet, add one in the settings, under "
                                        "\"Package Repositories\": \"Add an offline catalogue\". If it comes from a server, check the internet "
                                        "connection. If that works, this computer may not trust the server's certificate.");
    // The store has no such file or cannot reach it, when the package is looked at, or when its archive is read a second time.
    if (failure.contains(QLatin1String("answered unavailable")) || failure.contains(QLatin1String("its archive is not available")))
        return failure + QStringLiteral(". The app's file cannot be read. If the app comes from a server, check the internet connection. If that works, "
                                        "this computer may not trust the server's certificate. If the app is from an offline catalogue, add the "
                                        "catalogue again in the settings, under \"Package Repositories\".");
    return failure;
}

ChangeNotice withdrawnBeforeChange(const QString& package, bool install) {
    const QString name = package.isEmpty() ? QStringLiteral("The app") : package;
    return install ? ChangeNotice{QStringLiteral("Not installed"),
                                  QStringLiteral("The app that asked withdrew its request before it was carried out, so "
                                                 "%1 was not installed.").arg(name)}
                   : ChangeNotice{QStringLiteral("Not uninstalled"),
                                  QStringLiteral("The app that asked withdrew its request before it was carried out, so "
                                                 "%1 was not uninstalled.").arg(name)};
}

ChangeNotice uncheckedBeforeChange(const QString& package, bool install) {
    const QString name = package.isEmpty() ? QStringLiteral("The app") : package;
    const QString what = install ? QStringLiteral("installed") : QStringLiteral("uninstalled");
    return ChangeNotice{install ? QStringLiteral("Not installed") : QStringLiteral("Not uninstalled"),
                        QStringLiteral("Logos Basecamp could not check that the request was still open, so %1 was "
                                       "not %2. The app that asked was told it failed.").arg(name, what)};
}

std::optional<ChangeNotice> madeButNotHeard(const QString& package, bool install, bool made, bool taken) {
    if (!made || taken) return std::nullopt;
    const QString name = package.isEmpty() ? QStringLiteral("The app") : package;
    return install ? ChangeNotice{QStringLiteral("Installed"),
                                  QStringLiteral("%1 was installed and started as you approved. The app that asked had "
                                                 "withdrawn its request by then, so it was not told.").arg(name)}
                   : ChangeNotice{QStringLiteral("Uninstalled"),
                                  QStringLiteral("%1 was uninstalled as you approved. The app that asked had withdrawn "
                                                 "its request by then, so it was not told.").arg(name)};
}

static QString titleOf(const InstallOutcome& outcome) {
    return outcome.startUnconfirmed ? QStringLiteral("Logos Basecamp — Setup Not Confirmed")
                                    : QStringLiteral("Logos Basecamp — Couldn't Set Up App");
}

std::optional<ChangeNotice> onlyForThePerson(const InstallOutcome& outcome) {
    if (outcome.toPerson.isEmpty()) return std::nullopt;
    return ChangeNotice{titleOf(outcome), outcome.toPerson};
}

std::optional<ChangeNotice> toldWhole(const InstallOutcome& outcome) {
    if (outcome.ok) return std::nullopt;
    return ChangeNotice{titleOf(outcome), outcome.toPerson.isEmpty() ? withoutPaths(outcome.message) : outcome.toPerson};
}

LeftOver leftOver(const StoreOps& ops, const QString& package, const QString& version, const QStringList& modules) {
    LeftOver left;
    QStringList set;   // the modules with an instance
    for (const QString& module : modules) {
        const auto has = ops.hasInstance(module, &left.why);
        if (!has) {
            left.is = LeftOver::Is::Unknown;
            return left;
        }
        if (*has) set << module;
    }
    if (set.isEmpty()) return left;
    left.is = LeftOver::Is::Kept;
    if (set.size() == modules.size() || !ops.instancesOf || !ops.retireAt || !ops.takeBack) return left;
    for (auto m = set.crbegin(); m != set.crend(); ++m) {
        const auto instances = ops.instancesOf(*m, &left.why);
        if (!instances) {
            left.is = LeftOver::Is::Unknown;
            return left;
        }
        for (const LeftInstance& i : *instances) {
            if (!i.isUntouched || i.package != package || i.version != version) return left;
            left.instances.push_back({i.instance, *m});
            left.revisions.insert(i.instance, i.revision);
        }
    }
    left.is = LeftOver::Is::Free;
    return left;
}

ConfirmRoute routeAnswer(bool approved, bool storeOrdered, bool planHeld) {
    if (!approved) return ConfirmRoute::AsIs;
    if (planHeld) return ConfirmRoute::StoreStep;
    return storeOrdered ? ConfirmRoute::FailClosed : ConfirmRoute::AsIs;
}

std::optional<QString> confirmationRefusal(const QString& intent, const QString& package, bool versionChangesOffered) {
    if (!versionChangesOffered && intent == QLatin1String("basecamp.confirm_upgrade")) return noVersionChangeYet(package);
    return std::nullopt;
}

InstallOutcome runApprovedInstall(const StoreOps& ops, const InstallPlan& plan,
                                  const std::function<void(InstallStep)>& progress) {
    InstallOutcome out;
    auto step = [&](InstallStep s) {
        if (progress) progress(s);
    };
    auto fail = [&](const QString& code, const QString& message) {
        out.ok = false;
        out.errorCode = code;
        out.message = withWayOut(withoutPaths(message));  // display-safe: it carries the node's own failure text
        return out;
    };

    // Before anything is written: was this exact version here already? Only what this install
    // added is removed again on a failure.
    QString err;
    // Another version installed: this one would move the module's pin to it, a version change the
    // shell does not offer yet. Nothing is written.
    const auto versions = ops.installedVersions(plan.package, &err);
    if (!versions) return fail(QStringLiteral("failed"), QStringLiteral("The installed packages could not be read: %1").arg(err));
    for (const QString& v : *versions) {
        if (v == plan.version) continue;
        out.otherVersionInstalled = v;
        return fail(QStringLiteral("failed"), noVersionChangeYet(plan.package));
    }
    const auto before = ops.installedRecord(plan.package, plan.version, &err);
    if (!before) return fail(QStringLiteral("failed"), QStringLiteral("The installed packages could not be read: %1").arg(err));
    const bool added = before->isEmpty();
    auto undo = [&]() {
        if (!added) return;
        QString rmErr;
        out.removedAgain = ops.remove(plan.package, plan.version, &rmErr);
    };
    // When the installed record is not the plan's (Fable's smaller point): what the Package Manager
    // says it installed goes, not the plan's identity. Another version of the package was not here
    // before (checked above), so this step added it. A record that names another package is left
    // alone, since nothing says this step added that one; the plan's own version goes if it is here.
    auto undoInstalled = [&](const QJsonObject& id) {
        if (!added) return;
        QStringList versions;
        const QString idVersion = id.value(QStringLiteral("version")).toString();
        if (id.value(QStringLiteral("package")).toString() == plan.package && !idVersion.isEmpty())
            versions << idVersion;
        if (!versions.contains(plan.version)) {
            QString listErr;
            const auto now = ops.installedRecord(plan.package, plan.version, &listErr);
            if (!now || !now->isEmpty()) versions << plan.version;  // unreadable: removed, as before
        }
        out.removedAgain = !versions.isEmpty();
        for (const QString& v : versions) {
            QString rmErr;
            out.removedAgain = ops.remove(plan.package, v, &rmErr) && out.removedAgain;
        }
    };

    // 1. Install, through lcn_call; a version installed already is compared as it is.
    std::optional<QJsonObject> record = *before;
    if (added) {
        step(InstallStep::Installing);
        record = ops.install(plan.package, plan.version, plan.source, &err);
        if (!record || record->isEmpty())
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 was not installed: %3").arg(plan.package, plan.version, err));
    }

    // 2. The installed package is the one the sheet was shown for, or nothing is created.
    step(InstallStep::Comparing);
    const QJsonObject identity = record->value(QStringLiteral("identity")).toObject();
    const auto installed = commitmentFromJson(record->value(QStringLiteral("manifest_commitment")).toObject(), &err);
    // One manifest can come under another accepted key (PM l.433, l.542), and the sheet named this one [G1476].
    const bool otherSigner = !plan.signer.isEmpty()
        && hexBytes(record->value(QStringLiteral("signer")).toObject().value(QStringLiteral("public_key")), 48) != plan.signer;
    if (identity.value(QStringLiteral("package")).toString() != plan.package
        || identity.value(QStringLiteral("version")).toString() != plan.version || !installed
        || *installed != plan.approved || otherSigner) {
        out.changedSinceApproval = true;
        if (!added) {
            // Installed before as another build than the one shown: every new try would compare the
            // same two and end here (Fable's smaller point). Say the way out.
            out.installedDiffers = true;
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 is installed already, but as another build than the one you were shown; "
                                       "nothing was set up. Uninstall %1 first, then install it again.")
                            .arg(plan.package, plan.version));
        }
        undoInstalled(identity);
        return fail(QStringLiteral("failed"),
                    QStringLiteral("%1 %2 changed after it was approved; nothing was set up. Ask again to see it as it is now.")
                        .arg(plan.package, plan.version));
    }

    // 2b. [G1267, B1-C6] Pre-write view package verification (stub digest, no qt_view.config
    //     default, QML resource/folder/AST checks) BEFORE ANY protected write (pin/create/D1)!
    if (ops.verifyViewPackage) {
        QString verErr;
        if (!ops.verifyViewPackage(plan.package, plan.version, plan.approved.valueRoot, &verErr)) {
            undo();
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 failed security verification: %3")
                            .arg(plan.package, plan.version, verErr));
        }
    }

    QStringList targetModules;
    if (ops.modules) {
        const auto mods = ops.modules(*record, &err);
        if (!mods || mods->isEmpty()) {
            undo();
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 cannot be set up: %3").arg(plan.package, plan.version, err));
        }
        targetModules = *mods;
    } else {
        const auto module = ops.module(*record, &err);
        if (!module) {
            undo();
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 cannot be set up: %3").arg(plan.package, plan.version, err));
        }
        targetModules << *module;
    }
    out.module = targetModules.first();
    if (plan.take && !targetModules.contains(plan.take->module)) {   // the sheet offers nothing else
        undo();
        out.toPerson = QStringLiteral("%1 was not set up. ").arg(plan.package) + whyNotUsed(plan.package, {});
        return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 was not set up.").arg(plan.package, plan.version));
    }

    // A running instance of ANY target module keeps its pin: moving it under the app is an
    // upgrade, which closes the app's screen and stops it first (Fable's order) and is not built.
    const LeftOver left = leftOver(ops, plan.package, plan.version, targetModules);
    if (left.is == LeftOver::Is::Unknown) {
        undo();
        return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 cannot be set up: %3").arg(plan.package, plan.version, left.why));
    }
    if (left.is == LeftOver::Is::Kept || (added && left.is == LeftOver::Is::Free)) {
        out.alreadyRunning = true;
        undo();
        return fail(QStringLiteral("failed"),
                    (added ? QStringLiteral("%1 is running already; changing a running app's version is not supported yet.")
                           : QStringLiteral("%1 is set up already, and nothing was changed. If it does not open, "
                                            "uninstall it, then install it again."))
                        .arg(plan.package));
    }
    if (left.is == LeftOver::Is::Free) {   // it goes, and this install begins anew (G1507)
        UninstallOps away = *ops.takeBack;
        away.stop = nullptr;   // a stopped instance is not untouched any more: the next try would leave it
        away.removePackage = nullptr;
        away.retire = [&](const QString& instance, QString* why) { return ops.retireAt(instance, left.revisions.value(instance), why); };
        away.retireTries = 1;   // a revision does not come back
        QString why;
        if (!runUninstall(left.instances, plan.package, plan.version, away, &why))
            return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 was not set up: what was left of an earlier try could not be taken away: %3")
                                                      .arg(plan.package, plan.version, why));
    }

    // 3. Pin EVERY target module with the approved manifest root before creating any instance.
    step(InstallStep::Pinning);
    QStringList pinnedModules;
    for (const QString& mod : targetModules) {
        if (!ops.setPin(mod, plan.package, plan.version, plan.approved.valueRoot, &err)) {
            for (int i = pinnedModules.size() - 1; i >= 0; --i) {
                QString pinErr;
                (void)ops.clearPin(pinnedModules.at(i), &pinErr);
            }
            undo();
            return fail(QStringLiteral("failed"),
                        QStringLiteral("%1 %2 cannot be set up: %3").arg(plan.package, plan.version, err));
        }
        pinnedModules << mod;
    }

    // 4. Create EVERY target module instance (backend(s) first, then view(s)).
    step(InstallStep::Creating);
    QMap<QString, QString> createdInstances;
    // From here on a failure takes back what this install made, and nothing else: its instances, the views
    // first, with their configuration, grants and pins, then the package if this install added it. The failure's
    // message where all of it is gone. Where not, what the person has to do stands before the reasons: an app
    // that shows the message has its first 256 characters (PresenterAnswer.h).
    auto takeBack = [&](const QString& message) -> QString {
        if (!ops.takeBack) return message;
        std::vector<UninstallInstance> made;
        for (auto m = targetModules.crbegin(); m != targetModules.crend(); ++m)
            if (createdInstances.contains(*m)) made.push_back({createdInstances.value(*m), *m});
        UninstallOps undoOps = *ops.takeBack;
        if (!added) undoOps.removePackage = nullptr;
        QString why;
        const bool all = runUninstall(made, plan.package, plan.version, undoOps, &why);
        out.removedAgain = added && all;
        if (all) return message;
        const auto sentence = [](const QString& s) { return s.endsWith(QLatin1Char('.')) ? s : s + QLatin1Char('.'); };
        return QStringLiteral("If %1 is still shown as installed, uninstall it before you install it again. %2 "
                              "Not all of what it had set up could be taken back: %3")
            .arg(plan.package, sentence(message), sentence(why));
    };
    // Nothing runs the module that was to be made: the pins of those without an instance go, and then what there is.
    auto notMade = [&](const QString& message) -> QString {
        bool allUnpinned = true;
        QString lastPinErr;
        for (int i = pinnedModules.size() - 1; i >= 0; --i) {
            const QString& pm = pinnedModules.at(i);
            if (createdInstances.contains(pm)) continue;
            QString pinErr;
            if (!ops.clearPin(pm, &pinErr)) {
                allUnpinned = false;
                lastPinErr = pinErr;
            }
        }
        const QString start = message.endsWith(QLatin1Char('.')) ? message.chopped(1) : message;
        const QString said = allUnpinned ? message : QStringLiteral("%1. Its pin could not be cleared: %2").arg(start, lastPinErr);
        if (!createdInstances.isEmpty()) return takeBack(said);
        undo();
        return said;
    };
    // What the app stored before comes into the instance that logosd makes of `mod` [G1505 in logosd]. True: it did. False: it is not set up,
    // and `said` tells why; an `instance` then has the state and could not be finished. None: that is not known, also after it was asked twice.
    auto takeKept = [&](const QString& mod, QString* instance, QString* said) -> std::optional<bool> {
        for (bool isAgain = false;; isAgain = true) {
            const TakeAnswer a = ops.take ? ops.take(plan) : TakeAnswer{.is = TakeAnswer::Is::Failed, .why = QStringLiteral("not available")};
            if (a.is == TakeAnswer::Is::Moved || a.is == TakeAnswer::Is::Unfinished) *instance = a.instance;
            if (a.is == TakeAnswer::Is::Moved) return true;
            if (a.is == TakeAnswer::Is::Unfinished) *said = QStringLiteral(": ") + a.why;
            const bool isThere = !instance->isEmpty();
            if (a.is == TakeAnswer::Is::NotAllowed && !isThere) {
                *said = QStringLiteral(". ") + whyNotUsed(plan.package, a.refusal.value_or(KeptRefusal{}));
                return false;
            }
            if (a.is == TakeAnswer::Is::Failed && !isThere) {
                // It changed nothing, and that is all it says. After a question without an answer, that one may be under way ("not now"), or
                // have made the instance: there was none before.
                QString listErr;
                const std::optional<bool> made = !isAgain ? false : a.notNow ? std::nullopt : ops.hasInstance(mod, &listErr);
                if (made && !*made) {
                    *said = a.notNow ? QStringLiteral(". Try again in a moment.") : QStringLiteral(": ") + a.why;
                    return false;
                }
            }
            if (isAgain) return isThere ? std::optional<bool>(false) : std::nullopt;
        }
    };
    for (const QString& mod : targetModules) {
        if (plan.take && plan.take->module == mod) {
            QString instance, said;
            const auto isTaken = takeKept(mod, &instance, &said);
            if (!isTaken) {
                out.startUnconfirmed = true;
                out.toPerson = QStringLiteral("Logos Basecamp cannot tell yet whether %1 was set up. Open it in a moment.").arg(plan.package);
                return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 is installed, but whether it started could not be confirmed. "
                                                                     "Nothing was removed.").arg(plan.package, plan.version));
            }
            if (!*isTaken) {
                // logosd's next start would finish its own part of it, and not the steps below. Retired, it leaves the state for the next install.
                if (!instance.isEmpty()) createdInstances.insert(mod, instance);
                out.toPerson = withWayOut(withoutPaths(notMade(QStringLiteral("%1 was not set up%2").arg(plan.package, said))));
                return fail(QStringLiteral("failed"), QStringLiteral("%1 %2 was not set up.").arg(plan.package, plan.version));
            }
            createdInstances.insert(mod, instance);
            continue;
        }
        const QString reqKey = (targetModules.size() == 1)
            ? plan.requestKey
            : QStringLiteral("%1:%2").arg(plan.requestKey, mod);
        auto instance = ops.create(mod, reqKey, &err);
        if (!instance || instance->isEmpty()) {
            const QString why = err;
            QString e2;
            const auto others = ops.hasInstance(mod, &e2);
            if (others && !*others) {
                return fail(QStringLiteral("failed"),
                            notMade(QStringLiteral("%1 %2 was not started: %3").arg(plan.package, plan.version, why)));
            }
            // An instance may have landed with its answer lost (Fable's F3): replay once with
            // the same request key.
            QString e3;
            instance = ops.create(mod, reqKey, &e3);
            if (!instance || instance->isEmpty()) {
                out.startUnconfirmed = true;
                return fail(QStringLiteral("failed"),
                            QStringLiteral("%1 %2 is installed, but whether it started could not be confirmed: %3. "
                                           "Nothing was removed.")
                                .arg(plan.package, plan.version, e3.isEmpty() ? why : e3));
            }
        }
        createdInstances.insert(mod, *instance);
    }

    // 5. Run D1 `configure-module-install` on every created module (Windows: both backend `"plain"`
    //    and view `"qt-host"`; POSIX: view modules).
    if (ops.configureInstall) {
        for (const QString& mod : targetModules) {
            QString cfgErr;
            if (!ops.configureInstall(mod, createdInstances.value(mod), &cfgErr)) {
                return fail(QStringLiteral("failed"),
                            takeBack(QStringLiteral("%1 %2 was not set up: %3 could not be configured: %4.")
                                         .arg(plan.package, plan.version, mod, cfgErr)));
            }
        }
    }

    // 6. [B1A-R9, P6-C8] Issue per-install CA grants (`Option A2` `grant-provider-access` for
    //    `<app>_view -> <app>_backend` + `lcn_call grant issue` for companion contracts).
    if (ops.issueGrants) {
        QString grantErr;
        if (!ops.issueGrants(*record, createdInstances, &grantErr)) {
            return fail(QStringLiteral("failed"),
                        takeBack(QStringLiteral("%1 %2 was not set up: it could not be given its permissions: %3.")
                                     .arg(plan.package, plan.version, grantErr)));
        }
    }

    // 7. [G1476] After the pins and the configuration, which logosd looks at, and before any start.
    if (ops.admitViews) {
        QString admitErr;
        if (!ops.admitViews(plan, createdInstances, &admitErr))
            out.viewsNotAdmitted = admitErr.isEmpty() ? QStringLiteral("no reason given") : admitErr;
    }

    out.ok = true;
    out.instance = createdInstances.value(targetModules.first());
    out.instances = std::move(createdInstances);
    return out;
}

}  // namespace logos::lcn
