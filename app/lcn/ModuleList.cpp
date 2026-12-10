#include "ModuleList.h"

namespace logos::lcn {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

std::optional<std::vector<Value>> allModuleRecords(const ModulePageFetch& fetch, const QString& module, QString* err) {
    auto fail = [err](const QString& why) -> std::optional<std::vector<Value>> {
        if (err) *err = why;
        return std::nullopt;
    };
    std::vector<Value> out;
    std::optional<std::string> cursor;
    for (int page = 0; page < kMaxModulePages; ++page) {
        std::vector<Entry> req;  // deterministic order: `cursor` before `module`
        if (cursor) req.push_back(Entry{Value::text("cursor"), Value::text(*cursor)});
        if (!module.isEmpty()) req.push_back(Entry{Value::text("module"), Value::text(module.toStdString())});
        QString why;
        const std::optional<Value> answer = fetch ? fetch(Value::map(std::move(req)), &why) : std::nullopt;
        if (!answer)
            return fail(why.isEmpty() ? QStringLiteral("the Runtime's module records could not be read") : why);
        const Value* mods = answer->is(Kind::Map) ? answer->find("modules") : nullptr;
        if (!mods || !mods->is(Kind::Array)) return fail(QStringLiteral("the Runtime's module records could not be read"));
        for (const Value& item : mods->items()) out.push_back(item);
        const Value* next = answer->find("next_cursor");
        if (!next) return out;
        if (!next->is(Kind::Text) || next->text_view().empty())
            return fail(QStringLiteral("the Runtime's module records could not be read"));
        cursor = std::string(next->text_view());
    }
    return fail(QStringLiteral("the Runtime's module records did not end"));
}

}  // namespace logos::lcn
