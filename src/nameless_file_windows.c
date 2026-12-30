#include "nameless_file.h"

#include <windows.h>

#include "allocation.h"

#define SHARED (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static HANDLE open_shared(const wchar_t *path, DWORD access, DWORD flags, int is_inherited) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, is_inherited};
    HANDLE file = CreateFileW(path, access, SHARED, &inherited, OPEN_EXISTING, flags, NULL);
    return file == INVALID_HANDLE_VALUE ? NULL : file;
}

/** @implNote The system deletes the file once each copy of the handle that asked for it is closed, a child's too. */
static int open_ends(const wchar_t *path, HANDLE *write_end, HANDLE *read_end) {
    *write_end = open_shared(path, GENERIC_WRITE | DELETE, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, 1);
    if (*write_end == NULL) {
        DWORD error = GetLastError();
        DeleteFileW(path);
        SetLastError(error);
        return 0;
    }
    *read_end = open_shared(path, GENERIC_READ, FILE_ATTRIBUTE_NORMAL, 0);
    return *read_end != NULL;
}

char *spisor_nameless_file_folder(void) {
    wchar_t folder[MAX_PATH + 1] = L"";
    GetTempPathW(MAX_PATH + 1, folder);
    int bytes = WideCharToMultiByte(CP_UTF8, 0, folder, -1, NULL, 0, NULL, NULL);
    char *text = spisor_memory_allocate((size_t)bytes);
    if (text != NULL) {
        WideCharToMultiByte(CP_UTF8, 0, folder, -1, text, bytes, NULL, NULL);
    }
    return text;
}

int spisor_is_nameless_file_refused_by_folder(unsigned long error) {
    return error != ERROR_NOT_ENOUGH_MEMORY && error != ERROR_OUTOFMEMORY && error != ERROR_TOO_MANY_OPEN_FILES;
}

int spisor_open_nameless_file(spisor_stream *write_end, spisor_stream *read_end, unsigned long *error) {
    wchar_t folder[MAX_PATH + 1];
    wchar_t path[MAX_PATH + 1];
    *write_end = NULL;
    *read_end = NULL;
    DWORD length = GetTempPathW(MAX_PATH + 1, folder);
    int is_open = length > 0 && length <= MAX_PATH && GetTempFileNameW(folder, L"spi", 0, path) != 0 &&
                  open_ends(path, write_end, read_end);
    *error = is_open ? ERROR_SUCCESS : length > MAX_PATH ? ERROR_FILENAME_EXCED_RANGE : GetLastError();
    if (!is_open && *write_end != NULL) {
        CloseHandle(*write_end);
        *write_end = NULL;
    }
    return is_open;
}

uint64_t spisor_nameless_file_bytes(spisor_stream read_end) {
    LARGE_INTEGER bytes;
    return GetFileSizeEx(read_end, &bytes) ? (uint64_t)bytes.QuadPart : 0;
}
