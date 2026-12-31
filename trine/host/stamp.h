/* A file's size and last change as one word, to tell whether it is still the file it was. */
#ifndef CS_STAMP_H
#define CS_STAMP_H

#include <stddef.h>

/* "%d:%d" of its size and its last change in nanoseconds since 1970 (Python's st_size and st_mtime_ns). The path is
 * UTF-8, every link followed. 0, or -1 when it cannot be opened. */
int os_stamp(const char *path, char *out, size_t cap);

#ifdef _WIN32
#include <windows.h>
#define EPOCH 116444736000000000ULL     /* 1970 in the 100 ns ticks a FILETIME counts from 1601 */
HANDLE os_opened(const char *path);     /* the file or folder, for its attributes; INVALID_HANDLE_VALUE: none */
#endif

#endif
