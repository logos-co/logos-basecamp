#include "BuiltInPairs.h"

#include "../interfaces/DefaultApps.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/qt/contract_desc.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <string>
#include <string_view>

namespace logos::lcn {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

namespace {
constexpr const char* kCliReader = "lcn_call";          // logosd's default readers ([G967 on])
constexpr const char* kShellReader = "basecamp_shell";

// G985: a general intent only one built-in app's backend asks (Fable's smaller point).
struct RestrictedIntent {
    const char* app;
    const char* intent;
};
constexpr RestrictedIntent kRestrictedIntents[] = {
    {"app_manager_ui", "basecamp.apps.launch"},
};

// A `schema-commitment` (as LcnCoreRuntime's managed config writes them).
Value schemaCommitment(const std::array<std::uint8_t, 32>& root) {
    return Value::map({
        Entry{Value::text("commitment_model"), Value::text("logos.commitment-model.2026-10")},
        Entry{Value::text("hash_profile"), Value::text("logos.hash-profile.2026-08.choice-index")},
        Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
        Entry{Value::text("schema_root"), Value::bytes(std::vector<std::uint8_t>(root.begin(), root.end()))},
    });
}
}  // namespace

std::optional<BuiltInAppSpec> builtInAppFromBundle(const QString& app, const QString& libPath,
                                                   const QString& lcnbdPath, QString* errorOut) {
    auto fail = [&](const QString& why) -> std::optional<BuiltInAppSpec> {
        if (errorOut) *errorOut = QStringLiteral("%1 gets no view pair: %2").arg(app, why);
        return std::nullopt;
    };
    BuiltInAppSpec spec;
    spec.app = app;
    spec.backend = logos::defaultapps::backendOf(app);
    spec.libPath = libPath;
    if (libPath.isEmpty()) return fail(QStringLiteral("the bundle has no library for %1").arg(spec.backend));
    const auto hash = logos::installer::hash::blake3_256_file(libPath.toStdString());
    if (!hash) return fail(QStringLiteral("%1 cannot be read").arg(libPath));
    spec.libHash.assign(hash->begin(), hash->end());
    QFile f(lcnbdPath);
    if (!f.open(QIODevice::ReadOnly)) return fail(QStringLiteral("%1 cannot be read").arg(lcnbdPath));
    const QByteArray raw = f.readAll();
    const std::vector<std::uint8_t> bytes(raw.begin(), raw.end());
    auto parsed = logos::qt::ContractDescription::parse_lcnbd(bytes);
    if (!parsed) return fail(QStringLiteral("%1 is not a contract description").arg(lcnbdPath));
    const auto& root = (*parsed)->primary_root;
    if (root.size() != spec.contractRoot.size()) return fail(QStringLiteral("%1 has no 32-byte root").arg(lcnbdPath));
    std::copy(root.begin(), root.end(), spec.contractRoot.begin());
    const QString declPath =
        QFileInfo(libPath).dir().filePath(spec.backend + QStringLiteral(".configuration-declaration.cbor"));
    if (QFileInfo::exists(declPath)) {
        QFile df(declPath);
        if (!df.open(QIODevice::ReadOnly)) return fail(QStringLiteral("%1 cannot be read").arg(declPath));
        const QByteArray rawDecl = df.readAll();
        spec.configDecl.assign(rawDecl.begin(), rawDecl.end());
    }
    return spec;
}

Value builtInBackendModule(const BuiltInAppSpec& spec, const QString& intentsInstance) {
    const std::string backend = spec.backend.toStdString();
    std::vector<Entry> entries;
    if (!spec.configDecl.empty())
        entries.push_back(Entry{Value::text("configuration"), Value::bytes(spec.configDecl)});
    entries.push_back(Entry{Value::text("implementation"),
                            Value::map({
                                Entry{Value::text("artifact"),
                                      Value::map({
                                          Entry{Value::text("hash"), Value::bytes(spec.libHash)},
                                          Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
                                          Entry{Value::text("id"), Value::text(backend)},
                                          Entry{Value::text("local_path"), Value::text(spec.libPath.toStdString())},
                                      })},
                                Entry{Value::text("placement"), Value::text("process")},
                                Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
                            })});
    entries.push_back(Entry{Value::text("instance"), Value::text(backend)});
    entries.push_back(Entry{Value::text("module"), Value::text(backend)});
    entries.push_back(Entry{Value::text("primary_contract"), schemaCommitment(spec.contractRoot)});
    if (!spec.configDecl.empty()) {
        const auto provisioned = logos::sdk::cbor::encode(
            Value::map({Entry{Value::text("intents"), Value::text(intentsInstance.toStdString())}}));
        entries.push_back(Entry{Value::text("provisioned_configuration"), Value::bytes(provisioned)});
    }
    return Value::map(std::move(entries));
}

QStringList markBuiltInsInProcess(const std::vector<BuiltInAppSpec>& specs, const QStringList& apps,
                                  QStringList inProcess) {
    for (const QString& app : apps) {
        const bool paired =
            std::any_of(specs.begin(), specs.end(), [&](const BuiltInAppSpec& s) { return s.app == app; });
        if (paired && !inProcess.contains(app)) inProcess << app;
    }
    return inProcess;
}

Value builtInAppsList(std::vector<BuiltInAppSpec> specs) {
    std::sort(specs.begin(), specs.end(),
              [](const BuiltInAppSpec& a, const BuiltInAppSpec& b) { return a.app < b.app; });
    std::vector<Value> out;
    out.reserve(specs.size());
    for (const BuiltInAppSpec& s : specs) {
        out.push_back(Value::map({
            Entry{Value::text("app"), Value::text(s.app.toStdString())},
            Entry{Value::text("backend"), Value::text(s.backend.toStdString())},
            Entry{Value::text("contract_root"),
                  Value::bytes(std::vector<std::uint8_t>(s.contractRoot.begin(), s.contractRoot.end()))},
        }));
    }
    return Value::array(std::move(out));
}

Value intentsConfiguration(const std::vector<BuiltInAppSpec>& specs) {
    // The confirmations are asked only by the backends of the apps that install (the default-app
    // slots that may raise them, DefaultApps.h), as the legacy declaration names them
    // (ShellIntents::moduleDeclaration); never every built-in backend (Fable's smaller point on
    // 70b4d0a).
    auto asksConfirmations = [](const QString& app) {
        const logos::defaultapps::DefaultApp* row = logos::defaultapps::appNamed(app);
        if (!row || row->app != app) return false;
        for (const QString& intent : row->mayAsk)
            if (intent.startsWith(QLatin1String("basecamp.confirm_"))) return true;
        return false;
    };
    std::vector<std::string> names;
    for (const BuiltInAppSpec& s : specs)
        if (asksConfirmations(s.app)) names.push_back(s.backend.toStdString());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::vector<Value> requesters;
    for (const std::string& n : names) requesters.push_back(Value::text(n));
    std::vector<Entry> out{
        Entry{Value::text("confirm_requesters"), Value::array(std::move(requesters))},
        Entry{Value::text("presenter"), Value::text(kShellReader)},
    };
    std::vector<Value> restricted;
    for (const RestrictedIntent& r : kRestrictedIntents) {
        for (const BuiltInAppSpec& s : specs) {
            if (s.app != QLatin1String(r.app)) continue;
            restricted.push_back(Value::map({
                Entry{Value::text("intent"), Value::text(r.intent)},
                Entry{Value::text("requesters"), Value::array({Value::text(s.backend.toStdString())})},
            }));
            break;
        }
    }
    if (!restricted.empty()) out.push_back(Entry{Value::text("restricted_intents"), Value::array(std::move(restricted))});
    return Value::map(std::move(out));
}

namespace {
// A canonical set: sorted by encoded bytes (GrantBuilder::canonicalLess's order).
std::vector<Value> canonicalSet(std::vector<Value> v) {
    std::sort(v.begin(), v.end(), [](const Value& a, const Value& b) {
        const auto ea = logos::sdk::cbor::encode(a);
        const auto eb = logos::sdk::cbor::encode(b);
        return std::lexicographical_compare(ea.begin(), ea.end(), eb.begin(), eb.end());
    });
    return v;
}

template <std::size_t N>
std::optional<std::vector<Value>> rootsOf(const std::map<std::string, std::array<std::uint8_t, 32>>& table,
                                          const std::array<const char*, N>& names, const char* what,
                                          QString* errorOut) {
    std::vector<Value> out;
    for (const char* n : names) {
        const auto it = table.find(n);
        if (it == table.end()) {
            if (errorOut) *errorOut = QStringLiteral("intents_module has no %1 %2").arg(QLatin1String(what), QLatin1String(n));
            return std::nullopt;
        }
        out.push_back(Value::bytes(std::vector<std::uint8_t>(it->second.begin(), it->second.end())));
    }
    return canonicalSet(std::move(out));
}
}  // namespace

std::optional<IntentsDescription> readIntentsDescription(std::span<const std::uint8_t> lcnbd,
                                                         const QString& rootHex, QString* errorOut) {
    using logos::sdk::cbor::Kind;
    auto fail = [&](const QString& why) -> std::optional<IntentsDescription> {
        if (errorOut) *errorOut = QStringLiteral("intents_module's description is refused: %1").arg(why);
        return std::nullopt;
    };
    auto isText = [](const Value* v, std::string_view s) { return v && v->is(Kind::Text) && v->text_view() == s; };
    auto root32 = [](const Value* v, std::array<std::uint8_t, 32>& out) {
        if (!v || !v->is(Kind::Bytes) || v->data().size() != out.size()) return false;
        std::copy(v->data().begin(), v->data().end(), out.begin());
        return true;
    };
    const QString hex = rootHex.trimmed();
    static const QRegularExpression kHex64(QStringLiteral("^[0-9a-fA-F]{64}$"));
    if (!kHex64.match(hex).hasMatch()) return fail(QStringLiteral("its root file holds no 32-byte root"));
    const QByteArray expected = QByteArray::fromHex(hex.toLatin1());

    auto decoded = logos::sdk::cbor::decode(lcnbd);
    if (!decoded) return fail(QStringLiteral("not CBOR"));
    const Value& top = *decoded;
    if (!top.is(Kind::Map) || !isText(top.find("format"), "logos-binding-description"))
        return fail(QStringLiteral("not a binding description"));
    const Value* docs = top.find("documents");
    const Value* primary = nullptr;
    if (docs && docs->is(Kind::Array)) {
        for (const Value& d : docs->items()) {
            if (d.is(Kind::Map) && isText(d.find("place"), "primary")) {
                primary = &d;
                break;
            }
        }
    }
    if (!primary) return fail(QStringLiteral("no primary contract"));
    IntentsDescription out;
    if (!root32(primary->find("root"), out.contractRoot)) return fail(QStringLiteral("its contract has no 32-byte root"));
    if (QByteArray(reinterpret_cast<const char*>(out.contractRoot.data()), 32) != expected)
        return fail(QStringLiteral("its contract root is not the package's %1").arg(hex.toLower()));
    const Value* ns = primary->find("namespace");
    const Value* decls = primary->find("declarations");
    if (!ns || !ns->is(Kind::Text) || !decls || !decls->is(Kind::Array))
        return fail(QStringLiteral("its contract lists no declarations"));
    const std::string prefix = std::string(ns->text_view()) + ".";
    for (const Value& d : decls->items()) {
        if (!d.is(Kind::Map)) continue;
        const Value* kind = d.find("kind");
        const Value* name = d.find("name");
        const bool isMethod = isText(kind, "method");
        if ((!isMethod && !isText(kind, "event")) || !name || !name->is(Kind::Text)) continue;
        const std::string full(name->text_view());
        if (full.rfind(prefix, 0) != 0) continue;
        std::array<std::uint8_t, 32> r{};
        if (!root32(d.find("subtree"), r)) return fail(QStringLiteral("%1 has no 32-byte root").arg(QString::fromStdString(full)));
        (isMethod ? out.methods : out.events)[full.substr(prefix.size())] = r;
    }
    return out;
}

std::optional<Value> uiViewsIntents(const IntentsDescription& d, const QString& instance, bool shellRequests,
                                    QString* errorOut) {
    auto methods = rootsOf(d.methods, kPresenterMethods, "method", errorOut);
    auto events = rootsOf(d.events, kPresenterEvents, "event", errorOut);
    if (!methods || !events) return std::nullopt;
    std::vector<Entry> out{
        Entry{Value::text("contract_root"),
              Value::bytes(std::vector<std::uint8_t>(d.contractRoot.begin(), d.contractRoot.end()))},
        Entry{Value::text("instance"), Value::text(instance.toStdString())},
        Entry{Value::text("presenter_events"), Value::array(std::move(*events))},
        Entry{Value::text("presenter_methods"), Value::array(std::move(*methods))},
    };
    if (shellRequests) {
        auto requester = rootsOf(d.methods, kShellRequesterMethods, "method", errorOut);
        if (!requester) return std::nullopt;
        out.push_back(Entry{Value::text("requester_methods"), Value::array(std::move(*requester))});
    }
    return Value::map(std::move(out));
}

std::optional<std::vector<Value>> builtInIntentsRules(const IntentsDescription& d, const QString& intentsInstance,
                                                      const std::vector<BuiltInAppSpec>& specs, QString* errorOut) {
    std::vector<Value> rules;
    for (const BuiltInAppSpec& s : specs) {
        auto methods = rootsOf(d.methods, kRequesterMethods, "method", errorOut);
        if (!methods) return std::nullopt;
        if (s.app == QLatin1String(kLauncherApp)) {
            auto launch = rootsOf(d.methods, std::array<const char*, 1>{kLauncherMethod}, "method", errorOut);
            if (!launch) return std::nullopt;
            methods->push_back(std::move(launch->front()));
            *methods = canonicalSet(std::move(*methods));
        }
        const Value contract = schemaCommitment(d.contractRoot);
        std::vector<Value> scopes{
            Value::map({
                Entry{Value::text("actions"), Value::array({Value::text("discover")})},
                Entry{Value::text("contract"), contract},
                Entry{Value::text("kind"), Value::text("provider-access")},
            }),
            Value::map({
                Entry{Value::text("access"), Value::map({Entry{Value::text("methods"), Value::array(std::move(*methods))}})},
                Entry{Value::text("actions"), Value::array(canonicalSet({Value::text("call"), Value::text("establish-route"),
                                                                         Value::text("renew-route")}))},
                Entry{Value::text("contract"), contract},
                Entry{Value::text("kind"), Value::text("provider-access")},
                Entry{Value::text("providers"),
                      Value::map({Entry{Value::text("instances"),
                                        Value::array({Value::text(intentsInstance.toStdString())})}})},
            }),
        };
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(canonicalSet(std::move(scopes)))},
            Entry{Value::text("subject"),
                  Value::map({Entry{Value::text("instances"), Value::array({Value::text(s.backend.toStdString())})}})},
        }));
    }
    return rules;
}

Value packageManagerReaders(const std::vector<BuiltInAppSpec>& specs) {
    std::vector<std::string> names{kCliReader, kShellReader};
    for (const BuiltInAppSpec& s : specs) names.push_back(s.backend.toStdString());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::vector<Value> out;
    out.reserve(names.size());
    for (const std::string& n : names) out.push_back(Value::text(n));
    return Value::array(std::move(out));
}

}  // namespace logos::lcn
