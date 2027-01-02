#include "LcnCoreRuntime.h"
#include "LateStop.h"

#include "ModuleList.h"
#include "PackagePages.h"
#include "ShortSocketDir.h"
#include "ViewPackageVerifier.h"
#include "WorkerThreads.h"
#include "../utils/LogosBasecampPaths.h"
#include "../interfaces/DefaultApps.h"
#include "../utils/BasecampAppMeta.h"
#include "../views/ViewHostConfinement.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/Trust.hpp>
#include <logos/qt/cbor_variant.hpp>
#include <logos/sdk/cbor.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cstring>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

// [IMPL] How long one of the later questions for logosd's first answer stays open. It costs one of logosd's connections.
constexpr int kLateAnswerMs = 30000;

const QString kNoAnswerYet = QStringLiteral("logosd has not answered since Basecamp started. Try again in a moment.");

void setErr(QString* errorOut, const QString& text) {
    if (errorOut) *errorOut = text;
}

constexpr const char* kSharedLibExt =
#if defined(Q_OS_WIN)
    ".dll";
#elif defined(Q_OS_MAC)
    ".dylib";
#else
    ".so";
#endif

bool writeFile0600(const QString& path, std::span<const std::uint8_t> data, QString* errOut) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errOut) *errOut = QStringLiteral("Failed to open %1: %2").arg(path, f.errorString());
        return false;
    }
    const qint64 written = f.write(reinterpret_cast<const char*>(data.data()),
                                   static_cast<qint64>(data.size()));
    f.close();
    if (written != static_cast<qint64>(data.size())) {
        if (errOut) *errOut = QStringLiteral("Short write to %1").arg(path);
        return false;
    }
#ifdef Q_OS_UNIX
    ::chmod(QFile::encodeName(path).constData(), 0600);
#endif
    return true;
}

// Whether `path` names nothing, or an empty directory: what `logosctl init` accepts.
bool sessionDirAbsentOrEmpty(const QString& path) {
    const QFileInfo fi(path);
    if (!fi.exists() && !fi.isSymLink()) return true;
    if (!fi.isDir() || fi.isSymLink()) return false;
    return QDir(path).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
}

bool ensurePrivateDir(const QString& path) {
    if (!QDir().mkpath(path)) return false;
#ifdef Q_OS_UNIX
    ::chmod(QFile::encodeName(path).constData(), 0700);
#endif
    return true;
}

std::optional<std::vector<std::uint8_t>> blake3File(const QString& path) {
    auto d = logos::installer::hash::blake3_256_file(path.toStdString());
    if (!d) return std::nullopt;
    return std::vector<std::uint8_t>(d->begin(), d->end());
}

Value makeArtifactMap(const QString& id, const QString& path, const std::vector<std::uint8_t>& hash32) {
    return Value::map({
        Entry{Value::text("hash"), Value::bytes(hash32)},
        Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
        Entry{Value::text("id"), Value::text(id.toStdString())},
        Entry{Value::text("local_path"), Value::text(path.toStdString())},
    });
}

// Builds a minimal valid empty `logos-core-nim.catalog.v1` CBOR document (`catalog.cddl`).
std::vector<std::uint8_t> buildEmptyCatalogCbor() {
    Value cat = Value::map({
        Entry{Value::text("entries"), Value::array({})},
        Entry{Value::text("format"), Value::text("logos-core-nim.catalog.v1")},
        Entry{Value::text("sequence"), Value::uint(1)},
    });
    return logos::sdk::cbor::encode(cat);
}

// Schema roots & configuration declaration for the companion `lcn_local_store` module
// (matches `logos_daemon/local_store/{declaration,lcn_local_store_kit}.nim`).
constexpr std::array<std::uint8_t, 32> kLocalStorePrimaryRoot = {
    0xD1, 0x85, 0x8B, 0xB1, 0x74, 0x11, 0x0E, 0xB6, 0x64, 0x8B, 0xD2, 0x6E, 0x88, 0xE3, 0xB2, 0x37,
    0x9C, 0x07, 0x6C, 0xF1, 0x7B, 0x37, 0x38, 0x7E, 0x2D, 0xDE, 0x29, 0xE1, 0xBA, 0xDF, 0x45, 0xD7,
};
constexpr std::array<std::uint8_t, 32> kLcnStorageFetchRoot = {
    0x09, 0xF7, 0x84, 0xC9, 0x25, 0x59, 0xEE, 0x90, 0xDC, 0xBF, 0x3A, 0x47, 0x24, 0x8F, 0xDA, 0xAF,
    0x64, 0xAB, 0xBF, 0xC2, 0x9B, 0x76, 0x6D, 0xC5, 0x11, 0xED, 0xBD, 0x95, 0x87, 0xE7, 0x24, 0x29,
};
constexpr std::array<std::uint8_t, 32> kLocalStoreCfgSchemaRoot = {
    0x0C, 0x55, 0x6F, 0xED, 0x2C, 0x8E, 0x7E, 0x15, 0xA6, 0x95, 0x57, 0x73, 0x2D, 0xF1, 0xDE, 0x66,
    0x74, 0x94, 0xD4, 0x56, 0x9F, 0x56, 0x17, 0xED, 0x80, 0x7A, 0x4E, 0x56, 0xB0, 0x14, 0x9E, 0x0C,
};
constexpr std::array<std::uint8_t, 32> kLocalStoreCfgSubtreeRoot = {
    0x66, 0x1F, 0x8F, 0xC9, 0x6F, 0x67, 0x77, 0x8A, 0x17, 0x51, 0x59, 0x16, 0xBD, 0x73, 0x2F, 0x44,
    0x4A, 0x56, 0x1F, 0x76, 0x30, 0x38, 0x18, 0xD1, 0x5E, 0x33, 0x25, 0x0E, 0x6A, 0x77, 0x87, 0x43,
};
constexpr const char* kLocalStoreConfigDoc =
    "; lcn_local_store configuration: read-only content-addressed objects directory.\n"
    "; A supporting schema, resolved against itself and the common schema only.\n"
    "; The instance reads it once, at initialization (startup-only).\n"
    "\n"
    "lcn_local_store.configuration = {\n"
    "  ; Absolute path to the read-only content-addressed objects directory.\n"
    "  root: tstr .size (1..4096),\n"
    "}\n";

Value makeSchemaCommitment(std::span<const std::uint8_t> schemaRoot) {
    return Value::map({
        Entry{Value::text("commitment_model"), Value::text("logos.commitment-model.2026-10")},
        Entry{Value::text("hash_profile"), Value::text("logos.hash-profile.2026-08.choice-index")},
        Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
        Entry{Value::text("schema_root"),
              Value::bytes(std::vector<std::uint8_t>(schemaRoot.begin(), schemaRoot.end()))},
    });
}

std::vector<std::uint8_t> buildLocalStoreConfigDeclCbor() {
    Value decl = Value::map({
        Entry{Value::text("schema"),
              Value::map({
                  Entry{Value::text("document"), Value::text(kLocalStoreConfigDoc)},
                  Entry{Value::text("root"), Value::text("lcn_local_store.configuration")},
                  Entry{Value::text("schema_commitment"),
                        Value::map({
                            Entry{Value::text("commitment_model"),
                                  Value::text("logos.commitment-model.2026-10")},
                            Entry{Value::text("hash_profile"),
                                  Value::text("logos.hash-profile.2026-08.choice-index")},
                            Entry{Value::text("hash_suite"),
                                  Value::text("logos.hash-suite.blake3-256")},
                            Entry{Value::text("schema_root"),
                                  Value::bytes(std::vector<std::uint8_t>(
                                      kLocalStoreCfgSchemaRoot.begin(), kLocalStoreCfgSchemaRoot.end()))},
                            Entry{Value::text("schema_subtree_root"),
                                  Value::bytes(std::vector<std::uint8_t>(
                                      kLocalStoreCfgSubtreeRoot.begin(), kLocalStoreCfgSubtreeRoot.end()))},
                        })},
              })},
    });
    return logos::sdk::cbor::encode(decl);
}

QVariantMap decodeCborMapToVariant(std::span<const std::uint8_t> bytes) {
    auto v = logos::qt::CborVariantCodec::decodeToVariant(bytes);
    if (!v) return {};
    return v->toMap();
}

QString ctlReason(const CtlReply& rep) {
    if (!rep.error_message.empty()) return QString::fromStdString(rep.error_message);
    if (!rep.error_reason.empty()) return QString::fromStdString(rep.error_reason);
    return QStringLiteral("logosd gave no reason");
}

// Why the Runtime did not do what it was asked with an `expected_execution_revision`; empty: it did. An instance that has changed since
// that revision stays as it is: the answer to this has an `error`, and is no failure of the call. What cannot be read is no yes either.
QString refusalOf(const CtlReply& rep) {
    if (!rep.ok) return ctlReason(rep);
    const auto says = logos::qt::CborVariantCodec::decodeToVariant(rep.result_cbor);
    if (!says || says->typeId() != QMetaType::QVariantMap) return QStringLiteral("the Runtime's answer cannot be read");
    if (!says->toMap().contains(QStringLiteral("error"))) return {};
    const QString code = says->toMap().value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString();
    if (code == QLatin1String(kStaleRevision)) return QStringLiteral("it has changed meanwhile");
    return code.isEmpty() ? QStringLiteral("the Runtime refused it without a reason") : code;
}

// `start_module` or `recover_module`. logosd serves few connections at a time, so it holds this one no longer than Basecamp waits;
// the start itself goes on. Not so for lcn_call: when its start is answered, logosd hands it the nodes that were added meanwhile.
constexpr std::uint32_t kStartWaitMs = 30000;
CtlReply askForStart(const DaemonCtlClient& ctl, const char* method, const QString& module, const Value& params) {
    const bool cli = module == QLatin1String(kCliInstance);
    return ctl.rcCallValue(method, params, cli ? std::nullopt : std::optional<std::uint32_t>(kStartWaitMs), int(kStartWaitMs));
}

// `stop_module_request` requires `module` + optional `instance` ([P2-C1]). With `onlyAt` it stops nothing that has changed since that revision.
CtlReply askForStop(const DaemonCtlClient& ctl, const QString& module, const QString& instance, std::optional<std::uint64_t> onlyAt = std::nullopt) {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("module"), Value::text(module.toStdString())});
    if (!instance.isEmpty()) entries.push_back(Entry{Value::text("instance"), Value::text(instance.toStdString())});
    if (onlyAt) entries.push_back(Entry{Value::text("expected_execution_revision"), Value::uint(*onlyAt)});
    return ctl.rcCallValue("stop_module", Value::map(std::move(entries)), std::nullopt, 30000);
}

QVariantMap readinessOf(const DaemonCtlClient& ctl, const QString& module, const QString& instance) {
    const CtlReply now = ctl.rcCallValue("get_readiness", Value::map({
        Entry{Value::text("instance"), Value::text(instance.toStdString())},
        Entry{Value::text("module"), Value::text(module.toStdString())},
    }), std::nullopt, 5000);
    return now.ok ? decodeCborMapToVariant(now.result_cbor) : QVariantMap();
}

// A number of the `execution` in a `get_readiness`.
std::optional<std::uint64_t> executionNumber(const QVariantMap& said, const char* name) {
    bool isThere = false;
    const quint64 n = said.value(QStringLiteral("execution")).toMap().value(QLatin1String(name)).toULongLong(&isThere);
    return isThere ? std::optional<std::uint64_t>(n) : std::nullopt;
}

// The stop of a module whose start for `wish` has failed, or whose app was closed: that wish ends, and no later one [G1501]. It waits
// between its looks. A stop can take 30 s to stay without an answer, and the person may wait for the end of this: after the second one it is
// given up. `what`, for the log: what has happened to the module.
void stopWished(const DaemonCtlClient& ctl, const QString& module, const QString& instance, std::optional<std::uint64_t> wish, const QString& what) {
    QString why, saw = QStringLiteral("(it could not be looked at)");
    int unanswered = 0;
    for (int looks = 0; looks < kMostLooks && unanswered < 2; ++looks) {
        if (looks > 0) QThread::msleep(kLookAgainMs);
        const QVariantMap now = readinessOf(ctl, module, instance);
        if (now.isEmpty()) {
            why = QStringLiteral("logosd did not say how it stands");
            continue;
        }
        const QString state = now.value(QStringLiteral("state")).toString();
        const auto wished = executionNumber(now, "intent_revision"), revision = executionNumber(now, "revision");
        saw = QString::fromStdString(lateStopSaw(state.toStdString(), wished, wish, revision));
        const LateStop step = lateStop(wished, state == QLatin1String("error"), wish);
        if (step == LateStop::Leave) return;
        if (step == LateStop::LookAgain) {
            why = QStringLiteral("it runs, and by whose wish its start had failed is not known");
            continue;
        }
        const CtlReply rep = askForStop(ctl, module, instance, revision.value_or(0));
        const QString refusal = refusalOf(rep);
        if (refusal.isEmpty()) return;
        if (rep.no_answer) ++unanswered;
        why = rep.ok ? refusal : QStringLiteral("its stop failed: ") + refusal;
    }
    qWarning().noquote() << "LcnCoreRuntime:" << instance << what << "and is not stopped:" << why << saw;
}

struct StartEnd {
    bool runs = false;
    QString why;   // it does not
    bool failed = false;   // its last try did, and logosd makes another one for as long as somebody wants the module to run
    std::optional<std::uint64_t> wish;   // that stood when it had failed; a start that was refused has none of its own
    bool madeForAnotherCore = false;
};

// Of a module that does not run, by its `get_readiness`.
StartEnd whyNot(const QVariantMap& said) {
    const QString state = said.value(QStringLiteral("state")).toString();
    const QString failure = said.value(QStringLiteral("failure")).toString(), reason = said.value(QStringLiteral("reason")).toString();
    StartEnd end;
    end.failed = state == QLatin1String("error");
    end.wish = executionNumber(said, "intent_revision");
    end.why = !failure.isEmpty() && !reason.isEmpty() ? QStringLiteral("%1 (%2)").arg(failure, reason)
            : !failure.isEmpty() || !reason.isEmpty() ? failure + reason
            : state == QLatin1String("unloaded") || state == QLatin1String("stopping") ? QStringLiteral("it was stopped")
                                                                                      : QStringLiteral("logosd gave no reason");
    // [IMPL] The Runtime has no class for this, and its text means nothing to a program (RUNTIME §9.3.3). So the text chooses the words
    // that a person reads and nothing else: every failure is handled alike.
    end.madeForAnotherCore = failure == QLatin1String("initialization-failed") && reason.endsWith(QLatin1String("VERSION_MISMATCH"));
    return end;
}

// How a start has ended that the Runtime did not refuse. It answers one that began and failed with the state that it ended in and nothing
// more: why is in `get_readiness`, until a stop or the next try clears it. `loaded` is a start that somebody else began, logosd's own next
// try for one. It is waited for as long as `leftMs`, and one that takes longer counts as begun: the app's view waits for its backend.
StartEnd endOfStart(const DaemonCtlClient& ctl, const CtlReply& start, const QString& module, const QString& instance, qint64 leftMs) {
    QElapsedTimer waited;
    waited.start();
    QVariantMap said = decodeCborMapToVariant(start.result_cbor);
    for (bool knowsWhy = false;; knowsWhy = true) {
        const QString state = said.value(QStringLiteral("state")).toString();
        if (state == QLatin1String("ready")) return {.runs = true};
        if (state == QLatin1String("loaded")) {
            if (waited.elapsed() >= leftMs) return {.runs = true};
            QThread::msleep(200);
        } else if (knowsWhy) {
            return whyNot(said);
        }
        const QVariantMap now = readinessOf(ctl, module, instance);
        if (!now.isEmpty()) said = now;   // else what was known stands
    }
}

// A start that was refused, or not answered in time. The Runtime refuses one while it cleans up after a try that failed, and what that try
// has said of the module's build is true for this one too.
StartEnd refusedStart(const DaemonCtlClient& ctl, const CtlReply& start, const QString& module, const QString& instance) {
    const StartEnd last = start.is_rc_error ? whyNot(readinessOf(ctl, module, instance)) : StartEnd();
    if (last.madeForAnotherCore) return last;
    StartEnd end;
    end.failed = last.failed;
    end.wish = last.wish;
    end.why = QString::fromStdString(start.error_message);
    if (end.why.isEmpty()) end.why = QString::fromStdString(start.error_reason);
    if (end.why.isEmpty()) end.why = QStringLiteral("logosd gave no reason");
    return end;
}

// One `list_modules` page over logosctl.sock, for allModuleRecords (ModuleList.h).
logos::lcn::ModulePageFetch modulePagesOf(const DaemonCtlClient* ctl, int timeoutMs) {
    return [ctl, timeoutMs](const Value& request, QString* err) -> std::optional<Value> {
        if (!ctl || ctl->socketPath().empty()) {
            if (err) *err = QStringLiteral("logosctl.sock is not available");
            return std::nullopt;
        }
        const CtlReply rep = ctl->rcCallValue("list_modules", request, std::nullopt, timeoutMs);
        if (!rep.ok) {
            if (err)
                *err = QString::fromStdString(!rep.error_message.empty() ? rep.error_message : rep.error_reason);
            return std::nullopt;
        }
        auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        if (!dec) return std::nullopt;
        return std::optional<Value>(*dec);
    };
}

// What the Runtime `here` says of one of its instances, all of it in one reading. Empty, with `err`, when it does not.
QVariantMap executionSummary(const DaemonCtlClient* ctl, const QString& here, const QString& instance, QString* err) {
    if (!ctl || here.isEmpty()) {
        setErr(err, kNoAnswerYet);
        return {};
    }
    const Value target = Value::map({
        Entry{Value::text("module_instance_id"), Value::text(instance.toStdString())},
        Entry{Value::text("runtime_instance_id"), Value::text(here.toStdString())},
    });
    const CtlReply rep = ctl->rcCallValue("get_execution_summary", Value::map({Entry{Value::text("target"), target}}), std::nullopt, 5000);
    const QVariantMap says = rep.ok ? decodeCborMapToVariant(rep.result_cbor) : QVariantMap();
    if (!executionNumber(says, "revision")) {
        setErr(err, rep.ok ? QStringLiteral("the Runtime's answer on %1 cannot be read").arg(instance) : ctlReason(rep));
        return {};
    }
    return says;
}

// `retire_module_request` requires `target: { runtime_instance_id, module_instance_id }` and `expected_execution_revision` ([P2-C1]).
bool retireInstance(const DaemonCtlClient& ctl, const QString& here, const QString& instance, std::uint64_t revision, QString* err) {
    const CtlReply rep = ctl.rcCallValue(
        "retire_module",
        Value::map({
            Entry{Value::text("expected_execution_revision"), Value::uint(revision)},
            Entry{Value::text("target"),
                  Value::map({
                      Entry{Value::text("module_instance_id"), Value::text(instance.toStdString())},
                      Entry{Value::text("runtime_instance_id"), Value::text(here.toStdString())},
                  })},
        }));
    const QString refusal = refusalOf(rep);
    setErr(err, refusal);
    return refusal.isEmpty();
}

}  // namespace

LcnCoreRuntime::LcnCoreRuntime(NodeConnectionConfig config)
    : m_config(std::move(config)),
      m_ctl(std::make_unique<DaemonCtlClient>()),
      m_cli(std::make_unique<LcnCallClient>()),
      m_shell(std::make_unique<ShellClient>()) {
    keepNames(m_config.names);
    m_pairSource = std::make_shared<CtlViewPairSource>(*m_ctl);
    m_cli->setActivator([this](int timeoutMs, QString* errorOut) {
        return activateSystemInstance(QLatin1String(kCliInstance), QLatin1String(kCliInstance), m_cli->socketPath(),
                                      timeoutMs, errorOut);
    });
    m_shell->setActivator([this](int timeoutMs, QString* errorOut) {
        return activateSystemInstance(QLatin1String(kViewModule), QLatin1String(kShellInstance), m_shell->socketPath(),
                                      timeoutMs, errorOut);
    });
}

LcnCoreRuntime::~LcnCoreRuntime() { stop(); }

QString LcnCoreRuntime::resolveBinary(const QString& overridePath, const QString& name) const {
    if (!overridePath.isEmpty() && QFileInfo::exists(overridePath)) return overridePath;
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(appDir).filePath(name),
        QDir::cleanPath(appDir + QStringLiteral("/../libexec/logos-core/") + name),
        QDir::cleanPath(appDir + QStringLiteral("/../bin/") + name),
        QStandardPaths::findExecutable(name),
    };
    for (const QString& c : candidates) {
        if (!c.isEmpty() && QFileInfo::exists(c)) return c;
    }
    return {};
}

QString LcnCoreRuntime::resolveCompanionLib(const QString& overridePath,
                                            const QString& libBaseName) const {
    if (!overridePath.isEmpty() && QFileInfo::exists(overridePath)) return overridePath;
    const QString fileName = QStringLiteral("lib") + libBaseName + QLatin1String(kSharedLibExt);
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir::cleanPath(appDir + QStringLiteral("/../lib/logos-core/") + fileName),
        QDir::cleanPath(appDir + QStringLiteral("/../lib/") + fileName),
        QDir::cleanPath(appDir + QStringLiteral("/../modules/") + libBaseName + QLatin1Char('/') + fileName),
    };
    for (const QString& c : candidates) {
        if (QFileInfo::exists(c)) return c;
    }
    return {};
}

std::vector<std::uint8_t> LcnCoreRuntime::buildInitialTrustCbor(bool development) {
    // Delegate to canonical `logos::trust::encodeTrustCbor` (`trustdoc.cddl`:
    // `signing: { profile, anchors }`, `catalog: {}`, `provenance: {}`, [P2-C3]).
    logos::trust::TrustDocument doc;
    doc.format = std::string(logos::trust::kTrustFormatV2);
    doc.revision = 1;
    doc.development = development;
    doc.signing_profile = std::string(logos::trust::kSigningProfileSlhDsa192s);
    return logos::trust::encodeTrustCbor(doc);
}

std::vector<std::uint8_t> LcnCoreRuntime::buildManagedDaemonConfigCbor(
    const NodeConnectionConfig& cfg,
    const QString& runtimeInstanceId,
    const QString& runDir,
    const QString& localStoreDir,
    const std::vector<std::uint8_t>& catalogDigest32) {
    // 1. runtime section
    std::vector<Entry> rtEntries;
    rtEntries.push_back(
        Entry{Value::text("runtime_instance_id"), Value::text(runtimeInstanceId.toStdString())});
    if (!cfg.moduleHostPath.isEmpty()) {
        rtEntries.push_back(
            Entry{Value::text("module_host"), Value::text(cfg.moduleHostPath.toStdString())});
    }
    // Pass SSL_CERT_FILE / SSL_CERT_DIR explicitly for sandboxed TLS consumers (R6).
    rtEntries.push_back(Entry{Value::text("module_host_env"),
                              Value::array({Value::text("SSL_CERT_FILE"), Value::text("SSL_CERT_DIR")})});

    // 2. policy section: capability-authority with:
    //    - [O3] operator rule for `logosctl` `update_permission_settings`
    //    - [G967 on] CA `inspect` rule for `lcn_call`, so its `list_grants` shows the grants (the
    //      call itself is logosd's composition, S15, beside issue_grant and revoke_grant)
    //    - [G967 on] CA `revoke` rule for `lcn_call` (`targets: "issued"`)
    //    - Optional `provider-access` rules for configured `extraModules` (the Module Inspector)
    std::vector<Value> rules;
    rules.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("allow")},
        Entry{Value::text("subject"),
              Value::map({Entry{Value::text("instances"), Value::array({Value::text("logosctl")})}})},
        Entry{Value::text("scopes"),
              Value::array({Value::map({
                  Entry{Value::text("kind"), Value::text("runtime-control")},
                  Entry{Value::text("methods"),
                        Value::array({Value::text("update_permission_settings")})},
              })})},
    }));
    const Value cliSubject =
        Value::map({Entry{Value::text("instances"), Value::array({Value::text(kCliInstance)})}});
    rules.push_back(Value::map({
        Entry{Value::text("grants"), Value::map({})},
        Entry{Value::text("kind"), Value::text("inspect")},
        Entry{Value::text("subject"), cliSubject},
    }));
    rules.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("revoke")},
        Entry{Value::text("subject"), cliSubject},
        Entry{Value::text("targets"), Value::text("issued")},
    }));

    // 3. permissions section: permission-profile.v2 ([AD-3])
    Value permissions = Value::map({
        Entry{Value::text("profile"), Value::text("logos-core-nim.permission-profile.v2")},
    });

    // 4. ctl section
    Value ctl = Value::map({
        Entry{Value::text("socket_dir"), Value::text(runDir.toStdString())},
    });

    // 5. ui_views section ([G967 on]): basecamp_shell started with logosd, its socket and the
    //    view instances' in run/; the apps the operator lets open in Basecamp's process (Q-C (a)).
    //    Its `intents` target is added with intents_module's `modules` entry below (G985).
    std::vector<Entry> uvEntries;
    uvEntries.push_back(Entry{Value::text("auto_start"), Value::boolean(true)});
    if (!cfg.inProcessApps.isEmpty()) {
        std::vector<Value> apps;
        QStringList sorted = cfg.inProcessApps;
        sorted.removeDuplicates();
        for (const QString& a : sorted) apps.push_back(Value::text(a.toStdString()));
        uvEntries.push_back(Entry{Value::text("in_process"), Value::array(std::move(apps))});
    }
    // G984: the built-in apps' pairs, which logosd composes a view instance each for.
    if (!cfg.builtInApps.empty()) {
        uvEntries.push_back(Entry{Value::text("builtin_apps"), builtInAppsList(cfg.builtInApps)});
    }
    if (!cfg.viewLibPath.isEmpty()) {
        if (auto h = blake3File(cfg.viewLibPath)) {
            uvEntries.push_back(
                Entry{Value::text("artifact"), makeArtifactMap(QLatin1String(kViewModule), cfg.viewLibPath, *h)});
        }
    }
    (void)runDir;

    // 6. modules + optional package_manager
    std::vector<Value> modules;
    std::vector<Value> startInstances;
    bool hasLocalStore = false;
    if (!cfg.localStoreLibPath.isEmpty()) {
        if (auto h = blake3File(cfg.localStoreLibPath)) {
            hasLocalStore = true;
            const auto storeDecl = buildLocalStoreConfigDeclCbor();
            const auto storeCfg = logos::sdk::cbor::encode(
                Value::map({Entry{Value::text("root"), Value::text(localStoreDir.toStdString())}}));
            modules.push_back(Value::map({
                Entry{Value::text("configuration"), Value::bytes(storeDecl)},
                Entry{Value::text("implementation"),
                      Value::map({
                          Entry{Value::text("artifact"),
                                makeArtifactMap("lcn_local_store", cfg.localStoreLibPath, *h)},
                          Entry{Value::text("placement"), Value::text("process")},
                          Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
                      })},
                Entry{Value::text("implements"),
                      Value::array({makeSchemaCommitment(kLcnStorageFetchRoot)})},
                Entry{Value::text("instance"), Value::text("local_store")},
                Entry{Value::text("module"), Value::text("lcn_local_store")},
                Entry{Value::text("primary_contract"), makeSchemaCommitment(kLocalStorePrimaryRoot)},
                Entry{Value::text("provisioned_configuration"), Value::bytes(storeCfg)},
                Entry{Value::text("state_assignment"), Value::text("local_store")},
            }));
            startInstances.push_back(Value::text("local_store"));
        }
    }
    if (!cfg.httpsFetchLibPath.isEmpty()) {
        if (auto h = blake3File(cfg.httpsFetchLibPath)) {
            modules.push_back(Value::map({
                Entry{Value::text("implementation"),
                      Value::map({
                          Entry{Value::text("artifact"),
                                makeArtifactMap("https_fetch_module", cfg.httpsFetchLibPath, *h)},
                          Entry{Value::text("placement"), Value::text("process")},
                          Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
                      })},
                Entry{Value::text("instance"), Value::text("https_fetch")},
                Entry{Value::text("module"), Value::text("https_fetch_module")},
                Entry{Value::text("state_assignment"), Value::text("https_fetch")},
            }));
        }
    }
    if (!cfg.intentsLibPath.isEmpty()) {
        if (auto h = blake3File(cfg.intentsLibPath)) {
            // G985: who may present and who may ask the confirmation intents, as protected input,
            // with the module's own declaration (staged from its package, never typed here).
            std::vector<Entry> intentsCfg;
            if (!cfg.intentsConfigDeclPath.isEmpty()) {
                QFile decl(cfg.intentsConfigDeclPath);
                if (decl.open(QIODevice::ReadOnly)) {
                    const QByteArray d = decl.readAll();
                    intentsCfg.push_back(Entry{Value::text("configuration"),
                                               Value::bytes(std::vector<std::uint8_t>(d.begin(), d.end()))});
                    intentsCfg.push_back(Entry{Value::text("provisioned_configuration"),
                                               Value::bytes(logos::sdk::cbor::encode(
                                                   intentsConfiguration(cfg.builtInApps)))});
                } else {
                    qWarning().noquote() << "LcnCoreRuntime: cannot read intents_module's configuration declaration"
                                         << cfg.intentsConfigDeclPath << ":" << decl.errorString();
                }
            }
            modules.push_back(Value::map({
                Entry{Value::text("implementation"),
                      Value::map({
                          Entry{Value::text("artifact"),
                                makeArtifactMap("intents_module", cfg.intentsLibPath, *h)},
                          Entry{Value::text("placement"), Value::text("process")},
                          Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
                      })},
                Entry{Value::text("instance"), Value::text("intents")},
                Entry{Value::text("module"), Value::text("intents_module")},
                Entry{Value::text("state_assignment"), Value::text("intents")},
            }));
            for (Entry& e : intentsCfg) modules.back().entries().push_back(std::move(e));
            const std::size_t intentsEntry = modules.size() - 1;
            // G985: basecamp_shell's `intents` target is this `modules` entry's instance, so logosd's
            // S21 applies, and the built-in backends' rules name it; every root comes from the
            // module's own description, checked against its package's root. Fail closed: without
            // them the shell has no intents target and the backends no intents rule.
            if (!cfg.intentsDescriptionPath.isEmpty() || !cfg.intentsRootPath.isEmpty()) {
                QFile desc(cfg.intentsDescriptionPath);
                QFile rootFile(cfg.intentsRootPath);
                QString why;
                std::optional<IntentsDescription> described;
                if (!desc.open(QIODevice::ReadOnly)) {
                    why = QStringLiteral("cannot read intents_module's description %1: %2")
                              .arg(cfg.intentsDescriptionPath, desc.errorString());
                } else if (!rootFile.open(QIODevice::ReadOnly)) {
                    why = QStringLiteral("cannot read intents_module's root %1: %2")
                              .arg(cfg.intentsRootPath, rootFile.errorString());
                } else {
                    const QByteArray d = desc.readAll();
                    described = readIntentsDescription(
                        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(d.constData()),
                                                      static_cast<std::size_t>(d.size())),
                        QString::fromLatin1(rootFile.readAll()), &why);
                }
                // The record states the module's contract root, as each backend's does: a route is
                // made only to a provider whose record expects the root it asks for (RUNTIME §9.3),
                // so without it basecamp_shell's target finds no provider.
                if (described)
                    modules[intentsEntry].entries().push_back(
                        Entry{Value::text("primary_contract"), makeSchemaCommitment(described->contractRoot)});
                std::optional<Value> target;
                std::optional<std::vector<Value>> backendRules;
                if (described) target = uiViewsIntents(*described, QStringLiteral("intents"), cfg.shellIntentRequests, &why);
                if (target) backendRules = builtInIntentsRules(*described, QStringLiteral("intents"), cfg.builtInApps, &why);
                if (target && backendRules) {
                    uvEntries.push_back(Entry{Value::text("intents"), std::move(*target)});
                    for (Value& r : *backendRules) rules.push_back(std::move(r));
                } else {
                    qWarning().noquote() << "LcnCoreRuntime:" << why;
                }
            }
        }
    }
    // G984: each built-in app's backend, a configured module started when its app opens.
    for (const BuiltInAppSpec& b : cfg.builtInApps) modules.push_back(builtInBackendModule(b));

    for (const ExtraModuleSpec& em : cfg.extraModules) {
        if (em.instance.isEmpty() || em.module.isEmpty() || em.artifactPath.isEmpty()) continue;
        auto h = blake3File(em.artifactPath);
        if (!h) continue;
        std::vector<Entry> modEntries;
        modEntries.push_back(Entry{
            Value::text("implementation"),
            Value::map({
                Entry{Value::text("artifact"),
                      makeArtifactMap(em.module, em.artifactPath, *h)},
                Entry{Value::text("placement"),
                      Value::text(em.placement.isEmpty() ? std::string("process")
                                                         : em.placement.toStdString())},
                Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
            }),
        });
        modEntries.push_back(Entry{Value::text("instance"), Value::text(em.instance.toStdString())});
        modEntries.push_back(Entry{Value::text("module"), Value::text(em.module.toStdString())});
        if (em.primaryContractRoot.has_value()) {
            modEntries.push_back(Entry{Value::text("primary_contract"),
                                       makeSchemaCommitment(*em.primaryContractRoot)});
        }
        const QString sa = em.stateAssignment.isEmpty() ? em.instance : em.stateAssignment;
        modEntries.push_back(Entry{Value::text("state_assignment"), Value::text(sa.toStdString())});
        modules.push_back(Value::map(std::move(modEntries)));
        if (em.autoStart) {
            startInstances.push_back(Value::text(em.instance.toStdString()));
        }
        if (em.allowInspectorAccess && em.primaryContractRoot.has_value()) {
            // Grant lcn_call (the Module Inspector's calls) discover ([I148] without providers)
            // + establish-route/renew-route/call/subscribe-event to this module instance.
            std::vector<Value> inspectorScopes;
            inspectorScopes.push_back(Value::map({
                Entry{Value::text("actions"), Value::array({Value::text("discover")})},
                Entry{Value::text("contract"), makeSchemaCommitment(*em.primaryContractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
            }));
            inspectorScopes.push_back(Value::map({
                Entry{Value::text("actions"),
                      Value::array(GrantBuilder::sortCanonicalSet({
                          Value::text("call"),
                          Value::text("establish-route"),
                          Value::text("renew-route"),
                          Value::text("subscribe-event"),
                      }))},
                Entry{Value::text("contract"), makeSchemaCommitment(*em.primaryContractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
                Entry{Value::text("providers"),
                      Value::map({Entry{Value::text("instances"),
                                        Value::array({Value::text(em.instance.toStdString())})}})},
            }));
            rules.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("allow")},
                Entry{Value::text("scopes"),
                      Value::array(GrantBuilder::sortCanonicalSet(std::move(inspectorScopes)))},
                Entry{Value::text("subject"), cliSubject},
            }));
        }
    }

    Value policy = Value::map({
        Entry{Value::text("kind"), Value::text("capability-authority")},
        Entry{Value::text("recovery"), Value::boolean(true)},
        Entry{Value::text("rules"), Value::array(GrantBuilder::sortCanonicalSet(std::move(rules)))},
        Entry{Value::text("source"), Value::text("logos-basecamp")},
    });

    std::vector<Entry> top;
    top.push_back(Entry{Value::text("ctl"), std::move(ctl)});
    top.push_back(Entry{Value::text("format"), Value::text("logos-core-nim.daemon-config.v1")});
    if (!modules.empty()) {
        top.push_back(Entry{Value::text("modules"), Value::array(std::move(modules))});
    }
    if (!startInstances.empty()) {
        top.push_back(Entry{Value::text("orchestration"),
                            Value::map({Entry{Value::text("start"), Value::array(std::move(startInstances))}})});
    }
    if (hasLocalStore && catalogDigest32.size() == 32) {
        std::vector<Entry> pmEntries;
        pmEntries.push_back(Entry{Value::text("allow_runtime_pins"), Value::boolean(true)});
        pmEntries.push_back(Entry{Value::text("catalog"),
                                  Value::map({
                                      Entry{Value::text("digest"), Value::bytes(catalogDigest32)},
                                      Entry{Value::text("object"), Value::bytes(catalogDigest32)},
                                      Entry{Value::text("storage"), Value::text("local")},
                                  })});
        // `readers`: logosd's default, lcn_call and basecamp_shell ([G967 on]), and with built-in
        // apps their backends too, the whole list stated (G984).
        if (!cfg.builtInApps.empty()) {
            pmEntries.push_back(Entry{Value::text("readers"), packageManagerReaders(cfg.builtInApps)});
        }
        pmEntries.push_back(Entry{Value::text("state"), Value::text("pm")});
        pmEntries.push_back(
            Entry{Value::text("storage"),
                  Value::array({Value::map({
                      Entry{Value::text("binding"), Value::text("local")},
                      Entry{Value::text("instance"), Value::text("local_store")},
                  })})});
        if (!cfg.pmLibPath.isEmpty()) {
            if (auto h = blake3File(cfg.pmLibPath)) {
                pmEntries.push_back(Entry{
                    Value::text("artifact"),
                    makeArtifactMap("logos_package_manager", cfg.pmLibPath, *h),
                });
            }
        }
        top.push_back(Entry{Value::text("package_manager"), Value::map(std::move(pmEntries))});
    }
    top.push_back(Entry{Value::text("permissions"), std::move(permissions)});
    top.push_back(Entry{Value::text("policy"), std::move(policy)});
    top.push_back(Entry{Value::text("runtime"), Value::map(std::move(rtEntries))});
    top.push_back(Entry{Value::text("ui_views"), Value::map(std::move(uvEntries))});

    return logos::sdk::cbor::encode(Value::map(std::move(top)));
}

void LcnCoreRuntime::start() {
    if (m_started) return;
    ++m_asking;
    m_lastError.clear();

    bool ok = false;
    if (m_config.mode == NodeConnectionMode::ExternalLocal) {
        QString sessDir = m_config.sessionDir;
        if (sessDir.isEmpty()) {
            sessDir = QDir::home().filePath(QStringLiteral(".logos-core"));
        }
        ok = attachExternalDaemon(sessDir);
    } else {
        // ManagedLocal or RemoteFacades: `sessionDir` is Basecamp's data directory, and the
        // node's session is a directory of its own derived from it. If a daemon is already live
        // in that session, attach; otherwise spawn managed logosd.
        const QString managedDir = managedSessionDir(&m_lastError);
        if (managedDir.isEmpty()) {
            ok = false;
        } else if (QFileInfo::exists(QDir(managedDir).filePath(QStringLiteral("run/logosctl.sock"))) &&
                   attachExternalDaemon(managedDir)) {
            ok = true;
        } else {
            m_lastError.clear();
            ok = startManagedDaemon(managedDir);
        }
    }

    if (ok) {
        connected(/*late=*/false);
        return;
    }
    if (!m_lastError.isEmpty()) qWarning().noquote() << "LcnCoreRuntime:" << m_lastError;
    if (m_config.mode == NodeConnectionMode::ExternalLocal) {
        qInfo().noquote() << "LcnCoreRuntime: logosd is asked again until it answers";
        askAgain();
    }
}

void LcnCoreRuntime::connected(bool late) {
    m_started = true;
    if (!late) refreshCacheInternal();   // after a late answer the window reads it, beside itself: logosd may be slow again
    // [G967 on] View instances a previous Basecamp left running serve nobody now; each starts
    // again when its app opens. After a late answer the person may have opened one, so all stay.
    if (!late) {
        const ModuleRows records = lastRows();
        for (const auto& m : *records) {
            // Every instance of basecamp_view but the shell's is an app's view instance.
            if (m.running && m.module == QLatin1String(kViewModule) &&
                m.instance != QLatin1String(kShellInstance)) {
                (void)unloadModule(m.instance);
            }
        }
    }
    if (isNonProduction()) {
        // BCP l.404, D27: a node with development trust says so in operator-facing diagnostics.
        qWarning().noquote() << "LcnCoreRuntime: NON-PRODUCTION deployment: the node at"
                             << m_activeSessionDir
                             << "has development trust on (D27); packages signed with development"
                                " keys verify on it.";
    }
}

void LcnCoreRuntime::knowDaemon(const DaemonInfo& info) {
    m_cachedDaemonInfo = info;
    std::lock_guard<std::mutex> lock(m_idMu);
    m_runtimeInstanceId = QString::fromStdString(info.runtime_instance_id);
}

void LcnCoreRuntime::askAgain() {
    m_waiting = true;
    QTimer::singleShot(m_config.askAgainMs, &m_here, [this, asking = m_asking]() {
        if (asking != m_asking) return;
        auto info = std::make_shared<std::optional<DaemonInfo>>();
        logos::lcn::runOffThread(
            &m_here,
            [socket = m_ctl->socketPath(), info](QString* error) {
                std::string why;
                *info = DaemonCtlClient(socket).daemonInfo(&why, kLateAnswerMs);
                if (!*info && error) *error = QString::fromStdString(why);
                return info->has_value();
            },
            [this, asking, info](bool ok, const QString& why) {
                if (asking != m_asking) return;
                if (!ok) {
                    m_lastError = QStringLiteral("Failed to reach external logosd at %1: %2").arg(m_ctlSocketPath, why);
                    askAgain();
                    return;
                }
                m_waiting = false;
                m_lastError.clear();
                knowDaemon(**info);
                qInfo().noquote() << "LcnCoreRuntime: logosd has answered late; nothing has to restart";
                connected(/*late=*/true);
                if (m_onLateAnswer) m_onLateAnswer();
            });
    });
}

QString LcnCoreRuntime::managedSessionDir(QString* errorOut) const {
    // The node's session never is Basecamp's data directory itself, which holds the user's
    // plugins, modules, logs and keyring: a directory of its own, `<data dir>/node`, when its
    // sockets fit `sun_path` ([G58]); otherwise a persistent short directory, never under /tmp
    // ([IMPL]; ShortSocketDir.h).
    const QString dataDir = m_config.sessionDir.isEmpty()
                                ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                                : m_config.sessionDir;
    const QString preferred = QDir::cleanPath(QDir(dataDir).absoluteFilePath(QStringLiteral("node")));
    if (sessionDirFitsSockets(preferred)) {
        return preferred;
    }
    const ShortSessionDirResult shortDir = ensureShortSessionDir(dataDir);
    if (!shortDir.ok) {
        if (errorOut) *errorOut = shortDir.error;
        return {};
    }
    qInfo().noquote() << "LcnCoreRuntime:" << preferred
                      << "is too long for the node's sockets; its session is at" << shortDir.sessionDir;
    return shortDir.sessionDir;
}

bool LcnCoreRuntime::attachExternalDaemon(const QString& sessDir) {
    const QString runDir = QDir(sessDir).filePath(QStringLiteral("run"));
    const QString ctlSock = QDir(runDir).filePath(QStringLiteral("logosctl.sock"));

    m_ctlSocketPath = ctlSock;
    m_ctl->setSocketPath(ctlSock.toStdString());
    m_stopOnExit = false;
    bindDaemonSockets(sessDir);

    if (!QFileInfo::exists(ctlSock)) {
        m_lastError = QStringLiteral("External logosd socket not found at %1").arg(ctlSock);
        return false;
    }

    std::string err;
    const auto info = m_ctl->daemonInfo(&err, m_config.firstAnswerMs);
    if (!info) {
        m_lastError = QStringLiteral("Failed to reach external logosd at %1: %2")
                          .arg(ctlSock, QString::fromStdString(err));
        return false;
    }

    knowDaemon(*info);
    return true;
}

void LcnCoreRuntime::bindDaemonSockets(const QString& sessionDir) {
    // [G967 on] The shell reaches the node through logosctl.sock (Runtime Control), lcn_call.sock
    // (describe, the Inspector, grants, removal) and basecamp-shell.sock (the Package Manager's
    // reads, the intents presenter); each app's view through the socket logosd names in
    // `view-pairs`. Where basecamp-shell.sock is comes from the session's daemon-config
    // (`ui_views.socket_dir`).
    m_activeSessionDir = sessionDir;
    m_runDir = QDir(sessionDir).filePath(QStringLiteral("run"));
    QString uvErr;
    if (auto uv = readUiViews(sessionDir, &uvErr)) {
        keepUiViews(std::move(*uv));
    } else {
        keepUiViews({});
        qWarning().noquote() << "LcnCoreRuntime: cannot read the session's ui_views settings:" << uvErr;
    }
    if (!uiViews()->present) {
#ifndef LOGOS_BASECAMP_SHELL_MODULE
        qWarning().noquote() << "LcnCoreRuntime: the node at" << sessionDir
                             << "has no ui_views section; apps' views and basecamp_shell are unavailable";
#endif
    }
    // lcn_call's socket moves only with `cli.socket_dir`, which Basecamp never writes; an operator
    // node that sets it is not supported here ([IMPL]).
    m_cliSocketPath = QDir(m_runDir).filePath(QLatin1String(kCliSocketName));
    const auto views = uiViews();
    m_shellSocketPath = QDir(views->socketDir.isEmpty() ? m_runDir : views->socketDir)
                            .filePath(QLatin1String(kShellSocketName));
    m_cli->setSocketPath(m_cliSocketPath);
    m_shell->setSocketPath(m_shellSocketPath);
}

bool LcnCoreRuntime::startManagedDaemon(const QString& daemonSessionDir) {
    const QString logosdExe = resolveBinary(m_config.logosdPath, QStringLiteral("logosd"));
    if (logosdExe.isEmpty()) {
        m_lastError = QStringLiteral("logosd executable not found; running disconnected");
        return false;
    }

    // Resolve companion artifacts if not explicitly overridden.
    NodeConnectionConfig resolved = m_config;
    resolved.logosdPath = logosdExe;
    resolved.logosctlPath = resolveBinary(resolved.logosctlPath, QStringLiteral("logosctl"));
    resolved.moduleHostPath = resolveBinary(resolved.moduleHostPath, QStringLiteral("logos-module-host"));
    resolved.viewLibPath = resolveCompanionLib(resolved.viewLibPath, QLatin1String(kViewModule));
    // G984: Basecamp's own apps are configured pairs, each backend's library and contract root
    // taken from the bundle; one the bundle does not complete gets no pair and does not open.
    if (resolved.builtInApps.empty()) {
        const QString pluginsDir = LogosBasecampPaths::embeddedPluginsDirectory();
        for (const QString& app : logos::defaultapps::apps()) {
            const QString backend = logos::defaultapps::backendOf(app);
            QString why;
            if (auto spec = builtInAppFromBundle(
                    app, resolveCompanionLib({}, backend),
                    QDir(pluginsDir).filePath(app + QStringLiteral("/ui/") + backend + QStringLiteral(".lcnbd")),
                    &why)) {
                resolved.builtInApps.push_back(std::move(*spec));
            } else {
                qWarning().noquote() << "LcnCoreRuntime:" << why;
            }
        }
    }
    // Basecamp operates the node it starts. Where a view host can run (Linux at Landlock ABI 3 or
    // higher: core's probe, G1064), its own apps' views run in one, confined, like any app's;
    // elsewhere (macOS, Windows, an older Linux kernel) they run in its process, marked so (Q-C (a),
    // the confinement plan's F1). Only an app whose pair the bundle completed is marked (G1050). The
    // operator adds other apps with `daemon config`.
    if (!logos::views::viewHostCanRun()) {
        resolved.inProcessApps =
            markBuiltInsInProcess(resolved.builtInApps, logos::defaultapps::apps(), resolved.inProcessApps);
    }
    resolved.pmLibPath = resolveCompanionLib(resolved.pmLibPath, QStringLiteral("logos_package_manager"));
    resolved.localStoreLibPath = resolveCompanionLib(resolved.localStoreLibPath, QStringLiteral("lcn_local_store"));
    // The packages' libraries are liblogos_<module> (the bundle copies them so); the module ids stay
    // https_fetch_module and intents_module.
    resolved.httpsFetchLibPath =
        resolveCompanionLib(resolved.httpsFetchLibPath, QStringLiteral("logos_https_fetch_module"));
    resolved.intentsLibPath = resolveCompanionLib(resolved.intentsLibPath, QStringLiteral("logos_intents_module"));
    if (resolved.intentsConfigDeclPath.isEmpty() && !resolved.intentsLibPath.isEmpty()) {
        const QString decl = QFileInfo(resolved.intentsLibPath)
                                 .dir()
                                 .filePath(QStringLiteral("logos_intents_module.configuration-declaration.cbor"));
        if (QFileInfo::exists(decl)) resolved.intentsConfigDeclPath = decl;
    }
    if (resolved.intentsDescriptionPath.isEmpty() && !resolved.intentsLibPath.isEmpty()) {
        const QString desc =
            QFileInfo(resolved.intentsLibPath).dir().filePath(QStringLiteral("logos_intents_module.lcnbd"));
        if (QFileInfo::exists(desc)) resolved.intentsDescriptionPath = desc;
    }
    if (resolved.intentsRootPath.isEmpty() && !resolved.intentsLibPath.isEmpty()) {
        const QString root =
            QFileInfo(resolved.intentsLibPath).dir().filePath(QStringLiteral("logos_intents_module.root"));
        if (QFileInfo::exists(root)) resolved.intentsRootPath = root;
    }
    // The shell flags its calls to intents_module's marked methods (S6, G1052) from the module's own
    // description. Without one it flags nothing, and logosd refuses an unflagged call to a marked
    // method: fail closed.
    {
        std::shared_ptr<const logos::qt::ContractDescription> intentsContract;
        QFile desc(resolved.intentsDescriptionPath);
        if (!resolved.intentsDescriptionPath.isEmpty() && desc.open(QIODevice::ReadOnly)) {
            const QByteArray d = desc.readAll();
            auto parsed = logos::qt::ContractDescription::parse_lcnbd(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(d.constData()), static_cast<std::size_t>(d.size())));
            if (parsed) intentsContract = *parsed;
            else qWarning().noquote() << "LcnCoreRuntime: intents_module's description" << resolved.intentsDescriptionPath
                                      << "does not parse:" << QString::fromStdString(parsed.error());
        }
        m_shell->setTargetContract(QLatin1String(kShellTargetIntents), std::move(intentsContract));
    }

    const QString localStoreDir = QDir(daemonSessionDir).filePath(QStringLiteral("state/local-store"));
    const std::vector<std::uint8_t> catBytes = buildEmptyCatalogCbor();
    const auto catDigest = logos::installer::hash::blake3_256(catBytes);
    const std::vector<std::uint8_t> catDigestVec(catDigest.begin(), catDigest.end());
    const QString catHex = QString::fromStdString(logos::installer::hash::to_hex_lower(catDigest));

    const QString storeStatePath = QDir(daemonSessionDir).filePath(QStringLiteral("state/store/runtime-state.cbor"));
    QString ioErr;

    if (!QFileInfo::exists(storeStatePath)) {
        // Initialize brand-new session via `logosctl init` so runtime-state.cbor,
        // evidence key + binding, trust.cbor + mark, and daemon-config.cbor are created
        // identically to `logos_daemon/sessioninit.nim`.
        if (resolved.logosctlPath.isEmpty()) {
            m_lastError = QStringLiteral("logosctl executable not found; cannot initialize new session in %1")
                              .arg(daemonSessionDir);
            return false;
        }

        // `logosctl init` requires the session directory to be absent or empty. Basecamp never
        // deletes it to get there: a directory with content but no runtime state is refused, and
        // the user decides what happens to it ([IMPL]).
        if (!sessionDirAbsentOrEmpty(daemonSessionDir)) {
            m_lastError = QStringLiteral(
                              "The node's session directory %1 holds files but no runtime state "
                              "(state/store/runtime-state.cbor). Logos Basecamp does not delete it. Move "
                              "it aside or repair it with logosctl, then start again.")
                              .arg(daemonSessionDir);
            return false;
        }

        const QString initRunDir = QDir(daemonSessionDir).filePath(QStringLiteral("run"));
        const QString placeholderRtId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
        const auto cfgBytes = buildManagedDaemonConfigCbor(
            resolved, placeholderRtId, initRunDir, localStoreDir, catDigestVec);

        const QString tmpCfgPath = QDir::temp().filePath(
            QStringLiteral("lcn-bc-init-%1.cbor").arg(placeholderRtId.left(12)));
        if (!writeFile0600(tmpCfgPath, cfgBytes, &ioErr)) {
            m_lastError = ioErr;
            return false;
        }

        QProcess initProc;
        initProc.setProgram(resolved.logosctlPath);
        QStringList initArgs{
            QStringLiteral("--session-dir"),
            daemonSessionDir,
            QStringLiteral("init"),
            QStringLiteral("--config"),
            QStringLiteral("@") + tmpCfgPath,
        };
        if (resolved.allowDevTrust) {
            initArgs << QStringLiteral("--development");
        }
        initProc.setArguments(initArgs);
        initProc.setProcessChannelMode(QProcess::MergedChannels);
        initProc.start();
        const bool finished = initProc.waitForFinished(15000);
        QFile::remove(tmpCfgPath);
        if (!finished || initProc.exitStatus() != QProcess::NormalExit || initProc.exitCode() != 0) {
            const QString out = QString::fromUtf8(initProc.readAllStandardOutput()).trimmed();
            m_lastError = QStringLiteral("logosctl init failed (exit %1): %2")
                              .arg(initProc.exitCode())
                              .arg(out.isEmpty() ? initProc.errorString() : out);
            return false;
        }
    }

    // Ensure local content-addressed store directory and empty catalog object exist.
    if (!ensurePrivateDir(localStoreDir)) {
        m_lastError = QStringLiteral("Failed to create 0700 local-store directory %1").arg(localStoreDir);
        return false;
    }
    const QString catObjPath = QDir(localStoreDir).filePath(catHex);
    if (!QFileInfo::exists(catObjPath)) {
        if (!writeFile0600(catObjPath, catBytes, &ioErr)) {
            m_lastError = ioErr;
            return false;
        }
    }

    bindDaemonSockets(daemonSessionDir);
    m_ctlSocketPath = QDir(m_runDir).filePath(QStringLiteral("logosctl.sock"));

    m_managedDaemon = std::make_unique<QProcess>();
    m_managedDaemon->setProgram(logosdExe);
    m_managedDaemon->setArguments({QStringLiteral("--session-dir"), daemonSessionDir});
    m_managedDaemon->setProcessChannelMode(QProcess::ForwardedChannels);
    m_managedDaemon->start();
    if (!m_managedDaemon->waitForStarted(5000)) {
        m_lastError = QStringLiteral("Failed to spawn logosd (%1): %2")
                          .arg(logosdExe, m_managedDaemon->errorString());
        m_managedDaemon.reset();
        return false;
    }

    m_stopOnExit = true;
    m_ctl->setSocketPath(m_ctlSocketPath.toStdString());

    if (!waitForSockets(20000)) {
        if (m_lastError.isEmpty()) {
            m_lastError = QStringLiteral("Timed out waiting for logosd sockets in %1").arg(m_runDir);
        }
        stop();
        return false;
    }

    return true;
}

bool LcnCoreRuntime::waitForSockets(int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    std::string lastCtlErr;
    while (timer.elapsed() < timeoutMs) {
        if (m_managedDaemon && m_managedDaemon->state() == QProcess::NotRunning) {
            m_lastError = QStringLiteral("logosd exited prematurely (exit code %1)")
                              .arg(m_managedDaemon->exitCode());
            return false;
        }
        std::string err;
        auto info = m_ctl->daemonInfo(&err, 500);
        if (info) {
            knowDaemon(*info);
            break;
        }
        lastCtlErr = err;
        QThread::msleep(30);
    }
    if (!m_cachedDaemonInfo.has_value()) {
        m_lastError = QStringLiteral("Timed out waiting for logosd ctl socket %1: %2")
                          .arg(m_ctlSocketPath, QString::fromStdString(lastCtlErr));
        return false;
    }
    // basecamp_shell starts with logosd here (ui_views.auto_start); a shell that is not up yet is
    // started on first use, so this wait only notes it.
    const int left = static_cast<int>(std::max<qint64>(0, timeoutMs - timer.elapsed()));
    QString shellErr;
    if (uiViews()->present && !m_shell->ensureConnected(std::min(left, 5000), &shellErr)) {
        qWarning().noquote() << "LcnCoreRuntime: ctl ready; basecamp_shell not yet:" << shellErr;
    }
    return true;
}

void LcnCoreRuntime::stop() {
    {
        std::map<QString, std::shared_ptr<ViewConnection>> views;
        {
            std::lock_guard<std::mutex> lock(m_viewsMu);
            views.swap(m_views);
        }
        for (auto& [app, vc] : views) {
            if (vc) vc->close();
        }
    }
    if (m_shell) m_shell->disconnect();

    if (m_stopOnExit && m_managedDaemon && m_managedDaemon->state() != QProcess::NotRunning) {
        // Request clean W3-S drain shutdown through logosctl.sock first so zero orphan
        // logos-module-host children remain.
        if (m_ctl && !m_ctl->socketPath().empty()) {
            (void)m_ctl->shutdownRuntime(10000);
        }
        if (!m_managedDaemon->waitForFinished(10000)) {
            m_managedDaemon->terminate();
            if (!m_managedDaemon->waitForFinished(5000)) {
                m_managedDaemon->kill();
                m_managedDaemon->waitForFinished(2000);
            }
        }
    }
    m_managedDaemon.reset();
    m_started = false;
    endAsking();
    m_waiting = false;
}

void LcnCoreRuntime::endAsking() {
    ++m_asking;   // and m_waiting stays: a window that ends does not wait for logosd either
}

bool LcnCoreRuntime::isConnected() const {
    return m_started && !m_waiting && m_ctl && !m_ctl->socketPath().empty() && m_ctl->ping(1000);
}

QString LcnCoreRuntime::nodeModeName() const {
    switch (m_config.mode) {
    case NodeConnectionMode::ManagedLocal: return QStringLiteral("managed-local");
    case NodeConnectionMode::ExternalLocal: return QStringLiteral("external-local");
    case NodeConnectionMode::RemoteFacades: return QStringLiteral("remote-facades");
    }
    return QStringLiteral("managed-local");
}

QVariantMap LcnCoreRuntime::nodeStatus() const {
    QVariantMap m;
    m[QStringLiteral("mode")] = nodeModeName();
    m[QStringLiteral("connected")] = m_started && m_cachedDaemonInfo.has_value();
    m[QStringLiteral("waiting")] = m_waiting.load();
    m[QStringLiteral("sessionDir")] = m_activeSessionDir;
    m[QStringLiteral("runDir")] = m_runDir;
    m[QStringLiteral("ctlSocket")] = m_ctlSocketPath;
    m[QStringLiteral("cliSocket")] = m_cliSocketPath;
    m[QStringLiteral("shellSocket")] = m_shellSocketPath;
    m[QStringLiteral("uiViews")] = uiViews()->present;
    m[QStringLiteral("remoteReadOnly")] = isRemoteReadOnly();
    m[QStringLiteral("sensitiveRefused")] = isRemoteReadOnly();
    m[QStringLiteral("remoteNeverRefused")] = isRemoteReadOnly();
    m[QStringLiteral("remoteEndpoint")] = m_config.remoteEndpoint;
    m[QStringLiteral("remoteNodeName")] = m_config.remoteNodeName;
    m[QStringLiteral("error")] = m_lastError;
    if (m_cachedDaemonInfo) {
        m[QStringLiteral("version")] = QString::fromStdString(m_cachedDaemonInfo->version);
        m[QStringLiteral("runtimeInstanceId")] =
            QString::fromStdString(m_cachedDaemonInfo->runtime_instance_id);
        m[QStringLiteral("deployment")] = QString::fromStdString(m_cachedDaemonInfo->deployment);
        m[QStringLiteral("nonProduction")] = isNonProduction();
        m[QStringLiteral("trustRevision")] = static_cast<qulonglong>(m_cachedDaemonInfo->trust_revision);
    }
    return m;
}

bool LcnCoreRuntime::canInvokeOperation(const QString& methodName,
                                        bool isSensitive,
                                        const QString& remotePolicy,
                                        QString* refusalReasonOut) const {
    if (!isRemoteReadOnly()) {
        return true;
    }
    if (isSensitive) {
        if (refusalReasonOut) {
            *refusalReasonOut = QStringLiteral(
                "Operation '%1' refused in Mode T2-Remote: _sensitive payloads cannot cross remote "
                "tls-tcp facades [G327]").arg(methodName);
        }
        return false;
    }
    if (remotePolicy.compare(QLatin1String("never"), Qt::CaseInsensitive) == 0) {
        if (refusalReasonOut) {
            *refusalReasonOut = QStringLiteral(
                "Operation '%1' refused in Mode T2-Remote: remote=\"never\" policy class is "
                "local-only [G758]").arg(methodName);
        }
        return false;
    }
    return true;
}

bool LcnCoreRuntime::switchNodeMode(const NodeConnectionConfig& newConfig, QString* errorOut) {
    stop();
    // Nobody asks the node that is left any more, or changes anything there; start() says where the new one is.
    m_ctl->setSocketPath({});
    m_cli->setSocketPath({});
    m_shell->setSocketPath({});
    for (QString* where : {&m_activeSessionDir, &m_runDir, &m_ctlSocketPath, &m_cliSocketPath, &m_shellSocketPath}) where->clear();
    keepUiViews({});
    {
        std::lock_guard<std::mutex> lock(m_startErrorsMu);
        m_startErrors.clear();
    }
    // The development-trust selection is the operator's, made at launch; a switch from the UI
    // keeps it and cannot turn it on.
    const bool devTrust = m_config.allowDevTrust;
    m_config = newConfig;
    m_config.allowDevTrust = devTrust;
    keepNames(m_config.names);
    m_cachedDaemonInfo.reset();
    forgetRows();
    start();
    if (!m_started) {
        if (errorOut) *errorOut = m_lastError;
        return false;
    }
    return true;
}

bool LcnCoreRuntime::readModules() const {
    if (m_waiting) return false;   // the GUI thread would wait with it; the late answer reads the list
    const std::uint64_t reading = ++m_readings;
    // A list that cannot be read whole leaves the cache as it was.
    std::optional<std::vector<ModuleRecordInfo>> rows = readModuleRows();
    if (rows) keepRows(std::move(*rows), reading);
    return rows.has_value();
}

void LcnCoreRuntime::keepRows(std::vector<ModuleRecordInfo> rows, std::uint64_t reading) const {
    auto kept = std::make_shared<const std::vector<ModuleRecordInfo>>(std::move(rows));
    std::lock_guard<std::mutex> lock(m_rowsMu);
    if (reading < m_rowsReading) return;
    m_rowsReading = reading;
    m_rows = std::move(kept);
}

void LcnCoreRuntime::keepNames(logos::builtin::InstanceNames names) {
    auto kept = std::make_shared<const logos::builtin::InstanceNames>(std::move(names));
    std::lock_guard<std::mutex> lock(m_rowsMu);
    m_names = std::move(kept);
}

std::shared_ptr<const logos::builtin::InstanceNames> LcnCoreRuntime::names() const {
    std::lock_guard<std::mutex> lock(m_rowsMu);
    return m_names;
}

void LcnCoreRuntime::keepUiViews(UiViewsSettings settings) {
    auto kept = std::make_shared<const UiViewsSettings>(std::move(settings));
    std::lock_guard<std::mutex> lock(m_rowsMu);
    m_uiViews = std::move(kept);
}

std::shared_ptr<const UiViewsSettings> LcnCoreRuntime::uiViews() const {
    std::lock_guard<std::mutex> lock(m_rowsMu);
    return m_uiViews;
}

void LcnCoreRuntime::forgetRows() {
    std::lock_guard<std::mutex> lock(m_rowsMu);
    m_rowsReading = ++m_readings;
    m_rows.reset();
}

LcnCoreRuntime::ModuleRows LcnCoreRuntime::lastRows() const {
    static const ModuleRows none = std::make_shared<const std::vector<ModuleRecordInfo>>();
    std::lock_guard<std::mutex> lock(m_rowsMu);
    return m_rows ? m_rows : none;
}

LcnCoreRuntime::ModuleRows LcnCoreRuntime::freshRows() const {
    refreshCacheInternal();
    return lastRows();
}

bool LcnCoreRuntime::hasModules() const {
    std::lock_guard<std::mutex> lock(m_rowsMu);
    return m_rows != nullptr;
}

std::optional<std::vector<ModuleRecordInfo>> LcnCoreRuntime::readModuleRows(bool formerToo) const {
    if (!m_ctl || m_ctl->socketPath().empty()) return std::nullopt;
    const QString here = runtimeInstanceId();
    // Every page (Fable's F4): uninstall picks the instances to stop from this list.
    const auto records = logos::lcn::allModuleRecords(modulePagesOf(m_ctl.get(), 5000), QString(), nullptr);
    if (!records) return std::nullopt;

    std::vector<ModuleRecordInfo> rows;
    for (const Value& item : *records) {
        if (!item.is(Kind::Map)) continue;
        ModuleRecordInfo r;
        if (const Value* v = item.find("instance"); v && v->is(Kind::Text))
            r.instance = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
        if (const Value* v = item.find("module"); v && v->is(Kind::Text))
            r.module = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
        if (const Value* v = item.find("state"); v && v->is(Kind::Text))
            r.state = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
        if (const Value* v = item.find("placement"); v && v->is(Kind::Text))
            r.placement = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
        if (const Value* prov = item.find("provider"); prov && prov->is(Kind::Map)) {
            if (const Value* pid = prov->find("provider"); pid && pid->is(Kind::Text))
                r.providerId = QString::fromUtf8(pid->text_view().data(), static_cast<int>(pid->text_view().size()));
            if (const Value* rid = prov->find("runtime_instance_id"); rid && rid->is(Kind::Text))
                r.runtimeId = QString::fromUtf8(rid->text_view().data(), static_cast<int>(rid->text_view().size()));
            else if (const Value* rid2 = prov->find("runtime"); rid2 && rid2->is(Kind::Text))
                r.runtimeId = QString::fromUtf8(rid2->text_view().data(), static_cast<int>(rid2->text_view().size()));
        }
        if (const Value* pkg = item.find("package"); pkg && pkg->is(Kind::Map)) {
            if (const Value* pn = pkg->find("package"); pn && pn->is(Kind::Text))
                r.packageName = QString::fromUtf8(pn->text_view().data(), static_cast<int>(pn->text_view().size()));
            if (const Value* pv = pkg->find("version"); pv && pv->is(Kind::Text))
                r.packageVersion = QString::fromUtf8(pv->text_view().data(), static_cast<int>(pv->text_view().size()));
        }
        r.running = (r.state == QLatin1String("running") || r.state == QLatin1String("ready") ||
                     r.state == QLatin1String("started"));
        r.remote = !r.runtimeId.isEmpty() && !here.isEmpty() && r.runtimeId != here;
        // What a built-in was before an update is never the one that is meant.
        if (!formerToo && !r.remote && names()->isFormer(r.instance.toStdString())) continue;
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<ModuleRecordInfo> LcnCoreRuntime::listModuleRecords() const { return *freshRows(); }

std::optional<DaemonInfo> LcnCoreRuntime::daemonInfo() const {
    if (m_waiting || !m_ctl || m_ctl->socketPath().empty()) return m_cachedDaemonInfo;
    auto info = m_ctl->daemonInfo(nullptr, 2000);
    if (info) m_cachedDaemonInfo = info;
    return m_cachedDaemonInfo;
}

QStringList LcnCoreRuntime::namesIn(const ModuleRows& rows, bool runningOnly) const {
    QStringList out;
    for (const auto& m : *rows) {
        if (runningOnly && !m.running) continue;
        const QString key = shownName(m);
        if (!key.isEmpty() && !out.contains(key)) out.append(key);
    }
    return out;
}

bool LcnCoreRuntime::runsIn(const ModuleRows& rows, const QString& module) {
    return std::any_of(rows->cbegin(), rows->cend(),
                       [&module](const ModuleRecordInfo& m) { return m.running && m.module == module; });
}

QStringList LcnCoreRuntime::knownModules() const { return namesIn(freshRows(), false); }
QStringList LcnCoreRuntime::loadedModules() const { return namesIn(freshRows(), true); }
bool LcnCoreRuntime::moduleRuns(const QString& module) const { return runsIn(freshRows(), module); }

QString LcnCoreRuntime::presentName(const QString& name) const {
    return QString::fromStdString(names()->present(name.toStdString()));
}

QString LcnCoreRuntime::shownName(const ModuleRecordInfo& m) const {
    return m.instance.isEmpty() ? m.module : QString::fromStdString(names()->first(m.instance.toStdString()));
}

bool LcnCoreRuntime::isCalled(const ModuleRecordInfo& m, const QString& name) const {
    return m.instance == presentName(name) || m.module == name;
}

QString LcnCoreRuntime::resolveModuleNameFor(const QString& instanceOrModule) const {
    const ModuleRows rows = lastRows();
    for (const auto& m : *rows) {
        if (isCalled(m, instanceOrModule)) {
            if (!m.module.isEmpty()) return m.module;
        }
    }
    return instanceOrModule;
}

std::optional<std::uint64_t> LcnCoreRuntime::queryExecutionRevision(const QString& instance) const {
    return instance.isEmpty() ? std::nullopt : executionNumber(executionSummary(m_ctl.get(), runtimeInstanceId(), instance, nullptr), "revision");
}

bool LcnCoreRuntime::loadModule(const QString& name, LoadPolicy /*policy*/) {
    // This may run beside the window, and Basecamp may be on another node by the end of it: the start is for the node of now, or for none.
    const std::string node = m_ctl ? m_ctl->socketPath() : std::string();
    if (node.empty()) return false;
    QElapsedTimer waited;
    waited.start();
    const auto keep = [&](const StartError& why) {
        std::lock_guard<std::mutex> lock(m_startErrorsMu);
        if (m_ctl->socketPath() != node) return;
        if (why.why.isEmpty()) m_startErrors.erase(name);
        else m_startErrors[name] = why;
    };
    if (m_waiting) {
        keep({.why = kNoAnswerYet});
        return false;
    }
    // Check if already running (idempotent per ICoreRuntime contract).
    const ModuleRows rows = freshRows();
    if (m_ctl->socketPath() != node) return false;
    QString modName = name;
    QString instId = presentName(name);
    ModuleRecordInfo asked;
    for (const auto& m : *rows) {
        if (isCalled(m, name)) {
            if (m.running) return true;
            if (!m.module.isEmpty()) modName = m.module;
            if (!m.instance.isEmpty()) instId = m.instance;
            asked = m;
            break;
        }
    }
    if (const auto held = m_startGuard ? m_startGuard(instId, modName, asked.packageName, asked.packageVersion) : std::nullopt) {
        keep({.why = held->byName(), .held = true});
        return false;
    }
    // `start_module_request` requires `module` + optional `instance` ([P2-C1]).
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("module"), Value::text(modName.toStdString())});
    if (!instId.isEmpty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(instId.toStdString())});
    }
    const DaemonCtlClient ctl(node);
    const CtlReply rep = askForStart(ctl, "start_module", modName, Value::map(std::move(entries)));
    const StartEnd end = rep.ok ? endOfStart(ctl, rep, modName, instId, kStartWaitMs - waited.elapsed()) : refusedStart(ctl, rep, modName, instId);
    keep({.why = end.why, .failed = end.failed, .madeForAnotherCore = end.madeForAnotherCore,
          .node = node, .module = modName, .instance = instId, .wish = end.wish});
    refreshCacheInternal();
    return end.runs;
}

QString LcnCoreRuntime::lastStartError(const QString& name) const {
    std::lock_guard<std::mutex> lock(m_startErrorsMu);
    const auto it = m_startErrors.find(name);
    return it == m_startErrors.end() ? QString() : it->second.why;
}

bool LcnCoreRuntime::wasHeldBack(const QString& name) const {
    std::lock_guard<std::mutex> lock(m_startErrorsMu);
    const auto it = m_startErrors.find(name);
    return it != m_startErrors.end() && it->second.held;
}

bool LcnCoreRuntime::wasMadeForAnotherCore(const QString& name) const {
    std::lock_guard<std::mutex> lock(m_startErrorsMu);
    const auto it = m_startErrors.find(name);
    return it != m_startErrors.end() && it->second.madeForAnotherCore;
}

bool LcnCoreRuntime::unloadModule(const QString& name, bool /*withDependents*/) {
    if (m_waiting || !m_ctl || m_ctl->socketPath().empty()) return false;
    (void)freshRows();
    const bool isTaken = stopOf(name)().isEmpty();
    refreshCacheInternal();
    return isTaken;
}

std::function<QString()> LcnCoreRuntime::stopOf(const QString& name) const {
    if (m_waiting || !m_ctl || m_ctl->socketPath().empty()) return [] { return kNoAnswerYet; };
    const ModuleRows rows = lastRows();
    QString modName = name;
    QString instId = presentName(name);
    for (const auto& m : *rows) {
        if (isCalled(m, name)) {
            if (!m.module.isEmpty()) modName = m.module;
            if (!m.instance.isEmpty()) instId = m.instance;
            break;
        }
    }
    return [node = m_ctl->socketPath(), modName, instId]() -> QString {
        const CtlReply rep = askForStop(DaemonCtlClient(node), modName, instId);
        if (rep.ok) return {};
        return rep.no_answer ? QStringLiteral("logosd did not answer. The module may stop all the same.") : ctlReason(rep);
    };
}

bool LcnCoreRuntime::isAnotherBuildOffered(const QString& name) const {
    std::lock_guard<std::mutex> lock(m_startErrorsMu);
    const auto it = m_startErrors.find(name);
    return it != m_startErrors.end() && it->second.anotherBuild;
}

// A build is known by the commitment of its manifest: a package that is signed again is another file with the same build. Without a version
// the Package Manager inspects what it would install. What it cannot tell is no.
bool LcnCoreRuntime::wouldBringAnotherBuild(const QString& package) const {
    const QVariantList installed = listInstalledPackages();
    for (const QVariant& record : installed) {
        const QVariantMap identity = record.toMap().value(QStringLiteral("identity")).toMap();
        if (identity.value(QStringLiteral("package")).toString() != package) continue;
        const auto here = installedInspection(installed, package, identity.value(QStringLiteral("version")).toString());
        const auto offered = here ? inspectPackage(package, QString(), std::nullopt, nullptr, 20000) : std::nullopt;
        return offered && offered->commitment != here->commitment;
    }
    return false;
}

void LcnCoreRuntime::giveUp(const QString& name, const QString& package) {
    StartError last;
    {
        std::lock_guard<std::mutex> lock(m_startErrorsMu);
        const auto it = m_startErrors.find(name);
        if (it == m_startErrors.end() || !it->second.failed) return;
        last = it->second;
        if (last.node != m_ctl->socketPath()) return;
    }
    stopWished(DaemonCtlClient(last.node), last.module, last.instance, last.wish, QStringLiteral("did not start"));
    if (last.madeForAnotherCore && wouldBringAnotherBuild(package)) {
        std::lock_guard<std::mutex> lock(m_startErrorsMu);
        if (const auto it = m_startErrors.find(name); it != m_startErrors.end() && it->second.node == last.node) it->second.anotherBuild = true;
    }
    refreshCacheInternal();
}

std::vector<ModuleRun> LcnCoreRuntime::runsOf(const QStringList& modules) const {
    std::vector<ModuleRun> runs;
    if (m_waiting || !m_ctl || m_ctl->socketPath().empty() || modules.isEmpty()) return runs;
    const DaemonCtlClient ctl(m_ctl->socketPath());
    const ModuleRows rows = freshRows();
    for (const QString& module : modules) {
        const auto row = std::find_if(rows->begin(), rows->end(), [&](const ModuleRecordInfo& m) { return isCalled(m, module); });
        if (row == rows->end() || row->remote) continue;
        QVariantMap now;
        for (int looks = 0; now.isEmpty() && looks < 3; ++looks) {
            if (looks > 0) QThread::msleep(kLookAgainMs);
            now = readinessOf(ctl, row->module, row->instance);
        }
        if (now.isEmpty()) qWarning().noquote() << "LcnCoreRuntime: logosd did not say how" << row->instance << "stands; it is left as it is";
        else if (const auto wish = executionNumber(now, "intent_revision")) runs.push_back({row->module, row->instance, wish});
    }
    return runs;
}

QSet<QString> LcnCoreRuntime::runningOnceEnded(const QString& module, int mostMs, const std::atomic<bool>& isOver) const {
    QElapsedTimer waited;
    waited.start();
    while (true) {
        QSet<QString> running;
        bool isThere = false;
        const ModuleRows rows = freshRows();
        for (const auto& m : *rows) {
            if (m.state == QLatin1String("unloaded") || m.state == QLatin1String("error")) continue;
            if (m.state != QLatin1String("stopping")) running.insert(m.module);
            isThere = isThere || m.module == module;
        }
        if (!isThere || isOver || waited.elapsed() >= mostMs) return running;
        QThread::msleep(200);
    }
}

void LcnCoreRuntime::stopRun(const ModuleRun& run, const QString& app, const std::atomic<bool>& isOver) const {
    if (!m_ctl || m_ctl->socketPath().empty()) return;
    const DaemonCtlClient ctl(m_ctl->socketPath());
    const ModuleRows rows = freshRows();
    if (std::none_of(rows->begin(), rows->end(), [&run](const ModuleRecordInfo& m) { return m.instance == run.instance; })) return;   // uninstalled
    stopWished(ctl, run.module, run.instance, run.wish, QStringLiteral("runs on after %1 was closed").arg(app));
    // logosd answers once it has begun, and until the end it refuses a new start ([SPEC RUNTIME §9.1]).
    QElapsedTimer waited;
    waited.start();
    while (!isOver && readinessOf(ctl, run.module, run.instance).value(QStringLiteral("state")).toString() == QLatin1String("stopping")) {
        if (waited.elapsed() >= kStartWaitMs) {
            qWarning().noquote() << "LcnCoreRuntime:" << run.instance << "was stopped after" << app << "was closed, and has not ended yet";
            break;
        }
        QThread::msleep(200);
    }
    refreshCacheInternal();
}

QString LcnCoreRuntime::registerModuleFile(const QString& /*path*/) {
    // Under logos-core-nim, modules are installed via logos_package_manager + set-package-pin
    // rather than raw path registration.
    return {};
}

QString LcnCoreRuntime::modulesInfoJson() const { return infoOf(freshRows()); }

QString LcnCoreRuntime::infoOf(const ModuleRows& rows) const {
    QJsonArray arr;
    for (const auto& m : *rows) {
        QJsonObject obj;
        obj[QStringLiteral("name")] = shownName(m);
        obj[QStringLiteral("module")] = m.module;
        obj[QStringLiteral("state")] = m.state;
        obj[QStringLiteral("placement")] = m.placement;
        obj[QStringLiteral("loaded")] = m.running;
        obj[QStringLiteral("remote")] = m.remote;
        obj[QStringLiteral("version")] = m.packageVersion;
        obj[QStringLiteral("dependencies")] = QJsonArray{};
        obj[QStringLiteral("optional_dependencies")] = QJsonArray{};
        arr.append(obj);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void LcnCoreRuntime::refreshModules() { refreshCacheInternal(); }

QVariantList LcnCoreRuntime::allStats() const {
    QVariantList out;
    if (m_waiting || !m_ctl || m_ctl->socketPath().empty()) return out;
    auto stats = m_ctl->hostStats(nullptr, 2000);
    if (!stats) return out;
    for (const auto& h : stats->hosts) {
        QVariantMap row;
        const QString name =
            QString::fromStdString(h.instance.empty() ? h.module : names()->first(h.instance));
        row[QStringLiteral("name")] = name;
        row[QStringLiteral("module")] = QString::fromStdString(h.module);
        row[QStringLiteral("pid")] = static_cast<qulonglong>(h.pid);
        row[QStringLiteral("rssBytes")] = static_cast<qulonglong>(h.rss_bytes);
        row[QStringLiteral("memoryMb")] = static_cast<double>(h.rss_bytes) / (1024.0 * 1024.0);
        row[QStringLiteral("cpuTimeMs")] = static_cast<qulonglong>(h.cpu_time_ms);
        row[QStringLiteral("cpuPercent")] = 0.0;
        out.append(row);
    }
    return out;
}

bool LcnCoreRuntime::recoverModule(const QString& name, QString* errorOut) {
    const QString instance = presentName(name);
    if (!m_ctl) return false;
    if (m_waiting) {
        setErr(errorOut, kNoAnswerYet);
        return false;
    }
    refreshCacheInternal();
    const QString modName = resolveModuleNameFor(instance);
    if (const auto held = m_startGuard ? m_startGuard(instance, modName, {}, {}) : std::nullopt) {
        if (errorOut) *errorOut = held->byName();
        return false;
    }
    const std::uint64_t execRev = queryExecutionRevision(instance).value_or(0);
    QElapsedTimer waited;
    waited.start();
    // `recover_module_request` requires `module`, `instance`, and `expected_execution_revision` ([P2-C1]).
    const CtlReply rep = askForStart(*m_ctl, "recover_module", modName, Value::map({
        Entry{Value::text("expected_execution_revision"), Value::uint(execRev)},
        Entry{Value::text("instance"), Value::text(instance.toStdString())},
        Entry{Value::text("module"), Value::text(modName.toStdString())},
    }));
    const StartEnd end = rep.ok ? endOfStart(*m_ctl, rep, modName, instance, kStartWaitMs - waited.elapsed())
                                : StartEnd{.why = QString::fromStdString(rep.error_message)};
    if (!end.runs && errorOut) *errorOut = end.why;
    refreshCacheInternal();
    return end.runs;
}

QVariantMap LcnCoreRuntime::getPermissionSettings(const QString& instance, QString* errorOut) const {
    const QString here = runtimeInstanceId();
    if (!m_ctl || here.isEmpty()) {
        setErr(errorOut, kNoAnswerYet);
        return {};
    }
    // `get_permission_settings_request` uses `target: { runtime_instance_id, module_instance_id }` ([P2-C1]).
    const Value req = GrantBuilder::buildGetPermissionSettingsRequest(
        ModuleInstanceAddress{here.toStdString(), presentName(instance).toStdString()});
    const CtlReply rep = m_ctl->rcCallValue(
        "get_permission_settings",
        req,
        std::nullopt,
        10000);
    if (!rep.ok) {
        if (errorOut) *errorOut = QString::fromStdString(rep.error_message);
        return {};
    }
    return decodeCborMapToVariant(rep.result_cbor);
}

bool LcnCoreRuntime::updatePermissionSettings(const QString& instance,
                                              quint64 expectedRevision,
                                              const std::vector<PermissionSpec>& permissions,
                                              QString* errorOut) {
    const QString here = runtimeInstanceId();
    if (!m_ctl || here.isEmpty()) {
        setErr(errorOut, kNoAnswerYet);
        return false;
    }
    // `update_permission_settings_request` uses `target: { runtime_instance_id, module_instance_id }` ([P2-C1]).
    const Value req = GrantBuilder::buildUpdatePermissionSettingsRequest(
        ModuleInstanceAddress{here.toStdString(), presentName(instance).toStdString()},
        expectedRevision, permissions);
    const CtlReply rep = m_ctl->rcCallValue("update_permission_settings", req, std::nullopt, 15000);
    if (!rep.ok && errorOut) *errorOut = QString::fromStdString(rep.error_message);
    return rep.ok;
}

// More than the authority keeps; one that goes on past them does not end.
static constexpr int kMaxGrantPages = 1024;

QVariantList LcnCoreRuntime::listGrants(const QString& targetInstance, QString* errorOut) const {
    const QString here = runtimeInstanceId();
    if (!m_cli || here.isEmpty()) {
        setErr(errorOut, kNoAnswerYet);   // never "there are none"
        return {};
    }
    // [G967 on] lcn_call asks the Capability Authority as itself (its consumer address); what it
    // sees is what the operator's `inspect` rule for lcn_call shows.
    QJsonObject request{
        {QStringLiteral("consumer"),
         QJsonObject{{QStringLiteral("module_instance_id"), QLatin1String(kCliInstance)},
                     {QStringLiteral("runtime_instance_id"), here}}},
    };
    if (!targetInstance.isEmpty()) {
        request.insert(QStringLiteral("target"),
                       QJsonObject{{QStringLiteral("module_instance_id"), targetInstance},
                                   {QStringLiteral("runtime_instance_id"), here}});
    }
    // Page by page: the authority keeps revoked grants too, and the shell asks which ones there ever were.
    QVariantList grants;
    for (int page = 0; page < kMaxGrantPages; ++page) {
        const LcnCallResult r = m_cli->run(
            cliCallCommand(QStringLiteral("logos_capability_authority"), QStringLiteral("authority"),
                           QStringLiteral("list_grants"), request),
            20000);
        if (!r.ok()) {
            if (errorOut) *errorOut = r.failureText();
            return {};
        }
        const QJsonObject answer = r.result().toObject();
        grants += answer.value(QStringLiteral("grants")).toArray().toVariantList();
        const QJsonValue next = answer.value(QStringLiteral("next_cursor"));
        if (next.toString().isEmpty()) return grants;
        request.insert(QStringLiteral("cursor"), next);
    }
    if (errorOut) *errorOut = QStringLiteral("the authority's list of grants does not end");
    return {};
}

bool LcnCoreRuntime::revokeGrant(const QString& grantId, const QString& /*reason*/, QString* errorOut) {
    if (!m_cli || grantId.isEmpty()) return false;
    // `logosctl grant revoke`'s command: the operator's `revoke` rules decide it (G728). lcn_call
    // names its own reason.
    const LcnCallResult r = m_cli->run(cliGrantRevokeCommand(grantId), 20000);
    if (!r.ok() && errorOut) *errorOut = r.failureText();
    return r.ok();
}

std::pair<QString, QString> LcnCoreRuntime::cliProviderFor(const QString& moduleOrInstance) const {
    const ModuleRows rows = lastRows();
    for (const auto& m : *rows) {
        if (isCalled(m, moduleOrInstance)) {
            return {m.module.isEmpty() ? moduleOrInstance : m.module, m.instance};
        }
    }
    return {moduleOrInstance, QString()};
}

QVariantMap LcnCoreRuntime::describeProvider(const QString& moduleOrInstance, QString* errorOut) const {
    if (!m_cli) return {};
    if (m_waiting) {
        setErr(errorOut, kNoAnswerYet);
        return {};
    }
    refreshCacheInternal();
    const auto [module, instance] = cliProviderFor(moduleOrInstance);
    const LcnCallResult r = m_cli->run(cliDescribeCommand(module, instance), 20000);
    if (!r.ok()) {
        if (errorOut) *errorOut = r.failureText();
        return {};
    }
    // {module, instance, provider, node, selected, contracts, record, methods[{method, name,
    // contract, request, response, marked}], events[{event, contract, payload}]}
    return r.result().toObject().toVariantMap();
}

QVariantMap LcnCoreRuntime::invokeInspectorMethod(const QString& moduleOrInstance,
                                                  const QString& methodName,
                                                  const QVariantMap& paramsMap,
                                                  QString* errorOut) const {
    if (!m_cli) {
        if (errorOut) *errorOut = QStringLiteral("Not connected to a node");
        return {};
    }
    if (m_waiting) {
        setErr(errorOut, kNoAnswerYet);
        return {};
    }
    refreshCacheInternal();
    // Mode T2-Remote fail-closed policy guard ([G327] _sensitive, [G758] remote="never"): a marked
    // method is refused here before anything is sent; lcn_call refuses one on any path as well.
    if (isRemoteReadOnly()) {
        const QVariantMap desc = describeProvider(moduleOrInstance, errorOut);
        if (desc.isEmpty()) return {};
        for (const QVariant& mv : desc.value(QStringLiteral("methods")).toList()) {
            const QVariantMap mm = mv.toMap();
            if (mm.value(QStringLiteral("method")).toString() == methodName ||
                mm.value(QStringLiteral("name")).toString() == methodName) {
                if (!canInvokeOperation(methodName, mm.value(QStringLiteral("marked")).toBool(), {}, errorOut)) {
                    return {};
                }
                break;
            }
        }
    }
    const auto [module, instance] = cliProviderFor(moduleOrInstance);
    const LcnCallResult r =
        m_cli->run(cliCallCommand(module, instance, methodName, variantMapToCliJson(paramsMap)), 20000);
    if (!r.ok()) {
        if (errorOut) *errorOut = r.failureText();
        return {};
    }
    const QJsonValue result = r.result();
    if (result.isObject()) return result.toObject().toVariantMap();
    return QVariantMap{{QStringLiteral("result"), result.toVariant()}};
}

QVariantList LcnCoreRuntime::listInstalledPackages(QString* errorOut) const {
    if (m_waiting) {
        setErr(errorOut, kNoAnswerYet);
        return {};
    }
    if (uiViews()->present)
        return everyPackage(
            [this](const QVariantMap& request, QString* why) {
                return const_cast<LcnCoreRuntime*>(this)->callShellTarget(QLatin1String(kShellTargetPackageManager),
                                                                          QStringLiteral("list_installed_packages"), request, why);
            },
            errorOut);
    if (!m_cli) {
        if (errorOut) *errorOut = QStringLiteral("lcn_call is not available");
        return {};
    }
    const LcnCallResult r = m_cli->run(cliPackageCommand(QStringLiteral("list")), 30000);   // every page [G503]
    if (!r.ok()) {
        if (errorOut) *errorOut = r.failureText();
        return {};
    }
    return r.result().toObject().value(QStringLiteral("packages")).toArray().toVariantList();
}

QVariantList LcnCoreRuntime::listAvailablePackages(QString* errorOut) const {
    if (m_waiting) {
        setErr(errorOut, kNoAnswerYet);
        return {};
    }
    if (uiViews()->present)
        return everyPackage(
            [this](const QVariantMap& request, QString* why) {
                return const_cast<LcnCoreRuntime*>(this)->callShellTarget(QLatin1String(kShellTargetPackageManager),
                                                                          QStringLiteral("list_packages"), request, why);
            },
            errorOut);
    if (!m_cli) {
        if (errorOut) *errorOut = QStringLiteral("lcn_call is not available");
        return {};
    }
    return everyPackage(
        [this](const QVariantMap& request, QString* why) {
            const LcnCallResult r = m_cli->run(
                cliCallCommand(QStringLiteral("logos_package_manager"), QStringLiteral("package_manager"),
                               QStringLiteral("list_packages"), QJsonObject::fromVariantMap(request)),
                30000);
            if (!r.ok()) *why = r.failureText();
            return r.result().toObject().toVariantMap();
        },
        errorOut);
}

QString LcnCoreRuntime::pmStateDir() const {
    if (!m_config.pmStateDir.isEmpty()) return m_config.pmStateDir;
    if (!m_activeSessionDir.isEmpty()) {
        return QDir(m_activeSessionDir).filePath(QStringLiteral("state/modules/pm"));
    }
    return {};
}

QString LcnCoreRuntime::qtViewConfigDeclPath() const {
    if (!m_config.qtViewConfigDeclPath.isEmpty()) return m_config.qtViewConfigDeclPath;
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir::cleanPath(appDir + QStringLiteral("/../Resources/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor")),
        QDir::cleanPath(appDir + QStringLiteral("/../Resources/share/lcn-view-kit/qt_view_config.configuration-declaration.cbor")),
        QDir::cleanPath(appDir + QStringLiteral("/../share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor")),
        QDir::cleanPath(appDir + QStringLiteral("/../share/lcn-view-kit/qt_view_config.configuration-declaration.cbor")),
    };
    for (const QString& c : candidates) {
        if (QFileInfo::exists(c)) return c;
    }
    return {};
}

// ── basecamp_shell and the per-app views ([G967 on]) ─────────────────────────

bool LcnCoreRuntime::shellHasTarget(const QString& target) const {
    if (!m_shell || !uiViews()->present) return false;
    QString err;
    if (!m_shell->ensureConnected(5000, &err)) return false;
    return m_shell->targetIndex(target).has_value();
}

QVariantMap LcnCoreRuntime::callShellTarget(const QString& target, const QString& method,
                                            const QVariantMap& params, QString* errorOut) {
    if (!m_shell || !uiViews()->present) {
        if (errorOut) *errorOut = QStringLiteral("The node has no basecamp_shell (no ui_views section)");
        return {};
    }
    return m_shell->call(target, method, params, 15000, errorOut);
}

std::optional<ViewPairsSnapshot> LcnCoreRuntime::viewPairs(QString* errorOut) const {
    if (!uiViews()->present) {
        if (errorOut) *errorOut = QStringLiteral("The node has no ui_views section");
        return std::nullopt;
    }
    return m_pairSource->snapshot(errorOut);
}

void LcnCoreRuntime::setViewPairSource(std::shared_ptr<IViewPairSource> source) {
    m_pairSource = source ? std::move(source) : std::make_shared<CtlViewPairSource>(*m_ctl);
}

bool LcnCoreRuntime::appMayRunInProcess(const QString& app) const {
    QString err;
    const auto snap = viewPairs(&err);
    if (!snap) {
        if (uiViews()->present) qWarning().noquote() << "LcnCoreRuntime:" << err;
        return false;
    }
    return snap->inProcess.contains(app);
}

std::optional<ViewPair> LcnCoreRuntime::viewPairFor(const QString& app, QString* errorOut) const {
    const auto snap = viewPairs(errorOut);
    if (!snap) return std::nullopt;
    return readyPairFor(snap->pairs, app, errorOut);
}

std::shared_ptr<ViewConnection> LcnCoreRuntime::appView(const QString& app) const {
    std::lock_guard<std::mutex> lock(m_viewsMu);
    const auto it = m_views.find(app);
    return it == m_views.end() ? nullptr : it->second;
}

std::shared_ptr<ViewConnection> LcnCoreRuntime::openAppView(const QString& app, QString* errorOut) {
    if (auto existing = appView(app)) {
        if (existing->isOpen()) return existing;
        // Its connections ended (the instance stopped, or answered as another): start again.
        std::lock_guard<std::mutex> lock(m_viewsMu);
        if (const auto it = m_views.find(app); it != m_views.end() && it->second == existing) m_views.erase(it);
    }
    if (!uiViews()->present) {
        if (errorOut) *errorOut = QStringLiteral("The node has no ui_views section, so %1 has no view instance").arg(app);
        return {};
    }
    const auto pair = viewPairFor(app, errorOut);
    if (!pair) return {};
    // start_module (or recover_module) once; a view that fails init, as one started without
    // logosd's input does, is unavailable rather than retried.
    QString startErr;
    if (!ensureInstanceRunning(QLatin1String(kViewModule), pair->view, 30000, &startErr, /*actOnce=*/true)) {
        if (errorOut) *errorOut = QStringLiteral("%1's view is unavailable: %2").arg(app, startErr);
        return {};
    }
    // The instance binds its socket during initialization. Its absence is waited for briefly; a
    // socket that never appears is an unavailable view, and the connect is tried once.
    QElapsedTimer t;
    t.start();
    while (!QFileInfo::exists(pair->socket) && t.elapsed() < 5000) QThread::msleep(20);
    if (!QFileInfo::exists(pair->socket)) {
        if (errorOut) *errorOut = QStringLiteral("%1's view is unavailable: its view instance bound no socket").arg(app);
        return {};
    }
    // kRoleFreeMs: the shell hello is retried while the relay still holds the role (NOT_READY).
    const std::shared_ptr<ViewConnection> vc =
        ViewConnection::open(app, pair->socket, pair->view, ViewConnection::kRoleFreeMs, errorOut);
    if (!vc) return {};
    std::lock_guard<std::mutex> lock(m_viewsMu);
    auto [it, inserted] = m_views.emplace(app, vc);
    if (!inserted) {
        vc->close();
        return it->second;
    }
    return vc;
}

void LcnCoreRuntime::closeAppView(const QString& app) {
    std::shared_ptr<ViewConnection> vc;
    {
        std::lock_guard<std::mutex> lock(m_viewsMu);
        const auto it = m_views.find(app);
        if (it == m_views.end()) return;
        vc = std::move(it->second);
        m_views.erase(it);
    }
    vc->close();
    // The view instance has nobody to serve until the app opens again.
    if (const auto pair = viewPairFor(app)) (void)unloadModule(pair->view);
}

bool LcnCoreRuntime::ensureInstanceRunning(const QString& module, const QString& name, int timeoutMs,
                                           QString* errorOut, bool actOnce) {
    const QString instance = presentName(name);
    if (!m_ctl || m_ctl->socketPath().empty()) {
        if (errorOut) *errorOut = QStringLiteral("Not connected to a node");
        return false;
    }
    if (m_waiting) {
        setErr(errorOut, kNoAnswerYet);
        return false;
    }
    QElapsedTimer t;
    t.start();
    int backoffMs = 20;
    QString lastState;
    bool actedBefore = false;
    // lcn_call's activator calls this on the store step's and the uninstall's threads.
    const bool gui = logos::lcn::workers::onGuiThread();
    while (t.elapsed() < timeoutMs) {
        const std::uint64_t reading = ++m_readings;
        std::optional<std::vector<ModuleRecordInfo>> rows = readModuleRows();
        if (rows) keepRows(*rows, reading);
        if (!rows && !gui) {
            // Unread, off the GUI thread: what was read before may be from before the change that asks for this, so
            // ask again rather than act on it.
            QThread::msleep(static_cast<unsigned long>(backoffMs));
            backoffMs = std::min(backoffMs * 2, 500);
            continue;
        }
        const ModuleRows before = rows ? nullptr : lastRows();
        const std::vector<ModuleRecordInfo>& seen = rows ? *rows : *before;
        const ModuleRecordInfo* rec = nullptr;
        for (const auto& m : seen) {
            if (m.instance == instance) {
                rec = &m;
                break;
            }
        }
        lastState = rec ? rec->state : QStringLiteral("unloaded");
        if (rec && rec->running) return true;
        const bool failed = lastState == QLatin1String("error") || lastState == QLatin1String("failed");
        if (actOnce && actedBefore) {
            if (failed) {
                if (errorOut) *errorOut = QStringLiteral("%1 failed to start (state %2)").arg(instance, lastState);
                return false;
            }
            QThread::msleep(static_cast<unsigned long>(backoffMs));
            backoffMs = std::min(backoffMs * 2, 500);
            continue;
        }
        if (const auto held = m_startGuard ? m_startGuard(instance, module, {}, {}) : std::nullopt) {
            if (errorOut) *errorOut = held->byName();
            return false;
        }
        const Value start = Value::map({
            Entry{Value::text("instance"), Value::text(instance.toStdString())},
            Entry{Value::text("module"), Value::text(module.toStdString())},
        });
        CtlReply rep;
        bool acted = false;
        if (failed) {
            // A requested intent recovers; any other start is refused as a recovery and starts.
            const std::uint64_t execRev = queryExecutionRevision(instance).value_or(0);
            rep = askForStart(*m_ctl, "recover_module", module, Value::map({
                Entry{Value::text("expected_execution_revision"), Value::uint(execRev)},
                Entry{Value::text("instance"), Value::text(instance.toStdString())},
                Entry{Value::text("module"), Value::text(module.toStdString())},
            }));
            acted = true;
            if (!rep.ok && rep.error_reason != "stale-revision" && rep.rc_code != 8) {
                rep = askForStart(*m_ctl, "start_module", module, start);
            }
        } else if (lastState == QLatin1String("unloaded") || lastState == QLatin1String("stopped")) {
            rep = askForStart(*m_ctl, "start_module", module, start);
            acted = true;
        }
        // A start NOT_READY refused (a cleanup still running) may be asked again, even once only.
        actedBefore = actedBefore || (acted && rep.ok);
        // NOT_READY (a cleanup not yet resolved) and a stale revision are read again; any other
        // refusal ends the wait.
        if (acted && !rep.ok && rep.rc_code != 8 && rep.error_reason != "stale-revision") {
            if (errorOut) {
                *errorOut = QStringLiteral("%1 could not be started: %2")
                                .arg(instance,
                                     rep.error_message.empty() ? QString::fromStdString(rep.error_reason)
                                                               : QString::fromStdString(rep.error_message));
            }
            return false;
        }
        QThread::msleep(static_cast<unsigned long>(backoffMs));
        backoffMs = std::min(backoffMs * 2, 500);
    }
    if (errorOut) {
        *errorOut = QStringLiteral("%1 did not become ready within %2 ms (last state %3)")
                        .arg(instance)
                        .arg(timeoutMs)
                        .arg(lastState);
    }
    return false;
}

bool LcnCoreRuntime::activateSystemInstance(const QString& module, const QString& instance,
                                            const QString& socketPath, int timeoutMs, QString* errorOut) {
    QElapsedTimer t;
    t.start();
    if (!ensureInstanceRunning(module, instance, timeoutMs, errorOut)) return false;
    // It waits for the socket, not for start_module's answer (DAEMON.md §7a).
    while (t.elapsed() < timeoutMs) {
        if (QFileInfo::exists(socketPath)) return true;
        QThread::msleep(20);
    }
    if (errorOut) *errorOut = QStringLiteral("%1 is ready but %2 did not appear").arg(instance, socketPath);
    return false;
}

bool LcnCoreRuntime::uninstallModuleCleanup(const QString& instanceId,
                                            const QString& moduleName,
                                            const QString& packageName,
                                            const QString& packageVersion,
                                            QString* errorOut) {
    std::vector<logos::lcn::UninstallInstance> instances;
    if (!instanceId.isEmpty()) instances.push_back({instanceId, moduleName});
    return uninstallInstances(instances, packageName, packageVersion, errorOut);
}

std::optional<std::vector<logos::lcn::UninstallInstance>> LcnCoreRuntime::packageInstances(const QString& package,
                                                                                         const QString& version,
                                                                                         QString* errorOut) const {
    if (!hasAnswered()) {   // see mayUninstall; and no waiting here on the window's own thread
        setErr(errorOut, kNoAnswerYet);
        return std::nullopt;
    }
    // Read whole now (A2 on 8d64782), not the cache: an instance made since the cache was filled
    // would not be stopped, and the package would go under it.
    QSet<QString> declaredModules;
    if (m_cli && !package.isEmpty()) {
        const LcnCallResult r = m_cli->run(cliPackageCommand(QStringLiteral("list"), package), 30000);
        if (r.ok()) {
            for (const QJsonValue& pv : r.result().toObject().value(QStringLiteral("packages")).toArray()) {
                const QJsonObject rec = pv.toObject();
                const QJsonObject id = rec.value(QStringLiteral("identity")).toObject();
                if (id.value(QStringLiteral("package")).toString() != package) continue;
                if (!version.isEmpty() && id.value(QStringLiteral("version")).toString() != version) continue;
                for (const QJsonValue& mv : rec.value(QStringLiteral("modules")).toArray()) {
                    const QString mn = mv.toObject().value(QStringLiteral("module")).toString();
                    if (!mn.isEmpty()) declaredModules.insert(mn);
                }
            }
        }
    }
    std::optional<std::vector<logos::lcn::InstanceRow>> rows;
    const std::uint64_t reading = ++m_readings;
    if (std::optional<std::vector<ModuleRecordInfo>> records = readModuleRows()) {
        rows.emplace();
        for (const ModuleRecordInfo& r : *records) {
            QString pkgName = r.packageName;
            QString pkgVer = r.packageVersion;
            if (pkgName.isEmpty() && !r.module.isEmpty() && declaredModules.contains(r.module)) {
                pkgName = package;
                pkgVer = version;
            }
            rows->push_back({r.instance, r.module, pkgName, pkgVer});
        }
        keepRows(std::move(*records), reading);
    }
    const auto pair = viewPairFor(package);
    auto instances = logos::lcn::instancesToStop(rows, pair ? pair->backend : QString(), package, version);
    if (instances) {
        // [B1A-R9] Strict LIFO teardown: stop/clear/retire view modules (`*_view`) BEFORE their
        // paired backend modules so no live view ever outlives its backend during uninstall.
        std::stable_sort(instances->begin(), instances->end(),
                         [](const logos::lcn::UninstallInstance& a, const logos::lcn::UninstallInstance& b) {
                             const bool aView = a.module.endsWith(QLatin1String("_view"));
                             const bool bView = b.module.endsWith(QLatin1String("_view"));
                             return aView && !bView;
                         });
    }
    if (!instances && errorOut)
        *errorOut = QStringLiteral("The node's module list could not be read, so it is not known which instances of "
                                   "%1 run. Nothing was uninstalled.")
                        .arg(package);
    return instances;
}

bool LcnCoreRuntime::uninstallPackage(const QString& package, const QString& version, QString* errorOut) {
    // Every instance stopped before anything of the package goes, and the package removed once,
    // after all of them (Fable's F6).
    const auto instances = packageInstances(package, version, errorOut);
    if (!instances) return false;
    return uninstallInstances(*instances, package, version, errorOut);
}

void LcnCoreRuntime::uninstallPackageOffThread(const QString& package, const QString& version, QObject* context,
                                               std::function<void(bool ok, const QString& error)> done) {
    // Whatever asks logosd runs away from the GUI thread, where the install's steps run: also the reading of the instances,
    // since a busy logosd is asked again there. Closing the app's view stays here, between the two.
    const auto job = std::make_shared<UninstallJob>(UninstallJob{{}, package, version});
    logos::lcn::runOffThread(
        context,
        [this, job](QString* e) {
            auto instances = packageInstances(job->package, job->version, e);
            if (!instances || !mayUninstall(job->package, e)) return false;
            job->instances = std::move(*instances);
            return true;
        },
        [this, job, ctx = QPointer<QObject>(context), done = std::move(done)](bool may, const QString& why) {
            if (!may) {
                if (done) done(false, why);
                return;
            }
            if (!job->package.isEmpty()) closeAppView(job->package);
            logos::lcn::runOffThread(
                ctx,
                [this, job](QString* e) {
                    const bool ok = runUninstallJob(*job, e);
                    refreshCacheInternal();
                    return ok;
                },
                done);
        });
}

bool LcnCoreRuntime::uninstallInstances(const std::vector<logos::lcn::UninstallInstance>& instances,
                                        const QString& packageName, const QString& packageVersion,
                                        QString* errorOut) {
    if (!mayUninstall(packageName, errorOut)) return false;
    // [G967 on] The app's view: its connections end (and with them every file id it held) and its
    // view instance stops. logosd retires the view and removes the pair during revoke-auto-grants
    // (G975); a view is never retired from here.
    if (!packageName.isEmpty()) closeAppView(packageName);
    const bool ok = runUninstallJob(UninstallJob{instances, packageName, packageVersion}, errorOut);
    refreshCacheInternal();
    return ok;
}

bool LcnCoreRuntime::mayUninstall(const QString& packageName, QString* errorOut) const {
    // Without logosd's id neither the grants of these instances can be read nor the instances retired. An answer in the
    // middle of an uninstall would let the second go through without the first.
    if (!hasAnswered()) {
        setErr(errorOut, kNoAnswerYet);
        return false;
    }
    // A built-in app is part of the deployment, not a package: its pair changes offline, with the
    // bundle, and logosd refuses its uninstall steps (G984).
    if (!packageName.isEmpty()) {
        if (const auto pair = viewPairFor(packageName); pair && pair->configured) {
            if (errorOut)
                *errorOut = QStringLiteral("%1 comes with Logos Basecamp and is not uninstalled").arg(packageName);
            return false;
        }
    }
    return true;
}

bool LcnCoreRuntime::runUninstallJob(const UninstallJob& job, QString* errorOut) const {
    return logos::lcn::runUninstall(job.instances, job.package, job.version, uninstallOps(), errorOut);
}

logos::lcn::UninstallOps LcnCoreRuntime::uninstallOps() const {
    // Any thread: the ops use logosctl.sock and lcn_call only, never the module cache or the views.
    // UninstallOrder.h has the order and what each step's answer means (Fable's F6).
    logos::lcn::UninstallOps ops;
    ops.cliGrants = [this](const QString& instance) {
        // The grants lcn_call issued to this instance, revoked explicitly ([O2/G728]); logosd's
        // protected grants go with revoke-auto-grants (GrantBuilder::grantsIssuedByCli).
        std::vector<GrantSummary> summaries;
        for (const QVariant& g : listGrants(instance)) {
            const QVariantMap gm = g.toMap();
            const QVariantMap issuer = gm.value(QStringLiteral("issuer")).toMap();
            summaries.push_back(GrantSummary{
                gm.value(QStringLiteral("grant_id")).toString().toStdString(),
                gm.value(QStringLiteral("status")).toString().toStdString(),
                issuer.value(QStringLiteral("kind")).toString().toStdString(),
                issuer.value(QStringLiteral("module")).toMap().value(QStringLiteral("module_instance_id")).toString().toStdString(),
            });
        }
        QStringList out;
        for (const std::string& id : GrantBuilder::grantsIssuedByCli(summaries, kCliInstance))
            out << QString::fromStdString(id);
        return out;
    };
    ops.stop = [this](const logos::lcn::UninstallInstance& i) {
        if (!m_ctl) return;
        // `stop_module_request` requires `module` + optional `instance` ([P2-C1]); the record's
        // module, else the instance's name, as unloadModule() falls back.
        (void)m_ctl->rcCallValue(
            "stop_module",
            Value::map({Entry{Value::text("module"), Value::text((i.module.isEmpty() ? i.instance : i.module).toStdString())},
                        Entry{Value::text("instance"), Value::text(i.instance.toStdString())}}),
            std::nullopt, 30000);
    };
    ops.stateOf = [this](const logos::lcn::UninstallInstance& i, QString* err) -> std::optional<QString> {
        QString why;
        const auto records = logos::lcn::allModuleRecords(modulePagesOf(m_ctl.get(), 10000), i.module, &why);
        if (!records) {
            if (err) *err = QStringLiteral("the Runtime's module records could not be read: %1").arg(why);
            return std::nullopt;
        }
        const std::string want = i.instance.toStdString();
        for (const Value& item : *records) {
            const Value* inst = item.is(Kind::Map) ? item.find("instance") : nullptr;
            if (!inst || !inst->is(Kind::Text) || inst->text_view() != want) continue;
            const Value* state = item.find("state");
            if (!state || !state->is(Kind::Text)) {
                if (err) *err = QStringLiteral("the Runtime's record of %1 has no state").arg(i.instance);
                return std::nullopt;
            }
            return QString::fromUtf8(state->text_view().data(), static_cast<int>(state->text_view().size()));
        }
        return QString();  // gone
    };
    // [B1-B, D2, G1266] Strict LIFO: remove D2 `"ui"` group runtime admission BEFORE
    // `clear-module-install`, so a group-admitted view is unadmitted cleanly before its
    // `qt-host` install binding is cleared (no-op when `"ui"` is not configured or does not
    // admit `module`).
    ops.removeGroupMember = [this](const QString& module, QString* err) {
        if (!m_ctl || uiViews()->present) return true;
        std::string gErr;
        const auto groups = m_ctl->hostGroups(std::nullopt, &gErr, 10000);
        if (!groups) {
            // Older/pre-D2 daemon without `host-groups`: treat unknown command as no-op.
            if (gErr.find("unknown") != std::string::npos || gErr.find("unsupported") != std::string::npos) {
                return true;
            }
            if (err) *err = QString::fromStdString(gErr);
            return false;
        }
        const std::string mod = module.toStdString();
        for (const HostGroupInfo& g : groups->groups) {
            const bool admitted = std::any_of(
                g.runtime_admissions.begin(), g.runtime_admissions.end(),
                [&mod](const HostGroupAdmissionInfo& a) { return a.module == mod; });
            if (!admitted) continue;
            RemoveGroupMemberRequest req;
            req.group = g.name;
            req.module = mod;
            req.stop_removed = true;
            std::string rErr;
            if (!m_ctl->removeGroupMember(req, &rErr, 15000)) {
                if (err) *err = QString::fromStdString(rErr);
                return false;
            }
        }
        return true;
    };
    ops.clearModuleInstall = [this](const QString& module, const QString& instance, QString* err) {
        if (!m_ctl) return true;
        std::string e;
        const std::string mod = module.toStdString();
        const std::string inst = instance.toStdString();
        const auto res = m_ctl->clearModuleInstall(
            mod,
            inst.empty() ? std::nullopt : std::optional<std::string_view>(inst),
            &e);
        if (res.has_value()) return true;
        // Stage-2 daemons built before D1 do not implement clear-module-install; B1-A fails closed!
        if (uiViews()->present && e.find("unknown") != std::string::npos) return true;
        if (err) *err = QString::fromStdString(e);
        return false;
    };
    ops.revokeAutoGrants = [this](const QString& instance, const QString& package, QString* err) {
        if (!m_ctl) return true;
        std::string e;
        const std::string inst = instance.toStdString();
        const std::string pkg = package.toStdString();
        if (m_ctl->revokeAutoGrants(inst.empty() ? std::nullopt : std::optional<std::string_view>(inst),
                                    pkg.empty() ? std::nullopt : std::optional<std::string_view>(pkg), &e))
            return true;
        if (err) *err = QString::fromStdString(e);
        return false;
    };
    ops.clearPin = [this](const QString& module, QString* err) {
        if (!m_ctl) return true;
        const CtlReply rep = m_ctl->clearPackagePin(module.toStdString());
        if (rep.ok) return true;
        if (err) *err = ctlReason(rep);
        return false;
    };
    ops.retire = [this](const QString& instance, QString* err) {
        const QString here = runtimeInstanceId();
        // Read again on each try.
        const auto revision = executionNumber(executionSummary(m_ctl.get(), here, instance, err), "revision");
        return revision && retireInstance(*m_ctl, here, instance, *revision, err);
    };
    ops.revokeGrant = [this](const QString& grantId, QString* err) {
        // revokeGrant()'s call: `logosctl grant revoke` through lcn_call (G728).
        if (!m_cli) return false;
        const LcnCallResult r = m_cli->run(cliGrantRevokeCommand(grantId), 20000);
        if (!r.ok() && err) *err = r.failureText();
        return r.ok();
    };
    ops.removePackage = [this](const QString& package, const QString& version, QString* err) {
        // `logosctl package remove`'s command, through lcn_call's Package Manager route (S14);
        // basecamp_shell only reads.
        const LcnCallResult rm = m_cli ? m_cli->run(cliPackageCommand(QStringLiteral("remove"), package, version), 60000)
                                       : LcnCallResult{};
        if (rm.ok()) return true;
        if (err) *err = rm.failureText();
        return false;
    };
    ops.wait = [](int ms) { QThread::msleep(static_cast<unsigned long>(ms)); };
    return ops;
}

// ── The shell's store step (Fable's (b); StoreOrder.h) ─────────────────────

namespace {

// The contracts of this package's shell and intents_module that an app's backend may be granted.
struct BuiltInContracts {
    std::optional<ContractRoot> consent;
    std::optional<ContractRoot> intents;
    std::vector<ContractRoot> intentsMethods;
};

// From the files that the package has beside `qt_view.config`'s declaration, never typed by hand.
BuiltInContracts builtInContracts(const QString& qtViewDeclPath) {
    BuiltInContracts out;
    if (qtViewDeclPath.isEmpty()) return out;
    const QDir contractsDir = QFileInfo(qtViewDeclPath).dir();
    if (QFile f(contractsDir.filePath(QStringLiteral("consent_prompt.root"))); f.open(QIODevice::ReadOnly)) {
        const QByteArray raw = QByteArray::fromHex(f.readAll().trimmed());
        if (raw.size() == 32) std::copy(raw.begin(), raw.end(), out.consent.emplace().begin());
    }
    const QDir prefixDir(contractsDir.filePath(QStringLiteral("../../..")));
    const QDir libCoreDir(prefixDir.filePath(QStringLiteral("lib/logos-core")));
    QFile description(libCoreDir.filePath(QStringLiteral("logos_intents_module.lcnbd")));
    QFile root(libCoreDir.filePath(QStringLiteral("logos_intents_module.root")));
    if (!description.open(QIODevice::ReadOnly) || !root.open(QIODevice::ReadOnly)) return out;
    const QByteArray bytes = description.readAll();
    if (const auto desc = readIntentsDescription(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                          static_cast<std::size_t>(bytes.size())),
            QString::fromLatin1(root.readAll()), nullptr)) {
        out.intents = desc->contractRoot;
        for (const char* m : kShellRequesterMethods) {
            if (const auto it = desc->methods.find(m); it != desc->methods.end()) out.intentsMethods.push_back(it->second);
        }
        std::sort(out.intentsMethods.begin(), out.intentsMethods.end());
    }
    return out;
}

// lcn_call's command that lets `target` use a built-in, known by its first name: `shell`, to ask the person for
// confirmation, or `intents`, to send requests to other apps. Nullopt when the package's files do not say how.
std::optional<Value> appGrantCommand(std::string_view kind, const QString& target, const BuiltInContracts& contracts,
                                     const logos::builtin::InstanceNames& names) {
    const bool shell = kind == "shell";
    const std::optional<ContractRoot>& contract = shell ? contracts.consent : contracts.intents;
    if (!contract || (!shell && contracts.intentsMethods.empty())) return std::nullopt;
    return cliGrantIssueCommand(target, *contract,
                                {QStringLiteral("discover"), QStringLiteral("establish-route"),
                                 QStringLiteral("renew-route"), QStringLiteral("call")},
                                {QString::fromStdString(names.present(kind))},
                                shell ? std::vector<ContractRoot>{} : contracts.intentsMethods);
}

}  // namespace

void LcnCoreRuntime::settleBuiltInsOffThread(QObject* context,
                                             std::function<void(const std::vector<GrantNews>& news)> done) const {
    const auto known = names();
    const auto& all = known->all();
    if (std::all_of(all.begin(), all.end(), [](const auto& n) { return n.former.empty(); })) return;
    auto news = std::make_shared<std::vector<GrantNews>>();
    logos::lcn::runOffThread(
        context,
        [this, news](QString*) {
            const BuiltInContracts contracts = builtInContracts(qtViewConfigDeclPath());
            const QString cliName = QLatin1String(kCliInstance);
            SettleOps ops;
            ops.rows = [this](QString* err) -> std::optional<std::vector<SettleRow>> {
                const auto records = readModuleRows(/*formerToo=*/true);
                if (!records) {
                    setErr(err, QStringLiteral("the Runtime's list of modules could not be read"));
                    return std::nullopt;
                }
                std::vector<SettleRow> rows;
                for (const ModuleRecordInfo& r : *records)
                    if (!r.remote && !r.instance.isEmpty())
                        rows.push_back({r.instance.toStdString(), r.module.toStdString(), r.providerId.toStdString()});
                return rows;
            };
            ops.grants = [this, cliName](QString* err) -> std::optional<std::vector<AppGrant>> {
                QString why;
                const QVariantList listed = listGrants({}, &why);
                if (!why.isEmpty()) {
                    setErr(err, why);
                    return std::nullopt;
                }
                std::vector<AppGrant> grants;
                const QString here = runtimeInstanceId();
                for (const QVariant& g : listed)
                    if (auto grant = appGrantOf(g.toMap(), cliName, here)) grants.push_back(std::move(*grant));
                return grants;
            };
            ops.issue = [this, &contracts](const std::string& kind, const std::string& target, QString* err) {
                const std::optional<Value> command =
                    appGrantCommand(kind, QString::fromStdString(target), contracts, *names());
                if (!command) {
                    setErr(err, QStringLiteral("its roots are unavailable"));
                    return false;
                }
                const LcnCallResult r = m_cli->run(*command, 20000);
                if (!r.ok()) setErr(err, r.failureText());
                return r.ok();
            };
            const UninstallOps uninstall = uninstallOps();
            ops.revoke = [&uninstall](const std::string& id, QString* err) {
                return uninstall.revokeGrant(QString::fromStdString(id), err);
            };
            ops.retire = [&uninstall](const SettleRow& row, QString* err) {
                UninstallOps only;
                only.stop = uninstall.stop;
                only.stateOf = uninstall.stateOf;
                only.retire = uninstall.retire;
                only.wait = uninstall.wait;
                return logos::lcn::runUninstall({{QString::fromStdString(row.instance), QString::fromStdString(row.module)}},
                                                {}, {}, only, err);
            };
            ops.log = [](const QString& line) { qInfo().noquote() << "LcnCoreRuntime:" << line; };
            *news = settleBuiltIns(*names(), {{"shell", contracts.consent}, {"intents", contracts.intents}}, ops);
            return true;
        },
        [this, news, done = std::move(done)](bool, const QString&) {
            refreshCacheInternal();
            if (done) done(*news);
        });
}

// lcn_call's `package` command has no `source` (logosd 72533e2): an install from a given storage
// object cannot go through it, and resolving the name in the catalog instead would install another
// package than the one asked about.
const QString kNoSourceYet = QStringLiteral(
    "installing from a given source is not supported yet; only the catalog's packages install");

BindingKind LcnCoreRuntime::storageBindingKind(const QString& binding) const {
    if (binding == QLatin1String("local")) return BindingKind::LocalStore;  // package_manager.storage's one binding
    return BindingKind::Unknown;
}

std::optional<PackageInspection> LcnCoreRuntime::inspectPackage(const QString& package, const QString& version,
                                                                 const std::optional<PackageSource>& source,
                                                                 QString* errorOut, int timeoutMs) const {
    if (source) {
        setErr(errorOut, kNoSourceYet);
        return std::nullopt;
    }
    if (!m_cli) {
        setErr(errorOut, QStringLiteral("lcn_call is not available"));
        return std::nullopt;
    }
    const LcnCallResult r = m_cli->run(cliPackageCommand(QStringLiteral("inspect"), package, version), timeoutMs);
    if (!r.ok()) {
        setErr(errorOut, r.failureText());
        return std::nullopt;
    }
    return inspectionFromJson(r.result().toObject(), errorOut);
}

std::optional<PackageInspection> LcnCoreRuntime::inspectInstalled(const QString& package, const QString& version, const QString& view,
                                                                   QString* errorOut) const {
    QString why;
    const QVariantList records = listInstalledPackages(&why);
    if (!why.isEmpty()) {
        setErr(errorOut, why);
        return std::nullopt;
    }
    auto seen = installedInspection(records, package, version, errorOut);
    if (!seen) return std::nullopt;
    seen->modules.views = {view};
    for (const QVariant& v : records) {
        const QVariantMap record = v.toMap();
        const QVariantMap identity = record.value(QStringLiteral("identity")).toMap();
        if (identity.value(QStringLiteral("package")).toString() != package || identity.value(QStringLiteral("version")).toString() != version) continue;
        for (const QVariant& m : record.value(QStringLiteral("modules")).toList())
            if (const QString module = m.toMap().value(QStringLiteral("module")).toString(); !module.isEmpty() && module != view)
                seen->modules.programs << module;
    }
    return seen;
}

KeptOffer LcnCoreRuntime::keptFor(const QString& package, const QString& version, const PackageInspection& seen) const {
    KeptOffer unknown;
    unknown.isUnknown = true;
    std::string err;
    // Asked now: logosd can have been exchanged since the last time.
    const auto info = m_ctl ? m_ctl->daemonInfo(&err, 5000) : std::nullopt;
    if (!info) {
        qWarning().noquote() << "LcnCoreRuntime: what" << package << "stored before is not known:" << QString::fromStdString(err);
        return unknown;
    }
    if (!info->kept_states) return {};
    const CtlReply rep = m_ctl->roundTrip(keptStatesCommand(package, version, seen.signerPublicKey), 10000);
    const auto states = rep.ok ? keptStatesFrom(rep.result_cbor) : std::nullopt;
    if (!states) {
        qWarning().noquote() << "LcnCoreRuntime: what" << package << "stored before is not known:"
                             << (rep.ok ? QStringLiteral("the answer cannot be read") : ctlReason(rep));
        return unknown;
    }
    const KeptOffer out = offerOf(*states, seen.modules);
    qInfo().noquote() << "LcnCoreRuntime:" << package << "has" << states->size() << "kept states,"
                      << out.choices.size() << "on offer; its programs:" << seen.modules.programs.join(QLatin1Char(' '));
    return out;
}

// Where an installed module runs, as its pin says it; empty: the pin does not.
static std::string pinPlacement(const QString& module, const std::vector<VerifiedViewModule>& views, bool b1Mode) {
    if (!b1Mode && views.empty()) return {};
#if defined(Q_OS_WIN)
    // [G998, G1127, O11, P6-C8] Windows has no OS sandbox placement yet: both backends
    // (`"plain"` host) and Form B views (`"qt-host"` in group `"ui"`) pin `"process"`.
    (void)module;
    return "process";
#elif defined(Q_OS_MAC) || defined(LOGOS_LINUX_FORM_B)
    // [B1-B, LFB-C1] Form B shared host group `"ui"` (macOS & Linux Form B):
    //   Q5 views run in `"process"` placement inside `lcn-qt-host --group ui`,
    //   while backend modules stay in `"sandbox"` placement!
    const bool isView = std::any_of(views.begin(), views.end(),
                                    [&module](const VerifiedViewModule& vm) { return vm.moduleName == module.toStdString(); });
    return isView ? "process" : "sandbox";
#else
    (void)module;
    return "sandbox";
#endif
}

StoreOps LcnCoreRuntime::storeOps() const {
    StoreOps ops;
    const LcnCallClient* cli = m_cli.get();
    const DaemonCtlClient* ctl = m_ctl.get();

    // The Package Manager's writes go through lcn_call (S14); basecamp_shell's target only reads.
    ops.installedVersions = [cli](const QString& package, QString* err) -> std::optional<QStringList> {
        if (!cli) {
            setErr(err, QStringLiteral("lcn_call is not available"));
            return std::nullopt;
        }
        const LcnCallResult r = cli->run(cliPackageCommand(QStringLiteral("list"), package), 60000);
        if (!r.ok()) {
            setErr(err, r.failureText());
            return std::nullopt;
        }
        QStringList out;
        for (const QJsonValue& v : r.result().toObject().value(QStringLiteral("packages")).toArray()) {
            const QJsonObject id = v.toObject().value(QStringLiteral("identity")).toObject();
            if (id.value(QStringLiteral("package")).toString() == package)
                out << id.value(QStringLiteral("version")).toString();
        }
        return out;
    };
    ops.installedRecord = [cli](const QString& package, const QString& version,
                                QString* err) -> std::optional<QJsonObject> {
        if (!cli) {
            setErr(err, QStringLiteral("lcn_call is not available"));
            return std::nullopt;
        }
        const LcnCallResult r = cli->run(cliPackageCommand(QStringLiteral("list"), package), 60000);
        if (!r.ok()) {
            setErr(err, r.failureText());
            return std::nullopt;
        }
        for (const QJsonValue& v : r.result().toObject().value(QStringLiteral("packages")).toArray()) {
            const QJsonObject rec = v.toObject();
            const QJsonObject id = rec.value(QStringLiteral("identity")).toObject();
            if (id.value(QStringLiteral("package")).toString() == package
                && id.value(QStringLiteral("version")).toString() == version)
                return rec;
        }
        return QJsonObject{};
    };
    ops.install = [cli](const QString& package, const QString& version, const std::optional<PackageSource>& source,
                        QString* err) -> std::optional<QJsonObject> {
        if (source) {
            setErr(err, kNoSourceYet);
            return std::nullopt;
        }
        if (!cli) {
            setErr(err, QStringLiteral("lcn_call is not available"));
            return std::nullopt;
        }
        const LcnCallResult r = cli->run(cliPackageCommand(QStringLiteral("install"), package, version), 600000);
        if (!r.ok()) {
            setErr(err, r.failureText());
            return std::nullopt;
        }
        const QJsonObject rec = r.result().toObject().value(QStringLiteral("installed")).toObject();
        if (rec.isEmpty()) {
            setErr(err, QStringLiteral("the Package Manager gave no installed record"));
            return std::nullopt;
        }
        return rec;
    };
    ops.remove = [cli](const QString& package, const QString& version, QString* err) {
        if (!cli) {
            setErr(err, QStringLiteral("lcn_call is not available"));
            return false;
        }
        const LcnCallResult r = cli->run(cliPackageCommand(QStringLiteral("remove"), package, version), 60000);
        if (!r.ok()) {
            setErr(err, r.failureText());
            return false;
        }
        return true;
    };
    // [G1267, B1-C6, B1A-R1, B1A-R9] Pre-write trust verification of Q5 view & backend modules
    // BEFORE any protected write (`set-package-pin`, `create_module`, `configure-module-install`).
    auto verifiedViews = std::make_shared<std::vector<VerifiedViewModule>>();
    auto verifiedBackends = std::make_shared<std::vector<VerifiedBackendModule>>();
    auto contracts = std::make_shared<BuiltInContracts>();

    const bool enforceB1Verifier = !uiViews()->present || !qtViewConfigDeclPath().isEmpty();
    if (enforceB1Verifier) {
        ops.verifyViewPackage = [this, verifiedViews, verifiedBackends, contracts](
                                    const QString& package, const QString& version,
                                    const QByteArray& expectedRoot, QString* err) -> bool {
            verifiedViews->clear();
            verifiedBackends->clear();
            *contracts = {};

            const QString pmDir = pmStateDir();
            const QString declPath = qtViewConfigDeclPath();
            if (pmDir.isEmpty()) {
                setErr(err, QStringLiteral("Package Manager state directory is not configured"));
                return false;
            }
            if (declPath.isEmpty() || !QFileInfo::exists(declPath)) {
                setErr(err, QStringLiteral("qt_view.config declaration is missing from installation"));
                return false;
            }
            ViewPackageVerifyOptions vopts;
            std::string rootErr;
            if (!ViewPackageVerifier::loadQtViewConfigRootsFromDeclCbor(
                    declPath.toStdString(), vopts.qtViewConfigSchemaRoot, vopts.qtViewConfigSubtreeRoot, &rootErr)) {
                setErr(err, QStringLiteral("failed to load qt_view.config roots: %1")
                                .arg(QString::fromStdString(rootErr)));
                return false;
            }
            *contracts = builtInContracts(declPath);
            vopts.consentPromptRoot = contracts->consent;
            vopts.intentsModuleRoot = contracts->intents;

            const std::span<const std::uint8_t> rootSpan(
                reinterpret_cast<const std::uint8_t*>(expectedRoot.constData()),
                static_cast<std::size_t>(expectedRoot.size()));
            const ViewPackageVerificationResult res = ViewPackageVerifier::verifyInstalledPackage(
                pmDir.toStdString(), package.toStdString(), version.toStdString(), rootSpan, vopts);
            if (!res.ok) {
                setErr(err, QString::fromStdString(res.error));
                return false;
            }
            *verifiedViews = res.viewModules;
            *verifiedBackends = res.backendModules;
            return true;
        };
    }

    ops.module = [verifiedViews](const QJsonObject& record, QString* err) -> std::optional<QString> {
        auto mod = moduleToCreate(
            record,
            [](const QString& path, QString* e) -> std::optional<QString> {
                const auto meta = BasecampAppMeta::parseFile(path, e);
                if (!meta) return std::nullopt;
                return meta->backendModule;
            },
            err);
        if (mod) return mod;
        if (!verifiedViews->empty()) {
            return QString::fromStdString(verifiedViews->front().moduleName);
        }
        return std::nullopt;
    };
    if (!uiViews()->present) {
        // [B1A-R9] Under B1-A (`dc.ui_views` omitted), pin & create ALL modules declared by the
        // package: backend module(s) FIRST, then verified Q5 view module(s).
        ops.modules = [verifiedBackends, verifiedViews](const QJsonObject& record,
                                                        QString* err) -> std::optional<QStringList> {
            QStringList out;
            auto appendUnique = [&out](const QString& m) {
                if (!m.isEmpty() && !out.contains(m)) out << m;
            };
            for (const auto& bm : *verifiedBackends) {
                appendUnique(QString::fromStdString(bm.moduleName));
            }
            for (const auto& vm : *verifiedViews) {
                appendUnique(QString::fromStdString(vm.moduleName));
            }
            if (out.isEmpty()) {
                for (const QJsonValue& mv : record.value(QStringLiteral("modules")).toArray()) {
                    const QString mn = mv.toObject().value(QStringLiteral("module")).toString();
                    appendUnique(mn);
                }
            }
            if (out.isEmpty()) {
                setErr(err, QStringLiteral("the package declares no module"));
                return std::nullopt;
            }
            return out;
        };
    }
    ops.setPin = [ctl, verifiedViews, b1Mode = !uiViews()->present, whyNot = m_whyNotSetUp](
                     const QString& module, const QString& package, const QString& version,
                     const QByteArray& root, QString* err) {
        if (!ctl) {
            setErr(err, QStringLiteral("logosctl.sock is not available"));
            return false;
        }
        const std::span<const std::uint8_t> rootSpan(reinterpret_cast<const std::uint8_t*>(root.constData()),
                                                     static_cast<std::size_t>(root.size()));
        const std::string placement = pinPlacement(module, *verifiedViews, b1Mode);
        const CtlReply rep = ctl->setPackagePin(module.toStdString(), package.toStdString(),
                                                version.toStdString(), rootSpan, std::string_view(placement));
        if (!rep.ok) {
            setErr(err, whyNot ? whyNot(module, ctlReason(rep)) : ctlReason(rep));
            return false;
        }
        return true;
    };
    ops.clearPin = [ctl](const QString& module, QString* err) {
        if (!ctl) {
            setErr(err, QStringLiteral("logosctl.sock is not available"));
            return false;
        }
        const CtlReply rep = ctl->clearPackagePin(module.toStdString());
        if (!rep.ok) {
            setErr(err, ctlReason(rep));
            return false;
        }
        return true;
    };
    // Its own list_modules calls, not listModuleRecords(), which gives an older list when it cannot read one.
    // Narrowed to the module, every page (Fable's F4); a list that
    // cannot be read whole is "cannot tell", which refuses. The pin still follows in its own call:
    // the guard that closes that gap is logosd's (basecamp-fixes' set-package-pin proposal).
    ops.hasInstance = [ctl](const QString& module, QString* err) -> std::optional<bool> {
        QString why;
        const auto records = logos::lcn::allModuleRecords(modulePagesOf(ctl, 10000), module, &why);
        if (!records) {
            setErr(err, QStringLiteral("the Runtime's module records could not be read: %1").arg(why));
            return std::nullopt;
        }
        const std::string want = module.toStdString();
        for (const Value& item : *records) {
            const Value* m = item.is(Kind::Map) ? item.find("module") : nullptr;
            if (m && m->is(Kind::Text) && m->text_view() == want) return true;
        }
        return false;
    };
    ops.instancesOf = [this, ctl](const QString& module, QString* err) -> std::optional<std::vector<LeftInstance>> {
        std::string why;
        const auto info = ctl ? ctl->daemonInfo(&why, 5000) : std::nullopt;
        if (!info) setErr(err, QString::fromStdString(why));
        const auto records = info ? logos::lcn::allModuleRecords(modulePagesOf(ctl, 10000), module, err) : std::nullopt;
        if (!records) return std::nullopt;
        std::vector<LeftInstance> out;
        for (const Value& item : *records) {
            const auto read = logos::qt::CborVariantCodec::fromCbor(item);
            const QVariantMap record = read ? read->toMap() : QVariantMap();
            if (record.value(QStringLiteral("module")).toString() != module) continue;
            const QString instance = record.value(QStringLiteral("instance")).toString();
            const QVariantMap says = executionSummary(ctl, runtimeInstanceId(), instance, err);
            if (says.isEmpty()) return std::nullopt;
            const QVariantMap package = says.value(QStringLiteral("selection")).toMap().value(QStringLiteral("package")).toMap();
            const auto is = [](const QVariantMap& in, const char* name, const char* word) { return in.value(QLatin1String(name)).toString() == QLatin1String(word); };
            out.push_back({.instance = instance,
                           .package = package.value(QStringLiteral("package")).toString(),
                           .version = package.value(QStringLiteral("version")).toString(),
                           // A logosd that gives back what an app stored may have put it in here, and does not say yet whether it has.
                           .isUntouched = !info->kept_states && is(says.value(QStringLiteral("execution")).toMap(), "intent", "uninitialized")
                               && is(says, "state", "unloaded") && is(says, "realization", "absent"),
                           .revision = executionNumber(says, "revision").value_or(0)});
        }
        return out;
    };
    ops.retireAt = [this, ctl](const QString& instance, std::uint64_t revision, QString* err) {
        const QString here = runtimeInstanceId();
        if (ctl && !here.isEmpty()) return retireInstance(*ctl, here, instance, revision, err);
        setErr(err, kNoAnswerYet);
        return false;
    };
    ops.create = [ctl](const QString& module, const QString& requestKey,
                       QString* err) -> std::optional<QString> {
        if (!ctl) {
            setErr(err, QStringLiteral("logosctl.sock is not available"));
            return std::nullopt;
        }
        // The logosctl instance checks the pin's approved root (and explicit `placement` set on
        // `set-package-pin`, `[D1-C1(b)]`) against the verified handoff; a create replayed with its
        // key returns its instance.
        const CtlReply rep = ctl->rcCallValue(
            "create_module",
            Value::map({
                Entry{Value::text("module"), Value::text(module.toStdString())},
                Entry{Value::text("request_key"), Value::text(requestKey.toStdString())},
            }),
            std::nullopt, 120000);
        if (!rep.ok) {
            setErr(err, ctlReason(rep));
            return std::nullopt;
        }
        const auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        const Value* inst = dec && dec->is(Kind::Map) ? dec->find("instance") : nullptr;
        if (!inst || !inst->is(Kind::Text)) {
            setErr(err, QStringLiteral("create_module's answer names no instance"));
            return std::nullopt;
        }
        return QString::fromStdString(std::string(inst->text_view()));
    };
    // logosd compares all but the state with the pin that was set before, the placement too.
    ops.take = [ctl, verifiedViews, b1Mode = !uiViews()->present](const InstallPlan& plan) {
        TakeAnswer failed{.is = TakeAnswer::Is::Failed, .why = QStringLiteral("logosctl.sock is not available")};
        if (!ctl || !plan.take) return failed;
        TakeRequest request{plan.take->instance, plan.take->module, plan.package, plan.version, {}, plan.approved.valueRoot};
        request.placement = QString::fromStdString(pinPlacement(plan.take->module, *verifiedViews, b1Mode));
        // The Package Manager's handoff alone may take as long as a start may, 120 s, and the grants and the view come after it.
        const CtlReply rep = ctl->roundTrip(takeCommand(request), 180000);
        if (rep.ok) {
            const TakeAnswer answer = takeAnswerFrom(rep.result_cbor);
            if (answer.isOwed) qInfo().noquote() << "LcnCoreRuntime: what" << plan.package << "stored is in place at its next start";
            if (answer.is == TakeAnswer::Is::Unfinished)
                qWarning().noquote() << "LcnCoreRuntime: what" << plan.package << "stored is in" << answer.instance << "- not finished:" << answer.why;
            return answer;
        }
        qWarning().noquote() << "LcnCoreRuntime: upgrade-instance for" << plan.package << "from" << plan.take->instance << "-" << ctlReason(rep);
        // No answer from logosd, or none that can be read, tells nothing of the move.
        if (!rep.is_rc_error && !rep.is_refused) return TakeAnswer{};
        failed.notNow = rep.is_rc_error && rep.rc_code == 8;
        failed.why = ctlReason(rep);
        return failed;
    };
    // [G1268, B1-C1, B1-C6, B1A-R1, P6-C8] Ordered D1 `configure-module-install`:
    //   - Linux Form A: view modules -> `qt-view-host`, `resource_folder`, `surface` -> `basecamp_shell`, `display`.
    //   - macOS Form B: view modules -> `qt-host`, `resource_folder`, `host-ambient` (NO `host_channels`).
    //   - Windows Form B (`G1127, G998, O11, P6-C8`):
    //       * view modules -> `qt-host`, `resource_folder`, `host-ambient` (NO `host_channels`, NO `display`);
    //       * backend modules -> explicit `"plain"` host program (`logos-module-host.exe`) + `host-ambient`!
    ops.configureInstall = [ctl, verifiedViews](const QString& module, const QString& instance, QString* err) {
        if (!ctl) {
            setErr(err, QStringLiteral("logosctl.sock is not available"));
            return false;
        }
        const std::string modStr = module.toStdString();
        const auto it = std::find_if(verifiedViews->begin(), verifiedViews->end(),
                                     [&modStr](const VerifiedViewModule& vm) { return vm.moduleName == modStr; });
        if (it == verifiedViews->end()) {
#ifdef Q_OS_WIN
            // [G1127, O11, P6-C8] Windows unsandboxed backend: explicit `"plain"` host assignment + `host-ambient`.
            ConfigureModuleInstallRequest breq;
            breq.module = modStr;
            if (!instance.isEmpty()) breq.instance = instance.toStdString();
            breq.host_program = "plain";
            breq.permissions.push_back(CtlPermissionSetting{"logos-core-nim.host-ambient", {0xA0u}});
            std::string bErr;
            if (!ctl->configureModuleInstall(breq, &bErr)) {
                setErr(err, QString::fromStdString(bErr));
                return false;
            }
#endif
            return true;
        }
        ConfigureModuleInstallRequest req;
        req.module = it->moduleName;
        if (!instance.isEmpty()) req.instance = instance.toStdString();
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(LOGOS_LINUX_FORM_B)
        // [B1-B, WS6-4, LFB-C1, G1266, G1268] Form B shared host group `"ui"` (macOS, Windows & Linux Form B):
        //   host_program = "qt-host" -> resource_folder -> logos-core-nim.host-ambient (NO host_channels).
        //   `ops.admitViews` lets the view into group `"ui"` once all of this is written [G1476].
        req.host_program = "qt-host";
        req.resource = CtlResourceBinding{it->resourceSubdir, "resource_folder"};
        req.permissions.push_back(CtlPermissionSetting{"logos-core-nim.host-ambient", {0xA0u}});
#else
        req.host_program = "qt-view-host";
        req.resource = CtlResourceBinding{it->resourceSubdir, "resource_folder"};
        CtlHostChannelSpec ch;
        ch.name = "surface";
        ch.target_module = "basecamp_shell";
        // [B1-C1] target_instance intentionally omitted so Runtime routes by module "basecamp_shell"!
        ch.require_display = true;
        req.host_channels.push_back(std::move(ch));
        req.permissions.push_back(CtlPermissionSetting{"logos-core-nim.display", {0xA0u}});
#endif
        std::string cfgErr;
        if (!ctl->configureModuleInstall(req, &cfgErr)) {
            setErr(err, QString::fromStdString(cfgErr));
            return false;
        }
        return true;
    };
    ops.takeBack = uninstallOps();
    if (!uiViews()->present) {
        // [B1A-R9, Option A2, GPA-C1..C4] Issue per-install CA grants:
        //   1. `<app>_view -> <app>_backend` via `logosctl.sock` `grant-provider-access`
        //      (`discover`, `establish-route`, `renew-route`, `call`, `subscribe-event`,
        //      `describe_provider: true`; recorded in `package-auto-grants.cbor` for clean uninstall).
        //   2. `<app>_backend -> consent_prompt` (`providers: ["shell"]`, NO commitment retention)
        //      and `<app>_backend -> intents_module` (`invoke_intent`, `get_intent_result`,
        //      `cancel_intent`) via `lcn_call` `grant issue` (revoked by `UninstallOrder`'s
        //      `grantsIssuedByCli`).
        ops.issueGrants = [ctl, cli, names = *names(), verifiedViews, verifiedBackends, contracts](
                              const QJsonObject&, const QMap<QString, QString>& createdInstances,
                              QString* err) -> bool {
            if (!ctl) {
                setErr(err, QStringLiteral("logosctl.sock is not available"));
                return false;
            }
            for (const VerifiedViewModule& vm : *verifiedViews) {
                const QString viewMod = QString::fromStdString(vm.moduleName);
                const QString viewInst = createdInstances.value(viewMod);
                if (viewInst.isEmpty()) continue;
                for (const VerifiedBackendModule& bm : *verifiedBackends) {
                    const QString backMod = QString::fromStdString(bm.moduleName);
                    const QString backInst = createdInstances.value(backMod);
                    if (backInst.isEmpty()) continue;

                    GrantProviderAccessRequest greq;
                    greq.consumer = viewInst.toStdString();
                    greq.provider = backInst.toStdString();
                    greq.actions = {"discover", "establish-route", "renew-route", "call", "subscribe-event"};
                    greq.describe_provider = true;
                    std::string gErr;
                    if (!ctl->grantProviderAccess(greq, &gErr)) {
                        setErr(err, QStringLiteral("grant-provider-access (%1 -> %2) failed: %3")
                                        .arg(viewInst, backInst, QString::fromStdString(gErr)));
                        return false;
                    }
                }
            }
            for (const VerifiedBackendModule& bm : *verifiedBackends) {
                const QString backMod = QString::fromStdString(bm.moduleName);
                const QString backInst = createdInstances.value(backMod);
                if (backInst.isEmpty()) continue;
                for (const auto& [wanted, kind, what] : {std::tuple(bm.requiresConsentPrompt, "shell", "consent_prompt"),
                                                         std::tuple(bm.requiresIntentsModule, "intents", "intents_module")}) {
                    if (!wanted) continue;
                    const std::optional<Value> command = appGrantCommand(kind, backInst, *contracts, names);
                    if (!cli || !command) {
                        setErr(err, QStringLiteral("cannot grant %1 to %2: its roots are unavailable")
                                        .arg(QLatin1String(what), backInst));
                        return false;
                    }
                    const LcnCallResult r = cli->run(*command, 20000);
                    if (!r.ok()) {
                        setErr(err, QStringLiteral("%1 grant for %2 failed: %3")
                                        .arg(QLatin1String(what), backInst, r.failureText()));
                        return false;
                    }
                }
            }
            return true;
        };
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(LOGOS_LINUX_FORM_B)
        ops.admitViews = [ctl, verifiedViews](const InstallPlan& plan, const QMap<QString, QString>& createdInstances,
                                              QString* err) -> bool {
            if (!ctl) {
                setErr(err, QStringLiteral("logosctl.sock is not available"));
                return false;
            }
            for (const VerifiedViewModule& vm : *verifiedViews) {
                const QString view = QString::fromStdString(vm.moduleName);
                const auto req = windowAdmission(view, createdInstances.value(view), plan.signer, plan.approved.valueRoot);
                std::string why = "the approved package has no signer or no manifest root";
                if (!req || !ctl->admitGroupMember(*req, &why, 15000)) {
                    setErr(err, QStringLiteral("%1: %2").arg(view, QString::fromStdString(why)));
                    return false;
                }
            }
            return true;
        };
#endif
    }
    return ops;
}

InstallOutcome LcnCoreRuntime::runApprovedInstall(const InstallPlan& plan,
                                                  const std::function<void(InstallStep)>& progress) const {
    const InstallOutcome out = logos::lcn::runApprovedInstall(storeOps(), plan, progress);
    if (!out.viewsNotAdmitted.isEmpty())
        qWarning().noquote() << "LcnCoreRuntime:" << plan.package << "is installed, and its first opening lets it into the window:"
                             << out.viewsNotAdmitted;
    return out;
}

std::optional<AdmitGroupMemberRequest> windowAdmission(const QString& module, const QString& instance, const QByteArray& signer,
                                                       const QByteArray& manifestRoot) {
    AdmitGroupMemberRequest req;
    req.expected_manifest_root.emplace();
    if (signer.size() != qsizetype(req.signer.size()) || manifestRoot.size() != qsizetype(req.expected_manifest_root->size()))
        return std::nullopt;
    req.group = "ui";
    req.module = module.toStdString();
    if (!instance.isEmpty()) req.instance = instance.toStdString();
    std::copy(signer.cbegin(), signer.cend(), req.signer.begin());
    std::copy(manifestRoot.cbegin(), manifestRoot.cend(), req.expected_manifest_root->begin());
    return req;
}

}  // namespace logos::lcn
