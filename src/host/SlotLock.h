#pragma once

#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

// One Fleet window per save slot. The operating system holds the lock, so it ends with the process, crash or not.
class SlotLock {
  public:
    SlotLock() = default;
    SlotLock(const SlotLock&) = delete;
    SlotLock& operator=(const SlotLock&) = delete;
    ~SlotLock() {
        Release();
    }

    // Beside the slot's folder, never inside it: the folder is copied and restored whole.
    static std::filesystem::path FileFor(const std::filesystem::path& session, int slot) {
        return session / ("slot" + std::to_string(slot) + ".lock");
    }

    // False only when another holder has the slot: a lock file that cannot be opened refuses nobody.
    bool TryAcquire(const std::filesystem::path& file) {
        Release();
#ifdef _WIN32
        mHandle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return mHandle != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION;
#else
        mDescriptor = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (mDescriptor < 0 || flock(mDescriptor, LOCK_EX | LOCK_NB) == 0) {
            return true;
        }
        const bool isHeldElsewhere = errno == EWOULDBLOCK;
        Release();
        return !isHeldElsewhere;
#endif
    }

    void Release() {
#ifdef _WIN32
        if (mHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(mHandle);
        }
        mHandle = INVALID_HANDLE_VALUE;
#else
        if (mDescriptor >= 0) {
            close(mDescriptor);
        }
        mDescriptor = -1;
#endif
    }

  private:
#ifdef _WIN32
    HANDLE mHandle = INVALID_HANDLE_VALUE;
#else
    int mDescriptor = -1;
#endif
};
