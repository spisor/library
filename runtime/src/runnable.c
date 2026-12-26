#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "runnable.h"

#include <string.h>

#include "text_builder.h"

#if defined(_WIN32)

int runtime_make_runnable(const char *path) {
    (void)path;
    return 1;
}

#else

#include <sys/stat.h>

int runtime_make_runnable(const char *path) {
    struct stat status;
    return stat(path, &status) == 0 && ((status.st_mode & S_IXUSR) != 0 || chmod(path, status.st_mode | S_IXUSR) == 0);
}

#endif

#define WINDOWS_PLATFORM_PREFIX "win32-"

char *runtime_executable_key(const char *id, const char *platform) {
    int is_windows = strncmp(platform, WINDOWS_PLATFORM_PREFIX, strlen(WINDOWS_PLATFORM_PREFIX)) == 0;
    const char *parts[4] = {platform, "/", id, is_windows ? ".exe" : ""};
    return spisor_joined_text(parts, 4);
}
