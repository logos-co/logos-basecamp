#include "StartupNotice.h"

#include "LinkDelivery.h"

#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include "macos_launcher.h"
#endif

namespace logos::launcher {
namespace {

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

#if defined(_WIN32)
std::wstring wide(const std::string& s) {
    std::wstring out(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), static_cast<int>(out.size()));
    return out;
}
#endif

}  // namespace

void showNotice(const Notice& notice, const std::filesystem::path& programs) {
    const std::string quiet = env("LOGOS_LAUNCHER_NO_ALERT");
    if (notice.title.empty() || (!quiet.empty() && quiet != "0") || env("QT_QPA_PLATFORM") == "offscreen") return;
#if defined(_WIN32)
    (void)programs;
    MessageBoxW(nullptr, wide(notice.text).c_str(), wide(notice.title).c_str(), MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
#else
    if (isatty(STDERR_FILENO) != 0) return;
#if defined(__APPLE__)
    (void)programs;
    showMacNotice(notice.title, notice.text);
#else
    if (env("DISPLAY").empty() && env("WAYLAND_DISPLAY").empty()) return;
    ProcessCommand cmd;
    cmd.program = (programs / "basecamp-notice").string();
    cmd.args = {notice.title};
    cmd.stdinBytes = notice.text;
    (void)runPosixProcess(cmd);
#endif
#endif
}

}  // namespace logos::launcher
