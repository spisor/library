#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "directory_listing.h"
#include "directory_tree.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "memory_error.h"
#include "paths.h"
#include "spisor/file.h"
#include "spisor/path.h"
#include "host_path.h"
#include "write_all.h"

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#include "windows_file.h"
#include "windows_attributes.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static spisor_status remove_children(const char *path);

#if defined(_WIN32)

/** The UTF-16 form of path, freed; NULL with *out_of_memory set to 1 when memory, not the path, was the cause. */
static wchar_t *wide_of(const char *path, int *out_of_memory) {
    *out_of_memory = 0;
    if (!spisor_is_convertible_path(path)) {
        return NULL;
    }
    wchar_t *wide = spisor_wide_path(path);
    *out_of_memory = wide == NULL;
    return wide;
}

static int delete_link_at(const wchar_t *wide, int is_directory) {
    return (is_directory ? RemoveDirectoryW(wide) : DeleteFileW(wide)) != 0;
}

/**
 * @implNote Attributes are reset only after an access-denied failure, and never on a link, because
 * SetFileAttributesW follows a link and would change the attributes of its target.
 */
static int delete_file_at(const wchar_t *wide) {
    int deleted = DeleteFileW(wide) != 0;
    if (!deleted && GetLastError() == ERROR_ACCESS_DENIED) {
        SetFileAttributesW(wide, FILE_ATTRIBUTE_NORMAL);
        deleted = DeleteFileW(wide) != 0;
    }
    return deleted;
}

static spisor_status removed_if(int removed) {
    return removed ? SPISOR_OK : SPISOR_REFUSED;
}

static spisor_status remove_tree_at(const char *path, const wchar_t *wide) {
    DWORD attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        spisor_file_presence presence = spisor_probe_file(path);
        return presence == SPISOR_FILE_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
                                                     : removed_if(presence != SPISOR_FILE_PRESENT);
    }
    if (spisor_is_reparse_point(attributes)) {
        return removed_if(delete_link_at(wide, (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0));
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return removed_if(delete_file_at(wide));
    }
    spisor_status emptied = remove_children(path);
    return emptied == SPISOR_OK ? removed_if(RemoveDirectoryW(wide) != 0) : emptied;
}

spisor_status runtime_remove_tree(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    }
    spisor_status removed = remove_tree_at(path, wide);
    spisor_memory_release(wide);
    return removed;
}

static int is_missing_error(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

static runtime_entry_kind kind_unseen(DWORD error) {
    if (spisor_is_memory_windows_error(error)) {
        return RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY;
    }
    return is_missing_error(error) ? RUNTIME_ENTRY_MISSING : RUNTIME_ENTRY_UNKNOWN;
}

static runtime_entry_kind kind_of(DWORD attributes, DWORD error) {
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return kind_unseen(error);
    }
    return spisor_is_real_directory(attributes) ? RUNTIME_ENTRY_DIRECTORY : RUNTIME_ENTRY_OTHER;
}

runtime_entry_kind runtime_probe_entry(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return out_of_memory ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : RUNTIME_ENTRY_UNKNOWN;
    }
    DWORD attributes = spisor_windows_attributes(wide);
    DWORD error = GetLastError();
    spisor_memory_release(wide);
    return kind_of(attributes, error);
}

static runtime_entry_kind kind_followed(HANDLE opened) {
    BY_HANDLE_FILE_INFORMATION information;
    if (!GetFileInformationByHandle(opened, &information)) {
        return RUNTIME_ENTRY_UNKNOWN;
    }
    return (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? RUNTIME_ENTRY_DIRECTORY
                                                                          : RUNTIME_ENTRY_OTHER;
}

runtime_entry_kind runtime_probe_followed(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return out_of_memory ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : RUNTIME_ENTRY_UNKNOWN;
    }
    HANDLE opened = spisor_windows_handle(wide, FILE_READ_ATTRIBUTES, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS);
    DWORD error = GetLastError();
    spisor_memory_release(wide);
    if (opened == INVALID_HANDLE_VALUE) {
        return kind_unseen(error);
    }
    runtime_entry_kind kind = kind_followed(opened);
    CloseHandle(opened);
    return kind;
}

int runtime_is_real_file(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    DWORD attributes = wide == NULL ? INVALID_FILE_ATTRIBUTES : spisor_windows_attributes(wide);
    spisor_memory_release(wide);
    return attributes != INVALID_FILE_ATTRIBUTES && spisor_is_real_file(attributes);
}

static runtime_entry_outcome unconverted(int out_of_memory) {
    return out_of_memory ? RUNTIME_ENTRY_OUT_OF_MEMORY : RUNTIME_ENTRY_FAILED;
}

#define DELETE_PENDING_STATUS ((LONG)0xC0000056L)

typedef LONG(WINAPI *nt_status_reader)(void);

static INIT_ONCE nt_status_reader_once = INIT_ONCE_STATIC_INIT;
static nt_status_reader resolved_nt_status_reader = NULL;

static BOOL CALLBACK resolve_nt_status_reader(PINIT_ONCE once, PVOID unused, PVOID *unused_context) {
    (void)once;
    (void)unused;
    (void)unused_context;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    resolved_nt_status_reader =
        ntdll == NULL ? NULL : (nt_status_reader)(void *)GetProcAddress(ntdll, "RtlGetLastNtStatus");
    return TRUE;
}

/** @implNote Resolved before the call whose status it reads, since resolving afterwards could overwrite it. */
static nt_status_reader nt_status_reader_of_process(void) {
    InitOnceExecuteOnce(&nt_status_reader_once, resolve_nt_status_reader, NULL, NULL);
    return resolved_nt_status_reader;
}

/**
 * Whether a create that failed met a file deleted while something still holds it open: its name stands until
 * the last handle closes, and Win32 reports that only as access denied.
 */
static int met_a_file_being_deleted(DWORD error, LONG status) {
    return error == ERROR_ACCESS_DENIED && status == DELETE_PENDING_STATUS;
}

/** @implNote CREATE_NEW alone follows a dangling link and creates its target; the flag makes the link itself stand. */
runtime_entry_outcome runtime_create_new_file(const char *path, const uint8_t *bytes, size_t length, int executable) {
    (void)executable;
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return unconverted(out_of_memory);
    }
    nt_status_reader reader = nt_status_reader_of_process();
    HANDLE handle = CreateFileW(wide, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        LONG status = reader == NULL ? 0 : reader();
        spisor_memory_release(wide);
        int exists = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ||
                     met_a_file_being_deleted(error, status);
        return exists ? RUNTIME_ENTRY_EXISTS : RUNTIME_ENTRY_FAILED;
    }
    int written = spisor_write_all(handle, bytes, length);
    int closed = CloseHandle(handle) != 0;
    if (!written || !closed) {
        DeleteFileW(wide);
    }
    spisor_memory_release(wide);
    return written && closed ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

runtime_entry_outcome runtime_create_file_like(const char *path, const uint8_t *bytes, size_t length,
                                               const char *like) {
    (void)like;
    return runtime_create_new_file(path, bytes, length, 0);
}

int runtime_set_executable(const char *path, int executable) {
    (void)path;
    (void)executable;
    return 1;
}

runtime_entry_outcome runtime_create_directory(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return unconverted(out_of_memory);
    }
    int created = CreateDirectoryW(wide, NULL) != 0;
    DWORD attributes = GetFileAttributesW(wide);
    spisor_memory_release(wide);
    int is_directory = attributes != INVALID_FILE_ATTRIBUTES && spisor_is_real_directory(attributes);
    return created || is_directory ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

static runtime_entry_outcome remove_file_entry_at(const wchar_t *wide) {
    DWORD attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return is_missing_error(GetLastError()) ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
    }
    if (spisor_is_reparse_point(attributes)) {
        return delete_link_at(wide, (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) ? RUNTIME_ENTRY_DONE
                                                                                   : RUNTIME_ENTRY_FAILED;
    }
    if (spisor_is_real_directory(attributes)) {
        return RUNTIME_ENTRY_KEPT;
    }
    return delete_file_at(wide) ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

runtime_entry_outcome runtime_remove_file_entry(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return unconverted(out_of_memory);
    }
    runtime_entry_outcome outcome = remove_file_entry_at(wide);
    spisor_memory_release(wide);
    return outcome;
}

/** wide is NULL for a path Windows has no form of, at which nothing can stand. */
struct runtime_file_removal {
    wchar_t *wide;
};

runtime_file_removal *runtime_prepare_file_removal(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    runtime_file_removal *removal = out_of_memory ? NULL : spisor_memory_allocate(sizeof *removal);
    if (removal == NULL) {
        spisor_memory_release(wide);
        return NULL;
    }
    removal->wide = wide;
    return removal;
}

runtime_entry_outcome runtime_carry_out_file_removal(const runtime_file_removal *removal) {
    return removal->wide == NULL ? RUNTIME_ENTRY_FAILED : remove_file_entry_at(removal->wide);
}

void runtime_free_file_removal(runtime_file_removal *removal) {
    if (removal != NULL) {
        spisor_memory_release(removal->wide);
        spisor_memory_release(removal);
    }
}

static runtime_entry_outcome remove_empty_directory_at(const wchar_t *wide) {
    DWORD attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return is_missing_error(GetLastError()) ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
    }
    if (!spisor_is_real_directory(attributes)) {
        return RUNTIME_ENTRY_KEPT;
    }
    if (RemoveDirectoryW(wide)) {
        return RUNTIME_ENTRY_DONE;
    }
    return GetLastError() == ERROR_DIR_NOT_EMPTY ? RUNTIME_ENTRY_KEPT : RUNTIME_ENTRY_FAILED;
}

runtime_entry_outcome runtime_remove_empty_directory(const char *path) {
    int out_of_memory;
    wchar_t *wide = wide_of(path, &out_of_memory);
    if (wide == NULL) {
        return unconverted(out_of_memory);
    }
    runtime_entry_outcome outcome = remove_empty_directory_at(wide);
    spisor_memory_release(wide);
    return outcome;
}

#else

spisor_status runtime_remove_tree(const char *path) {
    struct stat status;
    if (lstat(path, &status) != 0) {
        return errno == ENOENT || errno == ENOTDIR ? SPISOR_OK : SPISOR_REFUSED;
    }
    if (!S_ISDIR(status.st_mode)) {
        return unlink(path) == 0 ? SPISOR_OK : SPISOR_REFUSED;
    }
    spisor_status emptied = remove_children(path);
    if (emptied != SPISOR_OK) {
        return emptied;
    }
    return rmdir(path) == 0 ? SPISOR_OK : SPISOR_REFUSED;
}

static int is_missing_errno(int error) {
    return error == ENOENT || error == ENOTDIR;
}

runtime_entry_kind runtime_probe_entry(const char *path) {
    struct stat status;
    if (lstat(path, &status) != 0) {
        return is_missing_errno(errno) ? RUNTIME_ENTRY_MISSING : RUNTIME_ENTRY_UNKNOWN;
    }
    return S_ISDIR(status.st_mode) ? RUNTIME_ENTRY_DIRECTORY : RUNTIME_ENTRY_OTHER;
}

runtime_entry_kind runtime_probe_followed(const char *path) {
    struct stat status;
    if (stat(path, &status) != 0) {
        return is_missing_errno(errno) ? RUNTIME_ENTRY_MISSING : RUNTIME_ENTRY_UNKNOWN;
    }
    return S_ISDIR(status.st_mode) ? RUNTIME_ENTRY_DIRECTORY : RUNTIME_ENTRY_OTHER;
}

int runtime_is_real_file(const char *path) {
    struct stat status;
    return lstat(path, &status) == 0 && S_ISREG(status.st_mode);
}

/** Creates path as a new file of bytes, with the rights asked for as open gives them, or exactly those of exact. */
static runtime_entry_outcome create_file(const char *path, const uint8_t *bytes, size_t length, mode_t rights,
                                         const struct stat *exact) {
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL, exact != NULL ? 0600 : rights);
    if (descriptor < 0) {
        return errno == EEXIST ? RUNTIME_ENTRY_EXISTS : RUNTIME_ENTRY_FAILED;
    }
    int written = (exact == NULL || fchmod(descriptor, exact->st_mode & 07777) == 0) &&
                  spisor_write_all(descriptor, bytes, length);
    int closed = close(descriptor) == 0;
    if (!written || !closed) {
        unlink(path);
    }
    return written && closed ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

runtime_entry_outcome runtime_create_new_file(const char *path, const uint8_t *bytes, size_t length, int executable) {
    return create_file(path, bytes, length, executable ? 0777 : 0666, NULL);
}

runtime_entry_outcome runtime_create_file_like(const char *path, const uint8_t *bytes, size_t length,
                                               const char *like) {
    struct stat rights;
    return stat(like, &rights) == 0 ? create_file(path, bytes, length, 0, &rights) : RUNTIME_ENTRY_FAILED;
}

int runtime_set_executable(const char *path, int executable) {
    struct stat status;
    if (stat(path, &status) != 0) {
        return 0;
    }
    mode_t readers = (status.st_mode & 0444) >> 2;
    mode_t wanted = executable ? status.st_mode | readers | 0100 : status.st_mode & ~(mode_t)0111;
    return (status.st_mode & 0111) == (wanted & 0111) || chmod(path, wanted & 07777) == 0;
}

runtime_entry_outcome runtime_create_directory(const char *path) {
    int created = mkdir(path, 0777) == 0;
    return created || runtime_probe_entry(path) == RUNTIME_ENTRY_DIRECTORY ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

runtime_entry_outcome runtime_remove_file_entry(const char *path) {
    struct stat status;
    if (lstat(path, &status) != 0) {
        return is_missing_errno(errno) ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
    }
    if (S_ISDIR(status.st_mode)) {
        return RUNTIME_ENTRY_KEPT;
    }
    return unlink(path) == 0 ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

struct runtime_file_removal {
    char *path;
};

runtime_file_removal *runtime_prepare_file_removal(const char *path) {
    size_t size = strlen(path) + 1;
    runtime_file_removal *removal = spisor_memory_allocate(sizeof *removal);
    char *copy = removal == NULL ? NULL : spisor_memory_allocate(size);
    if (copy == NULL) {
        spisor_memory_release(removal);
        return NULL;
    }
    memcpy(copy, path, size);
    removal->path = copy;
    return removal;
}

runtime_entry_outcome runtime_carry_out_file_removal(const runtime_file_removal *removal) {
    return runtime_remove_file_entry(removal->path);
}

void runtime_free_file_removal(runtime_file_removal *removal) {
    if (removal != NULL) {
        spisor_memory_release(removal->path);
        spisor_memory_release(removal);
    }
}

runtime_entry_outcome runtime_remove_empty_directory(const char *path) {
    struct stat status;
    if (lstat(path, &status) != 0) {
        return is_missing_errno(errno) ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
    }
    if (!S_ISDIR(status.st_mode)) {
        return RUNTIME_ENTRY_KEPT;
    }
    if (rmdir(path) == 0) {
        return RUNTIME_ENTRY_DONE;
    }
    return errno == ENOTEMPTY || errno == EEXIST ? RUNTIME_ENTRY_KEPT : RUNTIME_ENTRY_FAILED;
}

#endif

static spisor_status remove_children(const char *path) {
    spisor_directory_listing listing;
    spisor_status removed = spisor_list_directory(path, &listing);
    for (size_t index = 0; removed == SPISOR_OK && index < listing.count; index++) {
        char *child = runtime_joined(path, listing.entries[index].name);
        removed = child == NULL ? SPISOR_OUT_OF_MEMORY : runtime_remove_tree(child);
        spisor_memory_release(child);
    }
    spisor_free_directory_listing(&listing);
    return removed;
}
