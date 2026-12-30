#include "InFront.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace logos::launcher {
namespace {

struct Search {
    DWORD process;
    HWND window = nullptr;
};

// Windows calls it for each window, from the front to the back, until it returns FALSE.
BOOL CALLBACK look(HWND window, LPARAM search) {
    Search& s = *reinterpret_cast<Search*>(search);
    DWORD process = 0;
    ::GetWindowThreadProcessId(window, &process);
    const bool ofItsOwn = ::GetWindow(window, GW_OWNER) == nullptr && (::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) == 0;
    if (process != s.process || !ofItsOwn || ::IsWindowVisible(window) == 0) return TRUE;
    s.window = window;
    return FALSE;
}

}  // namespace

bool putInFront(std::uint32_t process) {
    Search s{process};
    ::EnumWindows(look, reinterpret_cast<LPARAM>(&s));
    if (s.window == nullptr) return true;
    const bool done = ::SetForegroundWindow(s.window) != 0;
    if (::IsIconic(s.window) != 0) ::ShowWindowAsync(s.window, SW_RESTORE);   // not waiting for a window that may be busy
    return done;
}

}  // namespace logos::launcher
