#include "BuiltInPairs.h"

#include "../interfaces/DefaultApps.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/qt/contract_desc.hpp>

#include <QFile>

#include <algorithm>
#include <string>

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
    return spec;
}

Value builtInBackendModule(const BuiltInAppSpec& spec) {
    const std::string backend = spec.backend.toStdString();
    return Value::map({
        Entry{Value::text("implementation"),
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
              })},
        Entry{Value::text("instance"), Value::text(backend)},
        Entry{Value::text("module"), Value::text(backend)},
        Entry{Value::text("primary_contract"), schemaCommitment(spec.contractRoot)},
    });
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
    std::vector<std::string> names;
    for (const BuiltInAppSpec& s : specs) names.push_back(s.backend.toStdString());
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
