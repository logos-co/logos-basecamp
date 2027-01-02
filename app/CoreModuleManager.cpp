#include "CoreModuleManager.h"

#include "InspectorArgs.h"
#include "lcn/GrantBuilder.h"
#include "lcn/UninstallOrder.h"
#include "utils/BuiltInApps.h"
#include "utils/InstalledIntegrity.h"
#include "utils/LogosBasecampPaths.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QVariantList>

#include <memory>
#include <utility>

namespace {

QJsonValue variantToJsonValue(const QVariant& value)
{
    if (!value.isValid()) return QJsonValue();

    switch (value.metaType().id()) {
    case QMetaType::QVariantMap: {
        QJsonObject object;
        const QVariantMap map = value.toMap();
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            object.insert(it.key(), variantToJsonValue(it.value()));
        }
        return object;
    }
    case QMetaType::QVariantList: {
        QJsonArray array;
        const QVariantList list = value.toList();
        for (const QVariant& item : list) {
            array.append(variantToJsonValue(item));
        }
        return array;
    }
    case QMetaType::QByteArray:
        return QStringLiteral("0x") + QString::fromLatin1(value.toByteArray().toHex());
    default:
        return QJsonValue::fromVariant(value);
    }
}

// `lcn_call describe`'s methods: {method, name, contract, request, response, marked}.
QJsonArray extractMethodsJson(const QVariantMap& desc)
{
    QJsonArray out;
    for (const QVariant& mv : desc.value(QStringLiteral("methods")).toList()) {
        const QVariantMap m = mv.toMap();
        const QString name = m.value(QStringLiteral("method"), m.value(QStringLiteral("name"))).toString();
        if (name.isEmpty()) continue;
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), name);
        if (m.contains(QStringLiteral("name")) && m.value(QStringLiteral("name")).toString() != name)
            obj.insert(QStringLiteral("qualifiedName"), m.value(QStringLiteral("name")).toString());
        obj.insert(QStringLiteral("returnType"), m.value(QStringLiteral("response"), QStringLiteral("any")).toString());
        // A marked method is not callable through lcn_call; the Inspector shows it as such.
        obj.insert(QStringLiteral("sensitive"), m.value(QStringLiteral("marked")).toBool());
        obj.insert(QStringLiteral("request"), m.value(QStringLiteral("request")).toString());
        obj.insert(QStringLiteral("parameters"), describeRequestParameters(m.value(QStringLiteral("request")).toString()));
        out.append(obj);
    }
    return out;
}

// `lcn_call describe`'s events: {event, contract, payload}.
QJsonArray extractEventsJson(const QVariantMap& desc)
{
    QJsonArray out;
    for (const QVariant& ev : desc.value(QStringLiteral("events")).toList()) {
        const QVariantMap e = ev.toMap();
        const QString name = e.value(QStringLiteral("event"), e.value(QStringLiteral("name"))).toString();
        if (name.isEmpty()) continue;
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), name);
        if (e.contains(QStringLiteral("payload")))
            obj.insert(QStringLiteral("payload"), variantToJsonValue(e.value(QStringLiteral("payload"))));
        out.append(obj);
    }
    return out;
}

}  // namespace

CoreModuleManager::CoreModuleManager(ICoreRuntime* core, QObject* parent)
    : QObject(parent)
    , m_core(core)
    , m_statsTimer(new QTimer(this))
{
    if (!m_core) {
        qFatal("CoreModuleManager requires an ICoreRuntime instance");
    }

    connect(m_statsTimer, &QTimer::timeout,
            this, &CoreModuleManager::updateModuleStats);
    m_statsTimer->start(2000);
}

CoreModuleManager::~CoreModuleManager()
{
    if (m_statsTimer) m_statsTimer->stop();
}

logos::lcn::LcnCoreRuntime* CoreModuleManager::lcnRuntime() const
{
    return dynamic_cast<logos::lcn::LcnCoreRuntime*>(m_core);
}

QStringList CoreModuleManager::knownModules() const
{
    const auto* lcn = lcnRuntime();
    return lcn ? lcn->knownModulesAsRead() : m_core->knownModules();
}

QStringList CoreModuleManager::loadedModules() const
{
    const auto* lcn = lcnRuntime();
    return lcn ? lcn->loadedModulesAsRead() : m_core->loadedModules();
}

bool CoreModuleManager::moduleRuns(const QString& module) const
{
    const auto* lcn = lcnRuntime();
    return lcn ? lcn->moduleRunsAsRead(module) : m_core->loadedModules().contains(module);
}

QString CoreModuleManager::modulesInfoJson() const
{
    const auto* lcn = lcnRuntime();
    return lcn ? lcn->modulesInfoAsRead() : m_core->modulesInfoJson();
}

bool CoreModuleManager::modulesUnknown() const
{
    auto* lcn = lcnRuntime();
    return lcn && (lcn->isWaiting() || !lcn->hasModules());
}

bool CoreModuleManager::loadModule(const QString& name)
{
    const auto policy = allowedBy(name, logos::integrity::preflight(*m_core, name, m_installedModulesRoot));
    return policy && m_core->loadModule(name, *policy);
}

void CoreModuleManager::loadModuleInBackground(const QString& name, std::function<void(bool)> done)
{
    if (const auto waiting = m_starting.value(name)) return waiting->append(std::move(done));
    const auto waiting = std::make_shared<Waiting>(Waiting{std::move(done)});
    m_starting.insert(name, waiting);
    const auto ended = [this, name, waiting](bool loaded) {
        if (m_starting.value(name) == waiting) m_starting.remove(name);
        tell(*waiting, loaded);
    };
    const auto start = [this, name, waiting, ended](const logos::integrity::Preflight& check) {
        if (waiting->isEmpty()) return;   // it was for the node that was left
        const auto policy = allowedBy(name, check);
        if (!policy) return ended(false);
        if (!lcnRuntime()) return ended(m_core->loadModule(name, *policy));   // a played one, which answers at once
        // Not `this`: the window may be gone before logosd answers. main() keeps the core until such a thread has ended.
        logos::lcn::runOffThread(
            this, [core = m_core, name, policy = *policy](QString*) { return core->loadModule(name, policy); },
            [ended](bool loaded, const QString&) { ended(loaded); });
    };
    if (m_installedModulesRoot.isEmpty()) return start({});
    logos::integrity::preflightInBackground(modulesInfoJson(), name, m_installedModulesRoot, this, start);
}

void CoreModuleManager::tell(Waiting& waiting, bool loaded)
{
    for (const auto& told : std::exchange(waiting, {}))
        if (told) told(loaded);
}

std::optional<LoadPolicy> CoreModuleManager::allowedBy(const QString& name, const logos::integrity::Preflight& check)
{
    {
        QMutexLocker lock(&m_refusalsMutex);
        if (check.refusal.isEmpty())
            m_refusals.remove(name);
        else
            m_refusals.insert(name, check);
    }
    if (!check.refusal.isEmpty()) {
        qWarning().noquote() << "Refusing to load" << name << "-" << check.refusal;
        return std::nullopt;
    }
    if (!check.withoutOptional.isEmpty()) {
        qWarning().noquote() << "Loading" << name << "without its optional dependencies -"
                             << check.withoutOptional;
        return LoadPolicy::RequiredDeps;
    }
    return LoadPolicy::RequiredAndOptional;
}

logos::integrity::Preflight CoreModuleManager::lastRefusal(const QString& name) const
{
    QMutexLocker lock(&m_refusalsMutex);
    return m_refusals.value(name);
}

void CoreModuleManager::setInstalledModulesRoot(const QString& dir)
{
    m_installedModulesRoot = dir;
}

QString CoreModuleManager::registerModuleFile(const QString& path)
{
    return m_core->registerModuleFile(path);
}

bool CoreModuleManager::unloadModule(const QString& name)
{
    return m_core->unloadModule(name, /*withDependents=*/false);
}

void CoreModuleManager::unloadModuleInBackground(const QString& name, std::function<void(const QString&)> done)
{
    auto* lcn = lcnRuntime();
    if (!lcn) return done(m_core->unloadModule(name) ? QString() : QStringLiteral("It could not be stopped."));
    logos::lcn::runOffThread(
        this,
        [lcn, stop = lcn->stopOf(name)](QString* why) {
            *why = stop();
            lcn->refreshModules();
            return why->isEmpty();
        },
        [done = std::move(done)](bool, const QString& why) { done(why); });
}

bool CoreModuleManager::unloadModuleWithDependents(const QString& name)
{
    return m_core->unloadModule(name, /*withDependents=*/true);
}

bool CoreModuleManager::recoverModule(const QString& name, QString* errorOut)
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        if (errorOut) *errorOut = QStringLiteral("Recovery requires a live logosd runtime");
        return false;
    }
    const bool ok = lcn->recoverModule(name, errorOut);
    if (ok) emit coreModulesChanged();
    return ok;
}

QVariantMap CoreModuleManager::moduleStats(const QString& name) const
{
    return m_moduleStats.value(name);
}

void CoreModuleManager::refresh(std::function<void()> then)
{
    // No copy of a built-in is looked for in logosd's list: it names no folder.
    if (lcnRuntime()) {
        if (then) m_afterRefresh.append(std::move(then));
        m_refreshAsked = true;
        readModules();
        return;
    }
    m_core->refreshModules();
    for (const auto& copy : logos::builtin::setAsideFromCore(*m_core, m_installedModulesRoot,
                                                             LogosBasecampPaths::setAsideDirectory()))
        emit builtInCopySetAside(copy.name, copy.from, copy.to, copy.loaded);
    emit coreModulesChanged();
    if (then) then();
}

void CoreModuleManager::readModules()
{
    if (m_reading) return;
    m_reading = true;
    m_refreshAsked = false;
    auto* lcn = lcnRuntime();
    auto stats = std::make_shared<QVariantList>();
    logos::lcn::runOffThread(
        this,
        [lcn, stats](QString*) {
            *stats = lcn->allStats();
            lcn->refreshModules();
            return true;
        },
        [this, stats, asked = std::exchange(m_afterRefresh, {})](bool, const QString&) {
            m_reading = false;
            takeStats(*stats);
            for (const auto& then : asked) then();
            if (m_refreshAsked) readModules();
        });
}

QString CoreModuleManager::getMethods(const QString& moduleName)
{
    auto* lcn = lcnRuntime();
    if (!lcn) return QStringLiteral("[]");
    QString err;
    const QVariantMap desc = lcn->describeProvider(moduleName, &err);
    if (desc.isEmpty()) return QStringLiteral("[]");
    return QString::fromUtf8(QJsonDocument(extractMethodsJson(desc)).toJson(QJsonDocument::Compact));
}

QString CoreModuleManager::getEvents(const QString& moduleName)
{
    auto* lcn = lcnRuntime();
    if (!lcn) return QStringLiteral("[]");
    QString err;
    const QVariantMap desc = lcn->describeProvider(moduleName, &err);
    if (desc.isEmpty()) return QStringLiteral("[]");
    return QString::fromUtf8(QJsonDocument(extractEventsJson(desc)).toJson(QJsonDocument::Compact));
}

QString CoreModuleManager::callMethod(const QString& moduleName,
                                      const QString& methodName,
                                      const QString& parametersJson,
                                      const QString& argsJson)
{
    auto errorJson = [](const QString& message) {
        return QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("error"), message}})
                                     .toJson(QJsonDocument::Compact));
    };

    auto* lcn = lcnRuntime();
    if (!lcn) {
        return errorJson(QStringLiteral("Module inspector requires a live logosd connection"));
    }

    const QJsonArray paramsDef = QJsonDocument::fromJson(parametersJson.toUtf8()).array();
    constexpr int kInspectorTimeoutMs = 30000;
    return inspectorCall(moduleName, parametersJson, argsJson, kInspectorTimeoutMs,
                         [&](const QVariantList& values) {
        QVariantMap paramsMap;
        for (int i = 0; i < values.size(); ++i) {
            QString paramName;
            if (i < paramsDef.size())
                paramName = paramsDef.at(i).toObject().value(QStringLiteral("name")).toString();
            if (paramName.isEmpty())
                paramName = QStringLiteral("arg%1").arg(i);
            paramsMap.insert(paramName, values.at(i));
        }

        QString err;
        const QVariantMap reply = lcn->invokeInspectorMethod(moduleName, methodName, paramsMap, &err);
        if (!err.isEmpty()) {
            return InspectorReply{QJsonValue(), "invoke_failed", err.toStdString()};
        }
        return InspectorReply{variantToJsonValue(reply), {}, {}};
    });
}

QVariantMap CoreModuleManager::modulePermissions(const QString& instance, QString* errorOut) const
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        return QVariantMap{
            {QStringLiteral("instance"), instance},
            {QStringLiteral("revision"), 0},
            {QStringLiteral("permissions"), QVariantList{}},
            {QStringLiteral("mock"), true},
        };
    }
    return lcn->getPermissionSettings(instance, errorOut);
}

bool CoreModuleManager::updateModulePermissions(const QString& instance,
                                                quint64 expectedRevision,
                                                const QVariantList& permissions,
                                                QString* errorOut)
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        if (errorOut) *errorOut = QStringLiteral("Cannot update permissions in mock mode");
        return false;
    }

    std::vector<logos::lcn::PermissionSpec> specs;
    specs.reserve(permissions.size());
    for (const QVariant& v : permissions) {
        const QVariantMap m = v.toMap();
        if (!m.value(QStringLiteral("enabled"), true).toBool())
            continue;
        const QString permName = m.value(QStringLiteral("permission")).toString();
        if (permName.isEmpty()) continue;
        logos::lcn::PermissionSpec spec;
        spec.permission = logos::lcn::GrantBuilder::canonicalPermissionName(permName.toStdString());
        const QByteArray rawConstraints = m.value(QStringLiteral("constraints")).toByteArray();
        if (!rawConstraints.isEmpty()) {
            spec.constraints.assign(
                reinterpret_cast<const std::uint8_t*>(rawConstraints.constData()),
                reinterpret_cast<const std::uint8_t*>(rawConstraints.constData()) + rawConstraints.size());
        } else {
            // Default empty deterministic CBOR map (0xa0).
            spec.constraints = {0xa0};
        }
        specs.push_back(std::move(spec));
    }

    const bool ok = lcn->updatePermissionSettings(instance, expectedRevision, specs, errorOut);
    if (ok) emit permissionsChanged();
    return ok;
}

QVariantList CoreModuleManager::moduleGrants(const QString& targetInstance, QString* errorOut) const
{
    auto* lcn = lcnRuntime();
    if (!lcn) return {};
    return lcn->listGrants(targetInstance, errorOut);
}

bool CoreModuleManager::revokeModuleGrant(const QString& grantId,
                                          const QString& reason,
                                          QString* errorOut)
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        if (errorOut) *errorOut = QStringLiteral("Cannot revoke grants in mock mode");
        return false;
    }
    const bool ok = lcn->revokeGrant(grantId, reason, errorOut);
    if (ok) emit permissionsChanged();
    return ok;
}

QVariantMap CoreModuleManager::nodeStatus() const
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        return QVariantMap{
            {QStringLiteral("mode"), QStringLiteral("mock")},
            {QStringLiteral("connected"), true},
            {QStringLiteral("remoteReadOnly"), false},
            {QStringLiteral("mock"), true},
        };
    }
    return lcn->nodeStatus();
}

QString CoreModuleManager::nodeMode() const
{
    auto* lcn = lcnRuntime();
    return lcn ? lcn->nodeModeName() : QStringLiteral("mock");
}

bool CoreModuleManager::isRemoteReadOnly() const
{
    auto* lcn = lcnRuntime();
    return lcn ? lcn->isRemoteReadOnly() : false;
}

QVariantMap CoreModuleManager::checkRemoteOperationPolicy(const QString& methodName,
                                                          bool isSensitive,
                                                          const QString& remotePolicy) const
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        return QVariantMap{
            {QStringLiteral("allowed"), true},
            {QStringLiteral("remoteReadOnly"), false},
            {QStringLiteral("reason"), QString()},
        };
    }
    QString reason;
    const bool allowed = lcn->canInvokeOperation(methodName, isSensitive, remotePolicy, &reason);
    return QVariantMap{
        {QStringLiteral("allowed"), allowed},
        {QStringLiteral("remoteReadOnly"), lcn->isRemoteReadOnly()},
        {QStringLiteral("reason"), reason},
    };
}

bool CoreModuleManager::switchNodeMode(const logos::lcn::NodeConnectionConfig& config,
                                       QString* errorOut)
{
    auto* lcn = lcnRuntime();
    if (!lcn) {
        if (errorOut) *errorOut = QStringLiteral("Cannot switch node mode in mock mode");
        return false;
    }
    const bool ok = lcn->switchNodeMode(config, errorOut);
    // Whatever the node that was left still says about a start is not this one's.
    for (const auto& waiting : std::exchange(m_starting, {})) tell(*waiting, false);
    emit nodeLeft();
    emit nodeStatusChanged();
    if (ok) {
        emit coreModulesChanged();
        emit permissionsChanged();
    }
    return ok;
}

void CoreModuleManager::updateModuleStats()
{
    if (lcnRuntime()) readModules();
    else takeStats(m_core->allStats());
}

void CoreModuleManager::takeStats(const QVariantList& allStats)
{
    for (const QVariant& entry : allStats) {
        const QVariantMap moduleObj = entry.toMap();
        const QString name = moduleObj.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;

        QVariantMap stats;
        double cpu = moduleObj.value(QStringLiteral("cpuPercent")).toDouble();
        if (cpu == 0) cpu = moduleObj.value(QStringLiteral("cpu")).toDouble();

        double memory = moduleObj.value(QStringLiteral("memoryMb")).toDouble();
        if (memory == 0) memory = moduleObj.value(QStringLiteral("memory")).toDouble();
        if (memory == 0) memory = moduleObj.value(QStringLiteral("memory_MB")).toDouble();

        stats[QStringLiteral("cpu")] = QString::number(cpu, 'f', 1);
        stats[QStringLiteral("memory")] = QString::number(memory, 'f', 1);
        if (moduleObj.contains(QStringLiteral("pid")))
            stats[QStringLiteral("pid")] = moduleObj.value(QStringLiteral("pid"));
        if (moduleObj.contains(QStringLiteral("placement")))
            stats[QStringLiteral("placement")] = moduleObj.value(QStringLiteral("placement"));
        m_moduleStats[name] = stats;
    }

    emit coreModulesChanged();
}
