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
#include <vector>

namespace logos::lcn {

// One `list_modules` call: the request map in, the decoded answer out; nullopt (with `err`) when the
// call fails.
using ModulePageFetch =
    std::function<std::optional<logos::sdk::cbor::Value>(const logos::sdk::cbor::Value& request, QString* err)>;

// Pages read at most; a cursor that goes on past them counts as "cannot tell".
inline constexpr int kMaxModulePages = 64;

// Every record `list_modules` gives, page by page, following `next_cursor`; only `module`'s records
// when it is not empty. Nullopt (with `err`) when a page cannot be read, is not a list_modules
// answer, or the pages do not end.
std::optional<std::vector<logos::sdk::cbor::Value>> allModuleRecords(const ModulePageFetch& fetch,
                                                                     const QString& module, QString* err);

}  // namespace logos::lcn
