#include "game/amutex.h"

#ifdef _WIN32
#include <cstdio>
#include <windows.h>
#endif

namespace fallout {

#ifdef _WIN32
// 0x540010
static HANDLE autorun_mutex;
#endif

// 0x413450
bool autorun_mutex_create()
{
#ifdef _WIN32
    HANDLE directory = CreateFileW(L".", FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (directory == INVALID_HANDLE_VALUE) {
        std::fprintf(stderr, "Cannot open the Fallout profile directory (Windows error %lu).\n", GetLastError());
        return false;
    }

    BY_HANDLE_FILE_INFORMATION info;
    BOOL identified = GetFileInformationByHandle(directory, &info);
    DWORD error = GetLastError();
    CloseHandle(directory);
    if (!identified) {
        std::fprintf(stderr, "Cannot identify the Fallout profile directory (Windows error %lu).\n", error);
        return false;
    }

    // Directory identity also matches alternate paths to the same profile.
    char name[64];
    std::snprintf(name, sizeof(name), "Global\\FalloutCE-%08lx-%08lx%08lx",
        info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow);
    autorun_mutex = CreateMutexA(NULL, FALSE, name);
    error = GetLastError();
    if (autorun_mutex == NULL) {
        std::fprintf(stderr, "Cannot lock the Fallout profile directory (Windows error %lu).\n", error);
        return false;
    }
    if (error == ERROR_ALREADY_EXISTS) {
        std::fprintf(stderr, "Fallout is already running in this profile directory.\n");
        autorun_mutex_destroy();
        return false;
    }
#endif

    return true;
}

// 0x413490
void autorun_mutex_destroy()
{
#ifdef _WIN32
    if (autorun_mutex != NULL) {
        CloseHandle(autorun_mutex);
        autorun_mutex = NULL;
    }
#endif
}

} // namespace fallout
