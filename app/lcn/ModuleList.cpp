#include "ModuleList.h"

namespace logos::lcn {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

Value ModulePages::request() const {
    std::vector<Entry> req;  // deterministic order: `cursor` before `module`
    if (m_cursor) req.push_back(Entry{Value::text("cursor"), Value::text(*m_cursor)});
    if (!m_module.isEmpty()) req.push_back(Entry{Value::text("module"), Value::text(m_module.toStdString())});
    return Value::map(std::move(req));
}

bool ModulePages::take(const Value& answer, QString* err) {
    auto fail = [err](const QString& why) {
        if (err) *err = why;
        return false;
    };
    const QString unread = QStringLiteral("the Runtime's module records could not be read");
    const Value* mods = answer.is(Kind::Map) ? answer.find("modules") : nullptr;
    if (!mods || !mods->is(Kind::Array)) return fail(unread);
    const Value* next = answer.find("next_cursor");
    if (next && (!next->is(Kind::Text) || next->text_view().empty())) return fail(unread);
    if (next && m_taken + 1 >= kMaxModulePages) return fail(QStringLiteral("the Runtime's module records did not end"));
    for (const Value& item : mods->items()) m_records.push_back(item);
    m_cursor = next ? std::optional(std::string(next->text_view())) : std::nullopt;
    ++m_taken;
    return true;
}

std::optional<std::vector<Value>> allModuleRecords(const ModulePageFetch& fetch, const QString& module, QString* err) {
    ModulePages pages(module);
    while (!pages.whole()) {
        QString why;
        const std::optional<Value> answer = fetch ? fetch(pages.request(), &why) : std::nullopt;
        if (!answer && why.isEmpty()) why = QStringLiteral("the Runtime's module records could not be read");
        if (!answer || !pages.take(*answer, &why)) {
            if (err) *err = why;
            return std::nullopt;
        }
    }
    return std::move(pages).records();
}

}  // namespace logos::lcn
