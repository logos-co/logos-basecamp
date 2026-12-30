#include "StartupNotice.h"

#include "LinkDelivery.h"
#include "SystemText.h"

#include <iostream>

#if defined(_WIN32)
#include <windows.h>
#include <commctrl.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include "macos_launcher.h"
#endif

namespace logos::launcher {
namespace {

std::string env(const char* name) { return environmentVariable(name).value_or(""); }

bool terminal() {
#if defined(_WIN32)
    return false;   // a program with windows gets none
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}

bool screen() {
    const std::string quiet = env("LOGOS_LAUNCHER_NO_ALERT");
    if ((!quiet.empty() && quiet != "0") || env("QT_QPA_PLATFORM") == "offscreen") return false;
#if defined(_WIN32) || defined(__APPLE__)
    return true;
#else
    return !env("DISPLAY").empty() || !env("WAYLAND_DISPLAY").empty();
#endif
}

#if defined(_WIN32)
constexpr int kQuit = 100;

// Windows asks this one five times a second while the window is there.
HRESULT CALLBACK stillNeeded(HWND window, UINT what, WPARAM, LPARAM, LONG_PTR over) {
    if (what == TDN_TIMER && (*reinterpret_cast<const std::function<bool()>*>(over))())
        ::PostMessageW(window, TDM_CLICK_BUTTON, IDOK, 0);
    return S_OK;
}
#endif

}  // namespace

void showNotice(const Notice& notice, const std::filesystem::path& programs) {
    if (notice.title.empty() || terminal() || !screen()) return;
#if defined(_WIN32)
    (void)programs;
    MessageBoxW(nullptr, utf8ToWide(notice.text).c_str(), utf8ToWide(notice.title).c_str(), MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
#elif defined(__APPLE__)
    (void)programs;
    showMacNotice(notice.title, notice.text);
#else
    ProcessCommand cmd;
    cmd.program = (programs / "basecamp-notice").string();
    cmd.args = {notice.title};
    cmd.stdinBytes = notice.text;
    (void)runPosixProcess(cmd);
#endif
}

Answer tellStillStarting(const std::filesystem::path& programs, const std::function<bool()>& over) {
    if (terminal()) {
        std::cerr << "LogosBasecamp: still starting. Ctrl+C ends it.\n";
        return Answer::NotShown;
    }
    if (!screen()) return Answer::NotShown;
#if defined(_WIN32)
    (void)programs;
    // Of the common controls 6, which the launcher's manifest asks for. Not linked: a program that misses one does not start.
    const HMODULE controls = ::LoadLibraryW(L"comctl32.dll");
    const auto show = controls == nullptr ? nullptr : reinterpret_cast<decltype(&::TaskDialogIndirect)>(
        reinterpret_cast<void*>(::GetProcAddress(controls, "TaskDialogIndirect")));
    if (show == nullptr) return Answer::NotShown;
    const std::wstring title = utf8ToWide(kStillStartingTitle), text = utf8ToWide(kStillStartingText);
    const TASKDIALOG_BUTTON quit{kQuit, L"Quit"};
    TASKDIALOGCONFIG c{};
    c.cbSize = sizeof c;
    c.dwFlags = TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    c.pszWindowTitle = L"Logos Basecamp";
    c.pszMainIcon = TD_INFORMATION_ICON;
    c.pszMainInstruction = title.c_str();
    c.pszContent = text.c_str();
    c.cButtons = 1;
    c.pButtons = &quit;
    c.nDefaultButton = IDOK;
    c.pfCallback = stillNeeded;
    c.lpCallbackData = reinterpret_cast<LONG_PTR>(&over);
    int pressed = 0;
    if (FAILED(show(&c, &pressed, nullptr, nullptr))) return Answer::NotShown;
    return pressed == kQuit ? Answer::Quit : Answer::Closed;
#elif defined(__APPLE__)
    (void)programs;
    const std::optional<bool> quit = showMacStillStarting(kStillStartingTitle, kStillStartingText, over);
    return !quit ? Answer::NotShown : *quit ? Answer::Quit : Answer::Closed;
#else
    ProcessCommand cmd;
    cmd.program = (programs / "basecamp-notice").string();
    cmd.args = {"--still-starting", kStillStartingTitle};
    cmd.stdinBytes = kStillStartingText;
    cmd.finish = true;   // `over` alone ends it
    cmd.over = over;
    // 0, 1 and 2 are its own (launcher/notice/main.cpp). With any other number it is not there, has no display, or was ended.
    const int end = runPosixProcess(cmd).exitCode;
    return end == 2 ? Answer::Quit : end == 0 || end == 1 ? Answer::Closed : Answer::NotShown;
#endif
}

}  // namespace logos::launcher
