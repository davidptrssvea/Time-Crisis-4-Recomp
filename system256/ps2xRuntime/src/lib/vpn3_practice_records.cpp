#include "vpn3_practice_records.h"

#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace vpn3
{
namespace
{
const auto *practiceRecordsPath()
{
#ifdef _WIN32
    return ::_wgetenv(L"VPN3_PRACTICE_RECORDS");
#else
    return std::getenv("VPN3_PRACTICE_RECORDS");
#endif
}
}

bool practiceRecordsEnabled()
{
    const auto *path = practiceRecordsPath();
    return path && *path;
}

bool appendPracticeRecord(bool boss, int chapter, uint64_t value, char difficulty, unsigned players)
{
    const auto *path = practiceRecordsPath();
    if (!path || !*path)
        return false;

    // A single append keeps completed runs from concurrent windows intact.
    // Start a new line even if an earlier write was interrupted.
    char row[64];
    const int size = std::snprintf(row, sizeof(row), "\n%s\t%d\t%llu\t%c\t%u\n",
                                   boss ? "boss" : "chapter", chapter,
                                   static_cast<unsigned long long>(value), difficulty, players);
    if (size <= 0 || static_cast<unsigned>(size) >= sizeof(row))
        return false;
#ifdef _WIN32
    const HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const bool saved = WriteFile(file, row, static_cast<DWORD>(size), &written, nullptr) &&
                       written == static_cast<DWORD>(size);
    CloseHandle(file);
    return saved;
#else
    const int file = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (file < 0)
        return false;
    ssize_t written;
    do
    {
        written = write(file, row, static_cast<size_t>(size));
    } while (written < 0 && errno == EINTR);
    close(file);
    return written == size;
#endif
}
}
