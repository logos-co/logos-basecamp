#include "ReopenApp.h"

#include "OwnRulesFiles.h"

#include <logos/sdk/cbor.hpp>

#include <system_error>

namespace logos::lcn {

namespace cbor = logos::sdk::cbor;

bool leaveToReopen(const std::filesystem::path& session, const std::string& app, std::int64_t nowMs, const WriteWhole& write) {
    if (session.empty() || app.empty() || nowMs < 0) return false;
    return write(session / kReopenFile, cbor::encode(cbor::Value::map({
                                            cbor::Entry{cbor::Value::text("app"), cbor::Value::text(app)},
                                            cbor::Entry{cbor::Value::text("at_ms"), cbor::Value::uint(static_cast<std::uint64_t>(nowMs))},
                                        })));
}

std::optional<std::string> takeToReopen(const std::filesystem::path& session, std::int64_t nowMs) {
    if (session.empty()) return std::nullopt;
    const std::filesystem::path file = session / kReopenFile;
    ownrules::Bytes bytes;
    std::string why;
    const auto found = ownrules::readPrivate(file, bytes, why, 1024u);
    std::error_code ec;
    // Before anything is done with it: a window that fails on it does not meet it again.
    if (found == ownrules::Found::No || !std::filesystem::remove(file, ec) || found != ownrules::Found::Yes) return std::nullopt;
    const auto v = cbor::decode(bytes);
    const cbor::Value* app = v && v->is(cbor::Kind::Map) ? v->find("app") : nullptr;
    const cbor::Value* at = v && v->is(cbor::Kind::Map) ? v->find("at_ms") : nullptr;
    if (!app || !app->is(cbor::Kind::Text) || app->text_view().empty() || !at || !at->is(cbor::Kind::Uint)) return std::nullopt;
    if (nowMs < 0 || at->arg() > static_cast<std::uint64_t>(nowMs) || static_cast<std::uint64_t>(nowMs) - at->arg() > static_cast<std::uint64_t>(kReopenWithinMs))
        return std::nullopt;
    return std::string(app->text_view());
}

}  // namespace logos::lcn
