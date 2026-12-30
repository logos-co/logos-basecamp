#include "InFront.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace logos::launcher {
namespace {

constexpr int kLookMs = 25, kLooks = 20;   // half a second

struct Search {
    DWORD process;
    HWND itself = nullptr;     // the first that belongs to no other window: Basecamp's main one
    HWND asks = nullptr;       // the first that takes keys
};

// Windows calls it for each window, from the front to the back, until it returns FALSE.
BOOL CALLBACK look(HWND window, LPARAM search) {
    Search& s = *reinterpret_cast<Search*>(search);
    DWORD process = 0;
    ::GetWindowThreadProcessId(window, &process);
    if (process != s.process || ::IsWindowVisible(window) == 0 || (::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
    if (s.itself == nullptr && ::GetWindow(window, GW_OWNER) == nullptr) s.itself = window;
    if (s.asks == nullptr && ::IsWindowEnabled(window) != 0) s.asks = window;
    return s.itself == nullptr || s.asks == nullptr ? TRUE : FALSE;
}

Search lookFor(std::uint32_t process) {
    Search s{process};
    ::EnumWindows(look, reinterpret_cast<LPARAM>(&s));
    return s;
}

// Not waiting for a window that may be busy.
void restore(HWND window) {
    if (::IsIconic(window) != 0) ::ShowWindowAsync(window, SW_RESTORE);
}

}  // namespace

bool putInFront(std::uint32_t process) {
    Search s = lookFor(process);
    if (s.itself == nullptr) return true;
    HWND window = s.itself;
    if (::IsWindowEnabled(window) == 0) {
        // While Basecamp asks something, its main window takes no keys, and Windows would give them to nobody: the question gets them. In
        // the taskbar alone the question is hidden too, and comes back a moment after the main window. The look is before the one call
        // that puts something in front: after it this program is no longer the one that may.
        restore(window);
        for (int i = 0; s.asks == nullptr && i < kLooks; ++i) {
            ::Sleep(kLookMs);
            s = lookFor(process);
        }
        if (s.asks != nullptr) window = s.asks;
    }
    const bool done = ::SetForegroundWindow(window) != 0;
    restore(window);
    return done;
}

}  // namespace logos::launcher
