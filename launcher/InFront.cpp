#include "InFront.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace logos::launcher {
namespace {

struct Search {
    DWORD process;
    HWND window = nullptr;     // the first that takes keys
    HWND itself = nullptr;     // the first that belongs to no other window
};

// Windows calls it for each window, from the front to the back, until it returns FALSE.
BOOL CALLBACK look(HWND window, LPARAM search) {
    Search& s = *reinterpret_cast<Search*>(search);
    DWORD process = 0;
    ::GetWindowThreadProcessId(window, &process);
    if (process != s.process || ::IsWindowVisible(window) == 0 || (::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
    if (s.itself == nullptr && ::GetWindow(window, GW_OWNER) == nullptr) s.itself = window;
    if (::IsWindowEnabled(window) == 0) return TRUE;
    s.window = window;
    return FALSE;
}

}  // namespace

bool putInFront(std::uint32_t process) {
    Search s{process};
    ::EnumWindows(look, reinterpret_cast<LPARAM>(&s));
    // While Basecamp asks something, its main window takes no keys, and Windows would give them to nobody: the question gets them. In the
    // taskbar alone the question is hidden, and the main window is all there is.
    const HWND window = s.window != nullptr ? s.window : s.itself;
    if (window == nullptr) return true;
    const bool done = ::SetForegroundWindow(window) != 0;
    if (::IsIconic(window) != 0) ::ShowWindowAsync(window, SW_RESTORE);   // not waiting for a window that may be busy
    return done;
}

}  // namespace logos::launcher
