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

#define IMAGE_CAPACITY 4096

#if defined(_WIN32)

static int read_image(long pid, char *path, size_t capacity) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    wchar_t wide[IMAGE_CAPACITY];
    DWORD units = IMAGE_CAPACITY;
    int bytes = 0;
    if (process != NULL && QueryFullProcessImageNameW(process, 0, wide, &units)) {
        bytes = WideCharToMultiByte(CP_UTF8, 0, wide, (int)units, path, (int)capacity - 1, NULL, NULL);
    }
    if (process != NULL) {
        CloseHandle(process);
    }
    path[bytes] = 0;
    return bytes > 0;
}

#elif defined(__APPLE__)

static int read_image(long pid, char *path, size_t capacity) {
    char image[PROC_PIDPATHINFO_MAXSIZE];
    int length = proc_pidpath((int)pid, image, sizeof image);
    if (length <= 0 || (size_t)length >= capacity) {
        return 0;
    }
    memcpy(path, image, (size_t)length);
    path[length] = 0;
    return 1;
}

#else

static int read_image(long pid, char *path, size_t capacity) {
    char link[64];
    snprintf(link, sizeof link, "/proc/%ld/exe", pid);
    ssize_t length = readlink(link, path, capacity);
    if (length <= 0 || (size_t)length >= capacity) {
        return 0;
    }
    path[length] = 0;
    return 1;
}

#endif

int runtime_read_process_image(long pid, char *path, size_t capacity) {
    if (!read_image(pid, path, capacity)) {
        return 0;
    }
    for (char *at = path; *at != 0; at++) {
        *at = *at == '\\' ? '/' : *at;
    }
    return 1;
}

char *runtime_process_image_of(long pid) {
    char path[IMAGE_CAPACITY];
    char *image = runtime_read_process_image(pid, path, sizeof path) ? spisor_memory_allocate(strlen(path) + 1) : NULL;
    return image == NULL ? NULL : strcpy(image, path);
}
