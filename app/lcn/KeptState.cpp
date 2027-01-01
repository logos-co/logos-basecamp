#include "KeptState.h"

#include <QDateTime>
#include <QJsonArray>

#include <algorithm>

namespace logos::lcn {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

Entry entry(const char* name, Value v) { return Entry{Value::text(name), std::move(v)}; }
Value text(const QString& s) { return Value::text(s.toStdString()); }
Value bytes(const QByteArray& b) {
    const auto* from = reinterpret_cast<const std::uint8_t*>(b.constData());
    return Value::bytes(std::vector<std::uint8_t>(from, from + b.size()));
}

const Value* field(const Value& map, const char* name, Kind kind) {
    const Value* v = map.is(Kind::Map) ? map.find(name) : nullptr;
    return v && v->is(kind) ? v : nullptr;
}
QString textOf(const Value& map, const char* name) {
    const Value* v = field(map, name, Kind::Text);
    return v ? QString::fromStdString(std::string(v->text_view())) : QString();
}
quint64 numberOf(const Value& map, const char* name) {
    const Value* v = field(map, name, Kind::Uint);
    return v ? v->arg() : 0u;
}
bool isTrue(const Value& map, const char* name) {
    const Value* v = field(map, name, Kind::Bool);
    return v && v->as_bool();
}

std::optional<KeptRefusal> refusalIn(const Value& map) {
    const Value* r = map.is(Kind::Map) ? map.find("refusal") : nullptr;
    if (!r) return std::nullopt;
    return KeptRefusal{textOf(*r, "code"), textOf(*r, "version")};   // one that cannot be read is a refusal too
}

}  // namespace

PackageModules modulesIn(const QJsonObject& manifest) {
    PackageModules out;
    for (const QJsonValue& m : manifest.value(QStringLiteral("modules")).toArray()) {
        const QJsonObject module = m.toObject();
        // ViewPackageVerifier refuses a view that does not say so.
        const QString root = module.value(QStringLiteral("configuration")).toObject().value(QStringLiteral("root")).toString();
        const QString name = module.value(QStringLiteral("module")).toString();
        if (!name.isEmpty()) (root == QLatin1String("qt_view.config") ? out.views : out.programs) << name;
    }
    return out;
}

Value keptStatesCommand(const QString& package, const QString& version, const QByteArray& signer) {
    return Value::map({entry("op", Value::text("kept-states")), entry("package", text(package)),
                       entry("package_to_install", Value::map({entry("package", text(package)), entry("version", text(version)),
                                                               entry("signer", bytes(signer))}))});
}

std::optional<std::vector<KeptState>> keptStatesFrom(std::span<const std::uint8_t> answer) {
    const auto dec = logos::sdk::cbor::decode(answer);
    const Value* states = dec ? field(*dec, "states", Kind::Array) : nullptr;
    if (!states) return std::nullopt;
    std::vector<KeptState> out;
    for (const Value& s : states->items()) {
        const Value* facts = field(s, "facts", Kind::Map);
        KeptState k;
        k.instance = textOf(s, "instance");
        if (!facts || k.instance.isEmpty()) continue;
        k.module = textOf(*facts, "module");
        k.version = textOf(*facts, "version");
        k.retiredSeq = numberOf(*facts, "retired_seq");
        k.retiredAt = static_cast<qint64>(numberOf(*facts, "retired_at"));
        k.bytes = numberOf(s, "size_bytes");
        k.atLeast = isTrue(s, "size_incomplete");
        k.refusal = refusalIn(s);
        out.push_back(std::move(k));
    }
    return out;
}

KeptOffer offerOf(const std::vector<KeptState>& states, const PackageModules& package) {
    KeptOffer out;
    const QString program = package.programs.size() == 1 ? package.programs.first() : QString();
    std::vector<KeptState> mine;
    std::copy_if(states.begin(), states.end(), std::back_inserter(mine), [&](const KeptState& s) { return !program.isEmpty() && s.module == program; });
    std::stable_sort(mine.begin(), mine.end(), [](const KeptState& a, const KeptState& b) { return a.retiredSeq > b.retiredSeq; });
    std::copy_if(mine.begin(), mine.end(), std::back_inserter(out.choices), [](const KeptState& s) { return !s.refusal; });
    if (!mine.empty()) {
        if (out.choices.empty()) out.refusal = mine.front().refusal;
    } else if (std::any_of(states.begin(), states.end(), [&](const KeptState& s) { return !package.views.contains(s.module); })) {
        out.refusal = KeptRefusal{};
    }
    return out;
}

Value takeCommand(const TakeRequest& r) {
    std::vector<Entry> out{entry("op", Value::text("upgrade-instance")), entry("from", text(r.from)), entry("module", text(r.module)),
                           entry("package", text(r.package)), entry("version", text(r.version)), entry("expected_manifest_root", bytes(r.root))};
    if (!r.placement.isEmpty()) out.push_back(entry("placement", text(r.placement)));
    return Value::map(std::move(out));
}

TakeAnswer takeAnswerFrom(std::span<const std::uint8_t> result) {
    TakeAnswer out;
    const auto dec = logos::sdk::cbor::decode(result);
    if (!dec) return out;
    const QString answer = textOf(*dec, "answer");
    out.instance = textOf(*dec, "instance");
    if (answer == QLatin1String("moved") && !out.instance.isEmpty()) {
        out.is = TakeAnswer::Is::Moved;
        out.isOwed = isTrue(*dec, "directory_owed");
    } else if (answer == QLatin1String("unfinished") && !out.instance.isEmpty()) {
        out.is = TakeAnswer::Is::Unfinished;
        out.why = textOf(*dec, "reason");
    } else if (answer == QLatin1String("not-allowed")) {
        out.is = TakeAnswer::Is::NotAllowed;
        out.refusal = refusalIn(*dec).value_or(KeptRefusal{});
    }
    return out;
}

QString removedOn(const KeptState& state, const QLocale& locale) {
    return locale.toString(QDateTime::fromSecsSinceEpoch(state.retiredAt).date(), QLocale::LongFormat);
}

QString sizeOf(const KeptState& state, const QLocale& locale) {
    if (state.atLeast && state.bytes == 0) return QStringLiteral("size not counted");
    const QString size = locale.formattedDataSize(static_cast<qint64>(std::min<quint64>(state.bytes, INT64_MAX)), 1, QLocale::DataSizeSIFormat);
    return state.atLeast ? QStringLiteral("at least %1").arg(size) : size;
}

QString whyNotUsed(const QString& package, const KeptRefusal& refusal) {
    QString why = QStringLiteral("it does not fit this package.");
    if (refusal.code == QLatin1String("other-publisher")) why = QStringLiteral("it was installed from another publisher key.");
    else if (refusal.code == QLatin1String("being-moved")) why = QStringLiteral("another install of the app is still taking it over.");
    else if (refusal.code == QLatin1String("no-state")) why = QStringLiteral("it is no longer there.");
    else if (refusal.code == QLatin1String("floor") && !refusal.version.isEmpty())
        why = QStringLiteral("version %1, which is newer, has used it.").arg(refusal.version);
    return QStringLiteral("What %1 stored before cannot be used by this install: %2").arg(package, why);
}

}  // namespace logos::lcn
