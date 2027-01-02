#pragma once

// The Runtime's module records, read whole (Fable's F4 on 70b4d0a). `list_modules` answers one page,
// 100 records when no `limit` is given (RUNTIME l.3237), with a `next_cursor` while more remain
// (`logos.runtime_control.list_modules_request`/`_response`). One page read as the whole list misses
// an instance past it: with a backend and a view per UI app, about 45 apps fill a page. The `module`
// filter narrows the list to one module (it grants nothing); the cursor keeps the filter it was made
// with.

#include <logos/sdk/cbor.hpp>

#include <QString>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace logos::lcn {

// One `list_modules` call: the request map in, the decoded answer out; nullopt (with `err`) when the
// call fails.
using ModulePageFetch =
    std::function<std::optional<logos::sdk::cbor::Value>(const logos::sdk::cbor::Value& request, QString* err)>;

// Pages read at most; a cursor that goes on past them counts as "cannot tell".
inline constexpr int kMaxModulePages = 64;

// The pages themselves, for the shell, which cannot wait for an answer [G1546]: `request()` is asked and its answer taken, until the
// list is whole. All pages come from the Runtime's one look at its modules, the one for the first page.
class ModulePages {
public:
    explicit ModulePages(QString module = {}) : m_module(std::move(module)) {}
    logos::sdk::cbor::Value request() const;
    // False (with `err`): no answer to list_modules, or the pages do not end. The list stays unknown then.
    bool take(const logos::sdk::cbor::Value& answer, QString* err);
    bool whole() const noexcept { return m_taken > 0 && !m_cursor; }
    // Nothing before the list is whole.
    std::vector<logos::sdk::cbor::Value> records() && { return whole() ? std::move(m_records) : std::vector<logos::sdk::cbor::Value>{}; }

private:
    QString m_module;
    std::vector<logos::sdk::cbor::Value> m_records;
    std::optional<std::string> m_cursor;
    int m_taken = 0;
};

// Every record `list_modules` gives, page by page, following `next_cursor`; only `module`'s records
// when it is not empty. Nullopt (with `err`) when a page cannot be read, is not a list_modules
// answer, or the pages do not end.
std::optional<std::vector<logos::sdk::cbor::Value>> allModuleRecords(const ModulePageFetch& fetch,
                                                                     const QString& module, QString* err);

}  // namespace logos::lcn
