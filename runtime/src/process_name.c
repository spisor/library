#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "process_name.h"

#include <string.h>

#include "allocation.h"
#include "text_copy.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <libproc.h>
#else
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#endif

#define NAME_CAPACITY 1024

#if defined(_WIN32)

#define EXTENSION ".exe"

static void drop_extension(char *name) {
    size_t length = strlen(name);
    size_t extension = sizeof EXTENSION - 1;
    if (length > extension && _stricmp(name + length - extension, EXTENSION) == 0) {
        name[length - extension] = 0;
    }
}

static void read_name(uint32_t pid, char *name) {
    wchar_t path[NAME_CAPACITY / 4];
    DWORD length = NAME_CAPACITY / 4;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == NULL) {
        return;
    }
    if (QueryFullProcessImageNameW(process, 0, path, &length)) {
        const wchar_t *folder = wcsrchr(path, L'\\');
        if (WideCharToMultiByte(CP_UTF8, 0, folder == NULL ? path : folder + 1, -1, name, NAME_CAPACITY, NULL, NULL) <= 0) {
            name[0] = 0;
        }
        drop_extension(name);
    }
    CloseHandle(process);
}

#elif defined(__APPLE__)

static void read_name(uint32_t pid, char *name) {
    int length = proc_name((int)pid, name, NAME_CAPACITY - 1);
    name[length > 0 ? length : 0] = 0;
}

#else

static void read_name(uint32_t pid, char *name) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%lu/comm", (unsigned long)pid);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? 0 : read(file, name, NAME_CAPACITY - 1);
    if (file >= 0) {
        close(file);
    }
    name[length > 0 ? length : 0] = 0;
    name[strcspn(name, "\n")] = 0;
}

#endif

static void hide_control_characters(char *name) {
    for (; *name != 0; name++) {
        if ((unsigned char)*name < ' ' || *name == 0x7f) {
            *name = '?';
        }
    }
}

char *runtime_process_name(uint32_t pid) {
    char name[NAME_CAPACITY];
    name[0] = 0;
    if (pid != 0) {
        read_name(pid, name);
    }
    hide_control_characters(name);
    return name[0] == 0 ? NULL : spisor_copy_text(name);
}
