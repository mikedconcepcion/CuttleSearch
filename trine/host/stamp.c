/* A file's size and last change (stamp.h). */
#include "stamp.h"
#include <stdint.h>
#include <stdio.h>

#ifdef _WIN32
HANDLE os_opened(const char *path)
{
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, 1024)) return INVALID_HANDLE_VALUE;
    return CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

int os_stamp(const char *path, char *out, size_t cap)
{
    HANDLE h = os_opened(path);
    if (h == INVALID_HANDLE_VALUE) return -1;
    FILETIME ft;
    LARGE_INTEGER size;
    int ok = GetFileTime(h, NULL, NULL, &ft) && GetFileSizeEx(h, &size);
    CloseHandle(h);
    if (!ok) return -1;
    uint64_t t = (((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - EPOCH;
    snprintf(out, cap, "%lld:%llu", (long long)size.QuadPart, (unsigned long long)t * 100);
    return 0;
}
#else
#include <sys/stat.h>

int os_stamp(const char *path, char *out, size_t cap)
{
    struct stat st;
    if (stat(path, &st)) return -1;
    snprintf(out, cap, "%lld:%lld", (long long)st.st_size,
             (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec);
    return 0;
}
#endif
