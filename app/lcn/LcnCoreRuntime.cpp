#include "LcnCoreRuntime.h"

#include "ShortSocketDir.h"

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
#include <QStandardPaths>
#include <QThread>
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

}  // namespace

LcnCoreRuntime::LcnCoreRuntime(NodeConnectionConfig config)
    : m_config(std::move(config)),
      m_ctl(std::make_unique<DaemonCtlClient>()),
      m_bridge(std::make_shared<DaemonBridgeClient>()) {}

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
    //    - [P2-C1] CA `inspect` rule for `basecamp_bridge` & `basecamp_inspector`
    //    - [P2-C1] CA `revoke` rule for `basecamp_bridge` (`targets: "issued"`)
    //    - Optional `provider-access` rules for configured `extraModules`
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
    rules.push_back(Value::map({
        Entry{Value::text("grants"), Value::map({})},
        Entry{Value::text("kind"), Value::text("inspect")},
        Entry{Value::text("subject"),
              Value::map({Entry{Value::text("instances"),
                                Value::array(GrantBuilder::sortCanonicalSet({
                                    Value::text("basecamp_bridge"),
                                    Value::text("basecamp_inspector"),
                                }))}})},
    }));
    rules.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("revoke")},
        Entry{Value::text("subject"),
              Value::map({Entry{Value::text("instances"),
                                Value::array({Value::text("basecamp_bridge")})}})},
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

    // 5. ui_bridge section: basecamp_bridge + basecamp_inspector ([BC-C1], [BC-C2])
    std::vector<Entry> ubEntries;
    ubEntries.push_back(Entry{Value::text("allow_admin_ops"), Value::boolean(true)});
    ubEntries.push_back(Entry{Value::text("auto_start"), Value::boolean(true)});
    ubEntries.push_back(Entry{Value::text("inspector"), Value::boolean(true)});
    ubEntries.push_back(Entry{Value::text("inspector_socket_dir"), Value::text(runDir.toStdString())});
    ubEntries.push_back(Entry{Value::text("socket_dir"), Value::text(runDir.toStdString())});
    if (!cfg.bridgeLibPath.isEmpty()) {
        if (auto h = blake3File(cfg.bridgeLibPath)) {
            ubEntries.push_back(
                Entry{Value::text("artifact"), makeArtifactMap("basecamp_bridge", cfg.bridgeLibPath, *h)});
        }
    }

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
        }
    }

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
        if (em.allowBridgeAccess && em.primaryContractRoot.has_value()) {
            // Grant basecamp_bridge & basecamp_inspector discover ([I148] without providers)
            // + establish-route/renew-route/call/subscribe-event to this module instance.
            std::vector<Value> bridgeScopes;
            bridgeScopes.push_back(Value::map({
                Entry{Value::text("actions"), Value::array({Value::text("discover")})},
                Entry{Value::text("contract"), makeSchemaCommitment(*em.primaryContractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
            }));
            bridgeScopes.push_back(Value::map({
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
                      Value::array(GrantBuilder::sortCanonicalSet(std::move(bridgeScopes)))},
                Entry{Value::text("subject"),
                      Value::map({Entry{Value::text("instances"),
                                        Value::array(GrantBuilder::sortCanonicalSet({
                                            Value::text("basecamp_bridge"),
                                            Value::text("basecamp_inspector"),
                                        }))}})},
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
        pmEntries.push_back(Entry{Value::text("readers"),
                                  Value::array({Value::text("basecamp_bridge"),
                                                Value::text("basecamp_inspector")})});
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
    top.push_back(Entry{Value::text("ui_bridge"), Value::map(std::move(ubEntries))});

    return logos::sdk::cbor::encode(Value::map(std::move(top)));
}

void LcnCoreRuntime::start() {
    if (m_started) return;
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

    m_started = ok;
    if (ok) {
        refreshCacheInternal();
        if (isNonProduction()) {
            // BCP l.404, D27: a node with development trust says so in operator-facing diagnostics.
            qWarning().noquote() << "LcnCoreRuntime: NON-PRODUCTION deployment: the node at"
                                 << m_activeSessionDir
                                 << "has development trust on (D27); packages signed with development"
                                    " keys verify on it.";
        }
    } else if (!m_lastError.isEmpty()) {
        qWarning().noquote() << "LcnCoreRuntime:" << m_lastError;
    }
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
    const QString bridgeSock = QDir(runDir).filePath(QStringLiteral("basecamp.sock"));
    const QString inspSock = QDir(runDir).filePath(QStringLiteral("basecamp-inspector.sock"));

    if (!QFileInfo::exists(ctlSock)) {
        m_lastError = QStringLiteral("External logosd socket not found at %1").arg(ctlSock);
        return false;
    }

    m_ctl->setSocketPath(ctlSock.toStdString());
    std::string err;
    auto info = m_ctl->daemonInfo(&err, 3000);
    if (!info) {
        m_lastError = QStringLiteral("Failed to reach external logosd at %1: %2")
                          .arg(ctlSock, QString::fromStdString(err));
        return false;
    }

    m_activeSessionDir = sessDir;
    m_runDir = runDir;
    m_ctlSocketPath = ctlSock;
    m_bridgeSocketPath = bridgeSock;
    m_inspectorSocketPath = QFileInfo::exists(inspSock) ? inspSock : bridgeSock;
    m_runtimeInstanceId = QString::fromStdString(info->runtime_instance_id);
    m_cachedDaemonInfo = info;
    m_stopOnExit = false;

    m_bridge->setSocketPaths(m_bridgeSocketPath.toStdString(), m_inspectorSocketPath.toStdString());
    if (QFileInfo::exists(bridgeSock)) {
        std::string berr;
        if (!m_bridge->connectAppChannel(&berr, 3000)) {
            qWarning().noquote() << "LcnCoreRuntime: bridge channel connect deferred:"
                                 << QString::fromStdString(berr);
        }
    }
    return true;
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
    resolved.bridgeLibPath = resolveCompanionLib(resolved.bridgeLibPath, QStringLiteral("basecamp_bridge"));
    resolved.pmLibPath = resolveCompanionLib(resolved.pmLibPath, QStringLiteral("logos_package_manager"));
    resolved.localStoreLibPath = resolveCompanionLib(resolved.localStoreLibPath, QStringLiteral("lcn_local_store"));
    resolved.httpsFetchLibPath = resolveCompanionLib(resolved.httpsFetchLibPath, QStringLiteral("https_fetch_module"));
    resolved.intentsLibPath = resolveCompanionLib(resolved.intentsLibPath, QStringLiteral("intents_module"));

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

    m_activeSessionDir = daemonSessionDir;
    m_runDir = QDir(daemonSessionDir).filePath(QStringLiteral("run"));
    m_ctlSocketPath = QDir(m_runDir).filePath(QStringLiteral("logosctl.sock"));
    m_bridgeSocketPath = QDir(m_runDir).filePath(QStringLiteral("basecamp.sock"));
    m_inspectorSocketPath = QDir(m_runDir).filePath(QStringLiteral("basecamp-inspector.sock"));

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
    m_bridge->setSocketPaths(m_bridgeSocketPath.toStdString(), m_inspectorSocketPath.toStdString());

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
    std::string lastBridgeErr;
    while (timer.elapsed() < timeoutMs) {
        if (m_managedDaemon && m_managedDaemon->state() == QProcess::NotRunning) {
            m_lastError = QStringLiteral("logosd exited prematurely (exit code %1)")
                              .arg(m_managedDaemon->exitCode());
            return false;
        }
        std::string err;
        auto info = m_ctl->daemonInfo(&err, 500);
        if (info) {
            m_cachedDaemonInfo = info;
            m_runtimeInstanceId = QString::fromStdString(info->runtime_instance_id);
            if (!QFileInfo::exists(m_bridgeSocketPath)) {
                lastBridgeErr = "waiting for " + m_bridgeSocketPath.toStdString();
                QThread::msleep(30);
                continue;
            }
            std::string berr;
            if (m_bridge->connectAppChannel(&berr, 1000)) {
                return true;
            }
            lastBridgeErr = berr;
        } else {
            lastCtlErr = err;
        }
        QThread::msleep(30);
    }
    if (!m_cachedDaemonInfo.has_value()) {
        m_lastError = QStringLiteral("Timed out waiting for logosd ctl socket %1: %2")
                          .arg(m_ctlSocketPath, QString::fromStdString(lastCtlErr));
        return false;
    }
    if (!lastBridgeErr.empty()) {
        qWarning().noquote() << "LcnCoreRuntime: ctl ready, bridge connect note:"
                             << QString::fromStdString(lastBridgeErr);
    }
    return true;
}

void LcnCoreRuntime::stop() {
    if (m_bridge) m_bridge->disconnect();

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
}

bool LcnCoreRuntime::isConnected() const {
    return m_started && m_ctl && !m_ctl->socketPath().empty() && m_ctl->ping(1000);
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
    m[QStringLiteral("sessionDir")] = m_activeSessionDir;
    m[QStringLiteral("runDir")] = m_runDir;
    m[QStringLiteral("ctlSocket")] = m_ctlSocketPath;
    m[QStringLiteral("bridgeSocket")] = m_bridgeSocketPath;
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
    // The development-trust selection is the operator's, made at launch; a switch from the UI
    // keeps it and cannot turn it on.
    const bool devTrust = m_config.allowDevTrust;
    m_config = newConfig;
    m_config.allowDevTrust = devTrust;
    m_cachedDaemonInfo.reset();
    m_cachedModules.clear();
    start();
    if (!m_started) {
        if (errorOut) *errorOut = m_lastError;
        return false;
    }
    return true;
}

void LcnCoreRuntime::refreshCacheInternal() const {
    if (!m_ctl || m_ctl->socketPath().empty()) return;
    const CtlReply rep = m_ctl->rcCallValue("list_modules", Value::map({}), std::nullopt, 5000);
    if (!rep.ok) return;
    auto dec = logos::sdk::cbor::decode(rep.result_cbor);
    if (!dec || !dec->is(Kind::Map)) return;
    const Value* mods = dec->find("modules");
    if (!mods || !mods->is(Kind::Array)) return;

    std::vector<ModuleRecordInfo> rows;
    for (const Value& item : mods->items()) {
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
        r.remote = !r.runtimeId.isEmpty() && !m_runtimeInstanceId.isEmpty() &&
                   r.runtimeId != m_runtimeInstanceId;
        rows.push_back(std::move(r));
    }
    m_cachedModules = std::move(rows);
}

std::vector<ModuleRecordInfo> LcnCoreRuntime::listModuleRecords() const {
    refreshCacheInternal();
    return m_cachedModules;
}

std::optional<DaemonInfo> LcnCoreRuntime::daemonInfo() const {
    if (!m_ctl || m_ctl->socketPath().empty()) return m_cachedDaemonInfo;
    auto info = m_ctl->daemonInfo(nullptr, 2000);
    if (info) m_cachedDaemonInfo = info;
    return m_cachedDaemonInfo;
}

QStringList LcnCoreRuntime::knownModules() const {
    refreshCacheInternal();
    QStringList out;
    for (const auto& m : m_cachedModules) {
        const QString key = m.instance.isEmpty() ? m.module : m.instance;
        if (!key.isEmpty() && !out.contains(key)) out.append(key);
    }
    return out;
}

QStringList LcnCoreRuntime::loadedModules() const {
    refreshCacheInternal();
    QStringList out;
    for (const auto& m : m_cachedModules) {
        if (!m.running) continue;
        const QString key = m.instance.isEmpty() ? m.module : m.instance;
        if (!key.isEmpty() && !out.contains(key)) out.append(key);
    }
    return out;
}

QString LcnCoreRuntime::resolveModuleNameFor(const QString& instanceOrModule) const {
    for (const auto& m : m_cachedModules) {
        if (m.instance == instanceOrModule || m.module == instanceOrModule) {
            if (!m.module.isEmpty()) return m.module;
        }
    }
    return instanceOrModule;
}

std::optional<std::uint64_t> LcnCoreRuntime::queryExecutionRevision(const QString& instance) const {
    if (!m_ctl || m_runtimeInstanceId.isEmpty() || instance.isEmpty()) return std::nullopt;
    const Value target = Value::map({
        Entry{Value::text("module_instance_id"), Value::text(instance.toStdString())},
        Entry{Value::text("runtime_instance_id"), Value::text(m_runtimeInstanceId.toStdString())},
    });
    const CtlReply rep = m_ctl->rcCallValue(
        "get_execution_summary",
        Value::map({Entry{Value::text("target"), target}}),
        std::nullopt,
        5000);
    if (!rep.ok) return std::nullopt;
    auto dec = logos::sdk::cbor::decode(rep.result_cbor);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    const Value* exec = dec->find("execution");
    if (!exec || !exec->is(Kind::Map)) return std::nullopt;
    const Value* rev = exec->find("revision");
    if (!rev || !rev->is(Kind::Uint)) return std::nullopt;
    return rev->arg();
}

bool LcnCoreRuntime::loadModule(const QString& name, LoadPolicy /*policy*/) {
    if (!m_ctl || m_ctl->socketPath().empty()) return false;
    // Check if already running (idempotent per ICoreRuntime contract).
    refreshCacheInternal();
    QString modName = name;
    QString instId = name;
    for (const auto& m : m_cachedModules) {
        if (m.instance == name || m.module == name) {
            if (m.running) return true;
            if (!m.module.isEmpty()) modName = m.module;
            if (!m.instance.isEmpty()) instId = m.instance;
            break;
        }
    }
    // `start_module_request` requires `module` + optional `instance` ([P2-C1]).
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("module"), Value::text(modName.toStdString())});
    if (!instId.isEmpty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(instId.toStdString())});
    }
    const CtlReply rep = m_ctl->rcCallValue(
        "start_module",
        Value::map(std::move(entries)),
        std::nullopt,
        30000);
    refreshCacheInternal();
    return rep.ok;
}

bool LcnCoreRuntime::unloadModule(const QString& name, bool /*withDependents*/) {
    if (!m_ctl || m_ctl->socketPath().empty()) return false;
    refreshCacheInternal();
    QString modName = name;
    QString instId = name;
    for (const auto& m : m_cachedModules) {
        if (m.instance == name || m.module == name) {
            if (!m.module.isEmpty()) modName = m.module;
            if (!m.instance.isEmpty()) instId = m.instance;
            break;
        }
    }
    // `stop_module_request` requires `module` + optional `instance` ([P2-C1]).
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("module"), Value::text(modName.toStdString())});
    if (!instId.isEmpty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(instId.toStdString())});
    }
    const CtlReply rep = m_ctl->rcCallValue(
        "stop_module",
        Value::map(std::move(entries)),
        std::nullopt,
        30000);
    refreshCacheInternal();
    return rep.ok;
}

QString LcnCoreRuntime::registerModuleFile(const QString& /*path*/) {
    // Under logos-core-nim, modules are installed via logos_package_manager + set-package-pin
    // rather than raw path registration.
    return {};
}

QString LcnCoreRuntime::modulesInfoJson() const {
    refreshCacheInternal();
    QJsonArray arr;
    for (const auto& m : m_cachedModules) {
        QJsonObject obj;
        obj[QStringLiteral("name")] = m.instance.isEmpty() ? m.module : m.instance;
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
    if (!m_ctl || m_ctl->socketPath().empty()) return out;
    auto stats = m_ctl->hostStats(nullptr, 2000);
    if (!stats) return out;
    for (const auto& h : stats->hosts) {
        QVariantMap row;
        const QString name =
            !h.instance.empty() ? QString::fromStdString(h.instance) : QString::fromStdString(h.module);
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

bool LcnCoreRuntime::recoverModule(const QString& instance, QString* errorOut) {
    if (!m_ctl) return false;
    refreshCacheInternal();
    const QString modName = resolveModuleNameFor(instance);
    const std::uint64_t execRev = queryExecutionRevision(instance).value_or(0);
    // `recover_module_request` requires `module`, `instance`, and `expected_execution_revision` ([P2-C1]).
    const CtlReply rep = m_ctl->rcCallValue(
        "recover_module",
        Value::map({
            Entry{Value::text("expected_execution_revision"), Value::uint(execRev)},
            Entry{Value::text("instance"), Value::text(instance.toStdString())},
            Entry{Value::text("module"), Value::text(modName.toStdString())},
        }),
        std::nullopt,
        30000);
    if (!rep.ok && errorOut) *errorOut = QString::fromStdString(rep.error_message);
    refreshCacheInternal();
    return rep.ok;
}

QVariantMap LcnCoreRuntime::getPermissionSettings(const QString& instance, QString* errorOut) const {
    if (!m_ctl || m_runtimeInstanceId.isEmpty()) return {};
    // `get_permission_settings_request` uses `target: { runtime_instance_id, module_instance_id }` ([P2-C1]).
    const Value req = GrantBuilder::buildGetPermissionSettingsRequest(
        ModuleInstanceAddress{m_runtimeInstanceId.toStdString(), instance.toStdString()});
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
    if (!m_ctl || m_runtimeInstanceId.isEmpty()) return false;
    // `update_permission_settings_request` uses `target: { runtime_instance_id, module_instance_id }` ([P2-C1]).
    const Value req = GrantBuilder::buildUpdatePermissionSettingsRequest(
        ModuleInstanceAddress{m_runtimeInstanceId.toStdString(), instance.toStdString()},
        expectedRevision, permissions);
    const CtlReply rep = m_ctl->rcCallValue("update_permission_settings", req, std::nullopt, 15000);
    if (!rep.ok && errorOut) *errorOut = QString::fromStdString(rep.error_message);
    return rep.ok;
}

QVariantList LcnCoreRuntime::listGrants(const QString& targetInstance, QString* errorOut) const {
    if (!m_bridge || m_runtimeInstanceId.isEmpty()) return {};
    ModuleInstanceAddress consumer{m_runtimeInstanceId.toStdString(), "basecamp_bridge"};
    std::optional<ModuleInstanceAddress> target;
    if (!targetInstance.isEmpty()) {
        target = ModuleInstanceAddress{m_runtimeInstanceId.toStdString(), targetInstance.toStdString()};
    }
    const Value req = GrantBuilder::buildListGrantsRequest(consumer, target, std::nullopt);
    const BridgeAdminResult res = m_bridge->adminOpValue("capability_authority", "list_grants", req);
    if (!res.ok) {
        if (errorOut) *errorOut = QString::fromStdString(res.message);
        return {};
    }
    const QVariantMap decoded = decodeCborMapToVariant(res.payload_cbor);
    return decoded.value(QStringLiteral("grants")).toList();
}

QString LcnCoreRuntime::issueGrant(const Value& grantReq, QString* errorOut) {
    if (!m_bridge) return {};
    const BridgeAdminResult res =
        m_bridge->adminOpValue("capability_authority", "issue_grant", grantReq);
    if (!res.ok) {
        if (errorOut) *errorOut = QString::fromStdString(res.message);
        return {};
    }
    const QVariantMap decoded = decodeCborMapToVariant(res.payload_cbor);
    const QVariantMap grant = decoded.value(QStringLiteral("grant")).toMap();
    return grant.value(QStringLiteral("grant_id")).toString();
}

bool LcnCoreRuntime::revokeGrant(const QString& grantId, const QString& reason, QString* errorOut) {
    if (!m_bridge || m_runtimeInstanceId.isEmpty()) return false;
    ModuleInstanceAddress consumer{m_runtimeInstanceId.toStdString(), "basecamp_bridge"};
    const Value req = GrantBuilder::buildRevokeGrantRequest(
        consumer, grantId.toStdString(),
        reason.isEmpty() ? std::string("revoked-by-basecamp") : reason.toStdString());
    const BridgeAdminResult res =
        m_bridge->adminOpValue("capability_authority", "revoke_grant", req);
    if (!res.ok && errorOut) *errorOut = QString::fromStdString(res.message);
    return res.ok;
}

QVariantMap LcnCoreRuntime::describeProvider(const QString& moduleOrInstance,
                                             QString* errorOut) const {
    if (!m_bridge) return {};
    refreshCacheInternal();
    QString provId;
    QString rtId = m_runtimeInstanceId;
    for (const auto& m : m_cachedModules) {
        if (m.instance == moduleOrInstance || m.module == moduleOrInstance) {
            provId = m.providerId;
            if (!m.runtimeId.isEmpty()) rtId = m.runtimeId;
            break;
        }
    }
    if (provId.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No running provider for %1").arg(moduleOrInstance);
        return {};
    }
    std::vector<Entry> addrEntries;
    addrEntries.push_back(Entry{Value::text("provider"), Value::text(provId.toStdString())});
    if (!rtId.isEmpty()) {
        addrEntries.push_back(Entry{Value::text("runtime_instance_id"), Value::text(rtId.toStdString())});
    }
    const Value req = Value::map({Entry{Value::text("provider"), Value::map(std::move(addrEntries))}});
    const BridgeAdminResult res = m_bridge->adminOpValue("runtime_control", "describe_provider", req);
    if (!res.ok) {
        if (errorOut) *errorOut = QString::fromStdString(res.message);
        return {};
    }
    QVariantMap out = decodeCborMapToVariant(res.payload_cbor);
    // `describe_provider_response.surface` is a CBOR-encoded bstr; decode it for QML/C++ callers.
    const QVariant rawSurface = out.value(QStringLiteral("surface"));
    if (rawSurface.typeId() == QMetaType::QByteArray) {
        const QByteArray bytes = rawSurface.toByteArray();
        const QVariantMap decodedSurface = decodeCborMapToVariant(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                          static_cast<std::size_t>(bytes.size())));
        if (!decodedSurface.isEmpty()) {
            out.insert(QStringLiteral("surface"), decodedSurface);
        }
    }
    return out;
}

QVariantMap LcnCoreRuntime::invokeInspectorMethod(const QString& moduleOrInstance,
                                                  const QString& methodName,
                                                  const QVariantMap& paramsMap,
                                                  QString* errorOut) const {
    if (!m_bridge) {
        if (errorOut) *errorOut = QStringLiteral("Bridge not connected");
        return {};
    }
    const QVariantMap desc = describeProvider(moduleOrInstance, errorOut);
    if (desc.isEmpty()) return {};
    const QVariantMap surface = desc.value(QStringLiteral("surface")).toMap();

    // Mode T2-Remote fail-closed policy guard ([G327] _sensitive, [G758] remote="never"):
    // Inspect the provider's described surface metadata for the target method before sending.
    if (isRemoteReadOnly()) {
        const QVariantList methods = surface.value(QStringLiteral("methods")).toList();
        for (const QVariant& mv : methods) {
            const QVariantMap mm = mv.toMap();
            if (mm.value(QStringLiteral("name")).toString() == methodName) {
                const bool isSens = mm.value(QStringLiteral("sensitive")).toBool();
                const QString remPol = mm.value(QStringLiteral("remote")).toString();
                if (!canInvokeOperation(methodName, isSens, remPol, errorOut)) {
                    return {};
                }
                break;
            }
        }
    }
    QByteArray rootBytes = surface.value(QStringLiteral("primary"))
                               .toMap()
                               .value(QStringLiteral("commitment"))
                               .toMap()
                               .value(QStringLiteral("schema_root"))
                               .toByteArray();
    if (rootBytes.size() != 32) {
        rootBytes = surface.value(QStringLiteral("primary_contract"))
                        .toMap()
                        .value(QStringLiteral("schema_root"))
                        .toByteArray();
    }
    if (rootBytes.size() != 32) {
        if (errorOut) *errorOut = QStringLiteral("Provider schema_root unavailable");
        return {};
    }

    OpenSessionSpec spec;
    spec.app_id = "inspector";
    spec.target_module = moduleOrInstance.toStdString();
    for (const auto& m : m_cachedModules) {
        if (m.instance == moduleOrInstance || m.module == moduleOrInstance) {
            if (!m.module.isEmpty()) spec.target_module = m.module.toStdString();
            if (!m.instance.isEmpty()) {
                spec.target_instance = m.instance.toStdString();
            } else if (!m.providerId.isEmpty()) {
                spec.target_provider = m.providerId.toStdString();
            }
            break;
        }
    }
    std::memcpy(spec.expected_contract_root.data(), rootBytes.constData(), 32);

    std::string openErr;
    auto session = m_bridge->openInspectorSession(spec, &openErr, 10000);
    if (!session) {
        if (errorOut) *errorOut = QString::fromStdString(openErr);
        return {};
    }

    auto encRes = logos::qt::CborVariantCodec::encodeFromVariant(paramsMap);
    if (!encRes) {
        session->close();
        if (errorOut) *errorOut = QString::fromStdString(encRes.error());
        return {};
    }

    struct CallWaitState {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        logos::qt::CallResult callRes;
    };
    auto waitState = std::make_shared<CallWaitState>();
    session->submitCall(
        methodName.toStdString(),
        *encRes,
        [waitState](logos::qt::CallResult r) {
            {
                std::lock_guard<std::mutex> lock(waitState->mu);
                waitState->callRes = std::move(r);
                waitState->done = true;
            }
            waitState->cv.notify_all();
        },
        {},
        15000,
        /*sensitive=*/false);

    bool completed = false;
    logos::qt::CallResult callRes;
    {
        std::unique_lock<std::mutex> lock(waitState->mu);
        waitState->cv.wait_for(lock, std::chrono::seconds(16), [&]() { return waitState->done; });
        completed = waitState->done;
        if (completed) {
            callRes = std::move(waitState->callRes);
        }
    }
    session->close();

    if (!completed) {
        if (errorOut) *errorOut = QStringLiteral("Inspector call timed out");
        return {};
    }
    if (callRes.code != 0) {
        if (errorOut) *errorOut = QString::fromStdString(callRes.message);
        return {};
    }
    return decodeCborMapToVariant(callRes.payload_cbor);
}

QVariantList LcnCoreRuntime::listInstalledPackages(QString* errorOut) const {
    const QVariantMap res =
        invokeInspectorMethod(QStringLiteral("package_manager"),
                              QStringLiteral("list_installed_packages"),
                              {},
                              errorOut);
    return res.value(QStringLiteral("packages")).toList();
}

QVariantList LcnCoreRuntime::listAvailablePackages(QString* errorOut) const {
    const QVariantMap res =
        invokeInspectorMethod(QStringLiteral("package_manager"),
                              QStringLiteral("list_packages"),
                              {},
                              errorOut);
    return res.value(QStringLiteral("packages")).toList();
}

bool LcnCoreRuntime::uninstallModuleCleanup(const QString& instanceId,
                                            const QString& moduleName,
                                            const QString& packageName,
                                            const QString& packageVersion,
                                            QString* errorOut) {
    // 1. Collect active grants targeting this instance for explicit revocation ([O2/G728]).
    std::vector<std::string> grantIds;
    const QVariantList grants = listGrants(instanceId);
    for (const QVariant& g : grants) {
        const QVariantMap gm = g.toMap();
        if (gm.value(QStringLiteral("status")).toString() == QLatin1String("active")) {
            const QString gid = gm.value(QStringLiteral("grant_id")).toString();
            if (!gid.isEmpty()) grantIds.push_back(gid.toStdString());
        }
    }

    const auto steps = GrantBuilder::planUninstallTeardown(
        instanceId.toStdString(),
        moduleName.toStdString(),
        packageName.toStdString(),
        packageVersion.toStdString(),
        grantIds);

    bool allOk = true;
    for (const auto& step : steps) {
        switch (step.kind) {
        case UninstallTeardownStep::Kind::StopModule:
            (void)unloadModule(QString::fromStdString(step.target));
            break;
        case UninstallTeardownStep::Kind::RetireModule:
            if (m_ctl && !m_runtimeInstanceId.isEmpty()) {
                // `retire_module_request` requires `target: { runtime_instance_id, module_instance_id }`
                // and `expected_execution_revision` ([P2-C1]).
                const QString targetInst = QString::fromStdString(step.target);
                const std::uint64_t execRev = queryExecutionRevision(targetInst).value_or(0);
                (void)m_ctl->rcCallValue(
                    "retire_module",
                    Value::map({
                        Entry{Value::text("expected_execution_revision"), Value::uint(execRev)},
                        Entry{Value::text("target"),
                              Value::map({
                                  Entry{Value::text("module_instance_id"), Value::text(step.target)},
                                  Entry{Value::text("runtime_instance_id"),
                                        Value::text(m_runtimeInstanceId.toStdString())},
                              })},
                    }));
            }
            break;
        case UninstallTeardownStep::Kind::RevokeGrant:
            if (!revokeGrant(QString::fromStdString(step.extra),
                             QStringLiteral("uninstall-cleanup"),
                             errorOut)) {
                allOk = false;
            }
            break;
        case UninstallTeardownStep::Kind::RevokeAutoGrants:
            if (m_ctl) {
                std::string err;
                const std::optional<std::string_view> inst =
                    step.target.empty() ? std::nullopt : std::optional<std::string_view>(step.target);
                const std::optional<std::string_view> pkg =
                    step.extra.empty() ? std::nullopt : std::optional<std::string_view>(step.extra);
                if (!m_ctl->revokeAutoGrants(inst, pkg, &err)) {
                    if (errorOut && errorOut->isEmpty()) *errorOut = QString::fromStdString(err);
                    allOk = false;
                }
            }
            break;
        case UninstallTeardownStep::Kind::ClearPackagePin:
            if (m_ctl) {
                (void)m_ctl->clearPackagePin(step.target);
            }
            break;
        case UninstallTeardownStep::Kind::RemovePackage:
            if (!step.target.empty()) {
                QVariantMap identity{
                    {QStringLiteral("package"), QString::fromStdString(step.target)},
                    {QStringLiteral("version"), QString::fromStdString(step.extra)},
                };
                QString rmErr;
                (void)invokeInspectorMethod(QStringLiteral("package_manager"),
                                            QStringLiteral("remove_package"),
                                            {{QStringLiteral("identity"), identity}},
                                            &rmErr);
                if (!rmErr.isEmpty()) {
                    if (errorOut && errorOut->isEmpty()) *errorOut = rmErr;
                    allOk = false;
                }
            }
            break;
        }
    }
    refreshCacheInternal();
    return allOk;
}

}  // namespace logos::lcn
