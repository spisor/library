#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "same_place.h"

#include "change_kinds.h"

#if defined(_WIN32)
#include <string.h>
#include <windows.h>

#include "allocation.h"
#include "wide_path.h"

static HANDLE opened(const char *path, int *out_of_memory) {
    int convertible = spisor_is_convertible_path(path);
    wchar_t *wide = convertible ? spisor_wide_path(path) : NULL;
    *out_of_memory = convertible && wide == NULL;
    HANDLE handle = wide == NULL ? INVALID_HANDLE_VALUE
                                 : CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    spisor_memory_release(wide);
    return handle;
}

static int is_same_file(HANDLE left, HANDLE right) {
    FILE_ID_INFO of_left;
    FILE_ID_INFO of_right;
    return GetFileInformationByHandleEx(left, FileIdInfo, &of_left, sizeof of_left) &&
           GetFileInformationByHandleEx(right, FileIdInfo, &of_right, sizeof of_right) &&
           of_left.VolumeSerialNumber == of_right.VolumeSerialNumber &&
           memcmp(&of_left.FileId, &of_right.FileId, sizeof of_left.FileId) == 0;
}

/** @implNote Both stay open while they are compared, as an id is given on once its file is gone. */
static int leads_to_same(const char *left, const char *right) {
    int out_of_memory = 0;
    HANDLE of_left = opened(left, &out_of_memory);
    HANDLE of_right = of_left == INVALID_HANDLE_VALUE ? INVALID_HANDLE_VALUE : opened(right, &out_of_memory);
    int same = of_right != INVALID_HANDLE_VALUE && is_same_file(of_left, of_right);
    if (of_left != INVALID_HANDLE_VALUE) {
        CloseHandle(of_left);
    }
    if (of_right != INVALID_HANDLE_VALUE) {
        CloseHandle(of_right);
    }
    return out_of_memory ? -1 : same;
}
#else
#include <sys/stat.h>

static int leads_to_same(const char *left, const char *right) {
    struct stat of_left;
    struct stat of_right;
    return stat(left, &of_left) == 0 && stat(right, &of_right) == 0 && of_left.st_dev == of_right.st_dev &&
           of_left.st_ino == of_right.st_ino;
}
#endif

int runtime_is_same_place(const char *left, const char *right) {
    return runtime_change_paths_equal(left, right) ? 1 : leads_to_same(left, right);
}
