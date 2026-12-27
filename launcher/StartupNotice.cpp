#include "StartupNotice.h"

#include "LinkDelivery.h"
#include "SystemText.h"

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

std::string env(const char* name) { return environmentVariable(name).value_or(""); }

}  // namespace

void showNotice(const Notice& notice, const std::filesystem::path& programs) {
    const std::string quiet = env("LOGOS_LAUNCHER_NO_ALERT");
    if (notice.title.empty() || (!quiet.empty() && quiet != "0") || env("QT_QPA_PLATFORM") == "offscreen") return;
#if defined(_WIN32)
    (void)programs;
    MessageBoxW(nullptr, utf8ToWide(notice.text).c_str(), utf8ToWide(notice.title).c_str(), MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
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
