#pragma once
// A file that one program at a time holds. No program that the holder starts inherits it, and it is free once the holder has
// ended, however that came.

#include <cstdint>
#include <filesystem>

namespace logos::launcher {

class FileLock {
public:
    FileLock() = default;
    ~FileLock() { unlock(); }
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    // False when another one holds it, or the file cannot be made.
    bool lock(const std::filesystem::path& file);
    void unlock();
    // Makes the held file longer by one byte, which others see without the lock.
    void grow();

private:
    std::intptr_t held_ = -1;
};

}  // namespace logos::launcher
