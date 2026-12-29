#include "FileLock.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace logos::launcher {

bool FileLock::lock(const std::filesystem::path& file) {
    if (held_ != -1) return true;
#if defined(_WIN32)
    const HANDLE h = ::CreateFileW(file.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    held_ = reinterpret_cast<std::intptr_t>(h);
#else
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return false;
    }
    held_ = fd;
#endif
    return true;
}

void FileLock::unlock() {
    if (held_ == -1) return;
#if defined(_WIN32)
    ::CloseHandle(reinterpret_cast<HANDLE>(held_));
#else
    ::close(static_cast<int>(held_));
#endif
    held_ = -1;
}

void FileLock::grow() {
    if (held_ == -1) return;
#if defined(_WIN32)
    const HANDLE h = reinterpret_cast<HANDLE>(held_);
    DWORD wrote = 0;
    if (::SetFilePointer(h, 0, nullptr, FILE_END) != INVALID_SET_FILE_POINTER) (void)::WriteFile(h, "\n", 1, &wrote, nullptr);
#else
    const int fd = static_cast<int>(held_);
    if (::lseek(fd, 0, SEEK_END) >= 0 && ::write(fd, "\n", 1) < 0) {}
#endif
}

}  // namespace logos::launcher
