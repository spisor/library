#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "process_image.h"

#include <stdio.h>
#include <string.h>

#include "spisor/allocation.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <libproc.h>
#else
#include <unistd.h>
#endif

#if defined(_WIN32)

static char *image_of(long pid) {
    char *image = NULL;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    wchar_t wide[4096];
    DWORD units = 4096;
    if (process != NULL && QueryFullProcessImageNameW(process, 0, wide, &units)) {
        int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, (int)units, NULL, 0, NULL, NULL);
        image = bytes <= 0 ? NULL : spisor_memory_allocate((size_t)bytes + 1);
        if (image != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, wide, (int)units, image, bytes, NULL, NULL);
            image[bytes] = 0;
        }
    }
    if (process != NULL) {
        CloseHandle(process);
    }
    return image;
}

#else

static char *copy_of(const char *text) {
    size_t length = strlen(text);
    char *copy = spisor_memory_allocate(length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length + 1);
    }
    return copy;
}

#if defined(__APPLE__)

static char *image_of(long pid) {
    char path[PROC_PIDPATHINFO_MAXSIZE];
    return proc_pidpath((int)pid, path, sizeof path) > 0 ? copy_of(path) : NULL;
}

#else

static char *image_of(long pid) {
    char link[64];
    char path[4096];
    snprintf(link, sizeof link, "/proc/%ld/exe", pid);
    ssize_t length = readlink(link, path, sizeof path - 1);
    if (length <= 0) {
        return NULL;
    }
    path[length] = 0;
    return copy_of(path);
}

#endif
#endif

char *process_image_of(long pid) {
    char *image = image_of(pid);
    for (char *at = image; at != NULL && *at != 0; at++) {
        *at = *at == '\\' ? '/' : *at;
    }
    return image;
}
