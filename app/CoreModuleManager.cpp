#include "CoreModuleManager.h"

#include "InspectorArgs.h"
#include "lcn/GrantBuilder.h"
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

QString cddlTypeToInspectorType(const QString& raw)
{
    const QString t = raw.trimmed().toLower();
    if (t == QLatin1String("uint") || t == QLatin1String("uint64") || t == QLatin1String("u64")
        || t == QLatin1String("uint32") || t == QLatin1String("u32")) {
        return QStringLiteral("quint64");
    }
    if (t == QLatin1String("int") || t == QLatin1String("int64") || t == QLatin1String("i64")
        || t == QLatin1String("int32") || t == QLatin1String("i32")) {
        return QStringLiteral("qint64");
    }
    if (t == QLatin1String("float") || t == QLatin1String("float64") || t == QLatin1String("f64")
        || t == QLatin1String("double")) {
        return QStringLiteral("double");
    }
    if (t == QLatin1String("bool") || t == QLatin1String("boolean")) {
        return QStringLiteral("bool");
    }
    if (t == QLatin1String("bstr") || t == QLatin1String("bytes") || t == QLatin1String("bytearray")) {
        return QStringLiteral("QByteArray");
    }
    if (t == QLatin1String("array") || t == QLatin1String("list") || t.startsWith(QLatin1Char('['))) {
        return QStringLiteral("QVariantList");
    }
    if (t == QLatin1String("map") || t == QLatin1String("object") || t.startsWith(QLatin1Char('{'))) {
        return QStringLiteral("QVariantMap");
    }
    if (t == QLatin1String("any")) {
        return QStringLiteral("QVariant");
    }
    return QStringLiteral("QString");
}

QStringList collectSurfaceCddlDocs(const QVariantMap& desc)
{
    QStringList docs;
    const QVariantMap surface = desc.value(QStringLiteral("surface")).toMap();
    const QString primaryDoc = surface.value(QStringLiteral("primary")).toMap()
                                   .value(QStringLiteral("document")).toString();
    if (!primaryDoc.isEmpty()) docs.append(primaryDoc);
    for (const QVariant& iv : surface.value(QStringLiteral("interfaces")).toList()) {
        const QString d = iv.toMap().value(QStringLiteral("document")).toString();
        if (!d.isEmpty()) docs.append(d);
    }
    return docs;
}

QJsonArray extractMethodsJson(const QVariantMap& desc)
{
    QJsonArray out;
    const QVariantMap surface = desc.value(QStringLiteral("surface")).toMap();
    QVariantList methods = desc.value(QStringLiteral("methods")).toList();
    if (methods.isEmpty()) methods = surface.value(QStringLiteral("methods")).toList();
    for (const QVariant& mv : methods) {
        const QVariantMap m = mv.toMap();
        const QString name = m.value(QStringLiteral("name"), m.value(QStringLiteral("method"))).toString();
        if (name.isEmpty()) continue;

        QJsonObject obj;
        obj.insert(QStringLiteral("name"), name);
        const QString retType = m.value(QStringLiteral("return_type"),
                                        m.value(QStringLiteral("returns"), QStringLiteral("any")))
                                    .toString();
        obj.insert(QStringLiteral("returnType"), retType);
        if (m.contains(QStringLiteral("doc")))
            obj.insert(QStringLiteral("description"), m.value(QStringLiteral("doc")).toString());
        if (m.contains(QStringLiteral("sensitive")))
            obj.insert(QStringLiteral("sensitive"), m.value(QStringLiteral("sensitive")).toBool());

        QJsonArray paramsJson;
        const QVariantList params = m.value(QStringLiteral("params"),
                                            m.value(QStringLiteral("parameters"))).toList();
        for (const QVariant& pv : params) {
            const QVariantMap p = pv.toMap();
            QJsonObject po;
            po.insert(QStringLiteral("name"), p.value(QStringLiteral("name")).toString());
            const QString cborType = p.value(QStringLiteral("type"), QStringLiteral("tstr")).toString();
            po.insert(QStringLiteral("cborType"), cborType);
            po.insert(QStringLiteral("type"), cddlTypeToInspectorType(cborType));
            if (p.contains(QStringLiteral("optional")))
                po.insert(QStringLiteral("optional"), p.value(QStringLiteral("optional")).toBool());
            paramsJson.append(po);
        }
        obj.insert(QStringLiteral("parameters"), paramsJson);
        out.append(obj);
    }
    if (!out.isEmpty()) return out;

    // Parse raw CDDL contract documents from `describe_provider_response.surface`.
    QSet<QString> seen;
    static const QRegularExpression kReqRe(
        QStringLiteral(R"((?:^|\n)\s*([A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*)\.([A-Za-z0-9_]+)_request\s*=\s*\{([^}]*)\})"));
    static const QRegularExpression kFieldRe(
        QStringLiteral(R"(^\s*(\?\s*)?([A-Za-z0-9_]+)\s*:\s*([^,\n;]+))"));
    for (const QString& doc : collectSurfaceCddlDocs(desc)) {
        auto it = kReqRe.globalMatch(doc);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const QString methodName = m.captured(2);
            if (methodName.isEmpty() || seen.contains(methodName)) continue;
            seen.insert(methodName);

            QJsonObject obj;
            obj.insert(QStringLiteral("name"), methodName);
            obj.insert(QStringLiteral("returnType"), QStringLiteral("map"));
            QJsonArray paramsJson;
            const QString body = m.captured(3);
            for (const QString& rawLine : body.split(QLatin1Char('\n'))) {
                const QString line = rawLine.section(QLatin1Char(';'), 0, 0).trimmed();
                if (line.isEmpty()) continue;
                const QRegularExpressionMatch fm = kFieldRe.match(line);
                if (!fm.hasMatch()) continue;
                QJsonObject po;
                po.insert(QStringLiteral("name"), fm.captured(2));
                const QString rawType = fm.captured(3).trimmed().section(QLatin1Char(' '), 0, 0);
                po.insert(QStringLiteral("cborType"), rawType);
                po.insert(QStringLiteral("type"), cddlTypeToInspectorType(rawType));
                if (!fm.captured(1).trimmed().isEmpty())
                    po.insert(QStringLiteral("optional"), true);
                paramsJson.append(po);
            }
            obj.insert(QStringLiteral("parameters"), paramsJson);
            out.append(obj);
        }
    }
    return out;
}

QJsonArray extractEventsJson(const QVariantMap& desc)
{
    QJsonArray out;
    const QVariantMap surface = desc.value(QStringLiteral("surface")).toMap();
    QVariantList events = desc.value(QStringLiteral("events")).toList();
    if (events.isEmpty()) events = surface.value(QStringLiteral("events")).toList();
    for (const QVariant& ev : events) {
        if (ev.typeId() == QMetaType::QString) {
            out.append(QJsonObject{{QStringLiteral("name"), ev.toString()}});
            continue;
        }
        const QVariantMap e = ev.toMap();
        const QString name = e.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), name);
        if (e.contains(QStringLiteral("payload")))
            obj.insert(QStringLiteral("payload"), variantToJsonValue(e.value(QStringLiteral("payload"))));
        out.append(obj);
    }
    if (!out.isEmpty()) return out;

    QSet<QString> seen;
    static const QRegularExpression kEvRe(
        QStringLiteral(R"((?:^|\n)\s*([A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*)\.([A-Za-z0-9_]+_event)\s*=)"));
    for (const QString& doc : collectSurfaceCddlDocs(desc)) {
        auto it = kEvRe.globalMatch(doc);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const QString evName = m.captured(1) + QLatin1Char('.') + m.captured(2);
            if (seen.contains(evName)) continue;
            seen.insert(evName);
            out.append(QJsonObject{{QStringLiteral("name"), evName}});
        }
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
    return m_core->knownModules();
}

QStringList CoreModuleManager::loadedModules() const
{
    return m_core->loadedModules();
}

bool CoreModuleManager::loadModule(const QString& name)
{
    return loadPreflighted(name, logos::integrity::preflight(*m_core, name, m_installedModulesRoot));
}

void CoreModuleManager::loadModuleInBackground(const QString& name, std::function<void(bool)> done)
{
    if (m_installedModulesRoot.isEmpty()) {
        const bool loaded = loadModule(name);
        if (done) done(loaded);
        return;
    }
    logos::integrity::preflightInBackground(
        m_core->modulesInfoJson(), name, m_installedModulesRoot, this,
        [this, name, done](const logos::integrity::Preflight& check) {
            const bool loaded = loadPreflighted(name, check);
            if (done) done(loaded);
        });
}

bool CoreModuleManager::loadPreflighted(const QString& name,
                                        const logos::integrity::Preflight& check)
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
        return false;
    }
    if (!check.withoutOptional.isEmpty()) {
        qWarning().noquote() << "Loading" << name << "without its optional dependencies -"
                             << check.withoutOptional;
        return m_core->loadModule(name, LoadPolicy::RequiredDeps);
    }
    return m_core->loadModule(name, LoadPolicy::RequiredAndOptional);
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

void CoreModuleManager::refresh()
{
    m_core->refreshModules();
    for (const auto& copy : logos::builtin::setAsideFromCore(*m_core, m_installedModulesRoot,
                                                             LogosBasecampPaths::setAsideDirectory()))
        emit builtInCopySetAside(copy.name, copy.from, copy.to, copy.loaded);
    emit coreModulesChanged();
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
    emit nodeStatusChanged();
    if (ok) {
        emit coreModulesChanged();
        emit permissionsChanged();
    }
    return ok;
}

void CoreModuleManager::updateModuleStats()
{
    const QVariantList allStats = m_core->allStats();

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
