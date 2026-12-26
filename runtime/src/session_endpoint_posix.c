#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L

#include "session_endpoint.h"
#include "allocation.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "refusal_json.h"
#include "host_path.h"
#include "spisor/file.h"
#include "text_copy.h"
#include "environment_names.h"

#define SOCKET_NAME_LENGTH 16
#define SOCKET_SUFFIX ".sock"
#define LOCK_SUFFIX ".lock"
#define TEMPORARY_FOLDER "/tmp"
#define FOLDER_FIX "remove that folder, or make it one only you can open, then try again"
/** @implNote In a temporary folder everyone may write to, only the owner of a folder may remove it. */
#define SHORT_FOLDER_FIX                                                                                        \
    "set XDG_RUNTIME_DIR to a folder only you can open, or, when that folder is yours, remove it, then try again"

static int is_private_folder(const char *folder) {
    struct stat found;
    return lstat(folder, &found) == 0 && S_ISDIR(found.st_mode) && found.st_uid == geteuid() &&
           (found.st_mode & 077) == 0;
}

static cJSON *folder_refusal(const char *folder, const char *fix) {
    const char *parts[2] = {"the folder the session's layers meet in is not one only you can open: ", folder};
    return spisor_refusal_json(parts, 2, fix);
}

/** Takes from everyone else what the user's own folder grants them; one that is a link or another's is left. */
static void close_to_others(const char *folder) {
    struct stat found;
    if (lstat(folder, &found) == 0 && S_ISDIR(found.st_mode) && found.st_uid == geteuid() && (found.st_mode & 077) != 0) {
        chmod(folder, 0700);
    }
}

int runtime_make_users_folder(const char *folder, cJSON **refusal) {
    spisor_status made = spisor_make_directories(folder);
    if (made == SPISOR_OK) {
        close_to_others(folder);
    }
    if (made != SPISOR_OUT_OF_MEMORY && !is_private_folder(folder)) {
        *refusal = folder_refusal(folder, FOLDER_FIX);
        return 0;
    }
    return made != SPISOR_OUT_OF_MEMORY;
}

/**
 * Makes folder, in a folder other users may write to, as the user's alone.
 *
 * @implNote One that stands there is taken only as it should be and never mended, since whoever made it otherwise may
 * hold it open.
 */
static int make_short_folder(const char *folder, cJSON **refusal) {
    (void)mkdir(folder, 0700);
    if (!is_private_folder(folder)) {
        *refusal = folder_refusal(folder, SHORT_FOLDER_FIX);
        return 0;
    }
    return 1;
}

static char *socket_in(const char *folder, const char *name) {
    char file[SOCKET_NAME_LENGTH + sizeof SOCKET_SUFFIX];
    snprintf(file, sizeof file, "%.*s" SOCKET_SUFFIX, SOCKET_NAME_LENGTH, name);
    return runtime_joined(folder, file);
}

/** The folder of the system's temporary one that is the user's; the fallback where TMPDIR itself is too long. */
static char *temporary_folder(const cJSON *environment, size_t longest) {
    char own[64];
    const char *named = spisor_environment_variable(environment, "TMPDIR", 0);
    snprintf(own, sizeof own, "spisor-%lu", (unsigned long)geteuid());
    int fits = named != NULL && named[0] == '/' &&
               strlen(named) + strlen(own) + SOCKET_NAME_LENGTH + sizeof "//" SOCKET_SUFFIX <= longest;
    return runtime_joined(fits ? named : TEMPORARY_FOLDER, own);
}

/** The short folder a socket too long for the state folder goes in, not yet made; NULL when memory runs out. */
static char *short_folder(const cJSON *environment, size_t longest) {
    const char *named = spisor_environment_variable(environment, "XDG_RUNTIME_DIR", 0);
    return named != NULL && named[0] == '/' && is_private_folder(named) ? runtime_joined(named, "spisor")
                                                                       : temporary_folder(environment, longest);
}

static cJSON *length_refusal(const char *endpoint, size_t longest) {
    char limit[96];
    snprintf(limit, sizeof limit, " is longer than the %u bytes this system's socket address holds", (unsigned)longest);
    const char *parts[3] = {"the session's socket path ", endpoint, limit};
    return spisor_refusal_json(parts, 3, "set XDG_RUNTIME_DIR to a shorter folder only you can open, then try again");
}

char *runtime_new_endpoint_within(const char *folder, const cJSON *environment, const char *name, size_t longest,
                                  cJSON **refusal) {
    char *endpoint = socket_in(folder, name);
    if (endpoint == NULL || strlen(endpoint) <= longest) {
        return endpoint;
    }
    char *shorter = short_folder(environment, longest);
    int made = shorter != NULL && make_short_folder(shorter, refusal);
    spisor_memory_release(endpoint);
    endpoint = made ? socket_in(shorter, name) : NULL;
    if (endpoint != NULL && strlen(endpoint) > longest) {
        *refusal = length_refusal(endpoint, longest);
        spisor_memory_release(endpoint);
        endpoint = NULL;
    }
    spisor_memory_release(shorter);
    return endpoint;
}

char *runtime_new_endpoint(const char *folder, const cJSON *environment, const char *name, cJSON **refusal) {
    return runtime_new_endpoint_within(folder, environment, name, sizeof(((struct sockaddr_un *)0)->sun_path) - 1,
                                       refusal);
}

int runtime_is_endpoint_open(const char *endpoint) {
    struct stat found;
    return lstat(endpoint, &found) == 0 && S_ISSOCK(found.st_mode);
}

/** Whether endpoint is named as socket_in names one; its folder's length in *folder_length. */
static int is_socket_name(const char *endpoint, size_t *folder_length) {
    const char *slash = strrchr(endpoint, '/');
    const char *file = slash == NULL ? "" : slash + 1;
    *folder_length = slash == NULL ? 0 : (size_t)(slash - endpoint);
    return strspn(file, "0123456789abcdef") == SOCKET_NAME_LENGTH &&
           strcmp(file + SOCKET_NAME_LENGTH, SOCKET_SUFFIX) == 0;
}

void runtime_remove_endpoint(const char *endpoint) {
    char path[4096];
    size_t folder_length = 0;
    if (!is_socket_name(endpoint, &folder_length) || strlen(endpoint) + sizeof LOCK_SUFFIX > sizeof path) {
        return;
    }
    snprintf(path, sizeof path, "%.*s", (int)folder_length, endpoint);
    if (is_private_folder(path)) {
        unlink(endpoint);
        snprintf(path, sizeof path, "%s" LOCK_SUFFIX, endpoint);
        unlink(path);
    }
}
#else
typedef int runtime_session_endpoint_posix_is_posix_only;
#endif
