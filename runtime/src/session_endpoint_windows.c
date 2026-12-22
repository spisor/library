#if defined(_WIN32)
#include <windows.h>

#include <aclapi.h>
#include <stdio.h>
#include <string.h>

#include "session_endpoint.h"
#include "allocation.h"
#include "cache_refusal.h"
#include "spisor/file.h"
#include "text_copy.h"
#include "wide_path.h"

#define PIPE_PREFIX "\\\\.\\pipe\\spisor-"
#define FOLDER_FIX "remove that folder, or set SPISOR_STATE to a folder of yours on an NTFS drive, then try again"

/** The user this process runs as, freed; NULL when memory runs out or the token cannot be read. */
static TOKEN_USER *current_user(void) {
    HANDLE token = NULL;
    DWORD length = 0;
    TOKEN_USER *user = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return NULL;
    }
    GetTokenInformation(token, TokenUser, NULL, 0, &length);
    user = length == 0 ? NULL : spisor_memory_allocate(length);
    if (user != NULL && !GetTokenInformation(token, TokenUser, user, length, &length)) {
        spisor_memory_release(user);
        user = NULL;
    }
    CloseHandle(token);
    return user;
}

/** An access list granting user everything and everyone else nothing, inherited by what the folder holds; freed. */
static ACL *list_for(PSID user) {
    DWORD length = (DWORD)(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(user));
    ACL *list = spisor_memory_allocate(length);
    if (list != NULL && (!InitializeAcl(list, length, ACL_REVISION) ||
                         !AddAccessAllowedAceEx(list, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                                                FILE_ALL_ACCESS, user))) {
        spisor_memory_release(list);
        list = NULL;
    }
    return list;
}

/**
 * Whether folder's owner is user, or the administrators, who own what an elevated process of a user's makes.
 *
 * @implNote An owner may always change the access list, so a folder another user laid there first is never the user's.
 */
static int is_owned_by(HANDLE folder, PSID user) {
    PSID owner = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    int owned = GetSecurityInfo(folder, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL,
                                &descriptor) == ERROR_SUCCESS &&
                owner != NULL && (EqualSid(owner, user) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    LocalFree(descriptor);
    return owned;
}

static int is_real_folder(HANDLE folder) {
    BY_HANDLE_FILE_INFORMATION found;
    return GetFileInformationByHandle(folder, &found) && (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

static int keeps_access_lists(HANDLE folder) {
    DWORD flags = 0;
    return GetVolumeInformationByHandleW(folder, NULL, 0, NULL, NULL, &flags, NULL, 0) &&
           (flags & FILE_PERSISTENT_ACLS) != 0;
}

/** Gives the folder at wide its user's access list: OK, REFUSED when it cannot be the user's, or OUT_OF_MEMORY. */
static spisor_status close_to_others(const wchar_t *wide) {
    HANDLE folder = CreateFileW(wide, READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (folder == INVALID_HANDLE_VALUE) {
        return SPISOR_REFUSED;
    }
    TOKEN_USER *user = current_user();
    ACL *list = user == NULL ? NULL : list_for(user->User.Sid);
    spisor_status status = list == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    if (list != NULL && is_real_folder(folder) && keeps_access_lists(folder) && is_owned_by(folder, user->User.Sid) &&
        SetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL,
                        NULL, list, NULL) == ERROR_SUCCESS) {
        status = SPISOR_OK;
    }
    spisor_memory_release(list);
    spisor_memory_release(user);
    CloseHandle(folder);
    return status;
}

int runtime_make_users_folder(const char *folder, cJSON **refusal) {
    spisor_status made = spisor_make_directories(folder);
    wchar_t *wide = made == SPISOR_OK ? spisor_wide_path(folder) : NULL;
    if (made == SPISOR_OK) {
        made = wide == NULL ? SPISOR_OUT_OF_MEMORY : close_to_others(wide);
    }
    spisor_memory_release(wide);
    if (made == SPISOR_REFUSED) {
        const char *parts[2] = {"the folder the session's secret is kept in cannot be made one only you can open: ",
                                folder};
        *refusal = runtime_cache_refusal(parts, 2, FOLDER_FIX);
    }
    return made == SPISOR_OK;
}

char *runtime_new_endpoint_within(const char *folder, const cJSON *environment, const char *name, size_t longest,
                                  cJSON **refusal) {
    char endpoint[sizeof PIPE_PREFIX + RUNTIME_ENDPOINT_NAME_LENGTH];
    (void)folder;
    (void)environment;
    (void)longest;
    (void)refusal;
    snprintf(endpoint, sizeof endpoint, PIPE_PREFIX "%s", name);
    return spisor_copy_text(endpoint);
}

char *runtime_new_endpoint(const char *folder, const cJSON *environment, const char *name, cJSON **refusal) {
    return runtime_new_endpoint_within(folder, environment, name, 0, refusal);
}

int runtime_is_endpoint_open(const char *endpoint) {
    wchar_t *wide = spisor_wide_path(endpoint);
    int open = wide == NULL || WaitNamedPipeW(wide, 1) || GetLastError() != ERROR_FILE_NOT_FOUND;
    spisor_memory_release(wide);
    return open;
}

void runtime_remove_endpoint(const char *endpoint) {
    (void)endpoint;
}
#else
typedef int runtime_session_endpoint_windows_is_windows_only;
#endif
