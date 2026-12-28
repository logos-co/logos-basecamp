#pragma once
// An app that is to be open again after the window's own restart. The window that ends leaves the name in the session's folder,
// and the next one takes it: once, and only within a minute, so that a start by hand on another day opens nothing. The next
// window gives it to the code that takes a `basecamp://app/` link, so the file can do what a link can and is never a yes.
// No Qt.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace logos::lcn {

inline constexpr const char* kReopenFile = "open-after-restart.cbor";
// Enough for a stop that has to be forced and a slow start. The person is told the same minute (TrustedWindowShareDialog).
inline constexpr std::int64_t kReopenWithinMs = 60'000;

using WriteWhole = std::function<bool(const std::filesystem::path&, const std::vector<std::uint8_t>&)>;

bool leaveToReopen(const std::filesystem::path& session, const std::string& app, std::int64_t nowMs, const WriteWhole& write);
// The file is gone after this, whatever is in it.
std::optional<std::string> takeToReopen(const std::filesystem::path& session, std::int64_t nowMs);

}  // namespace logos::lcn
