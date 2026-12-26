#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "commands.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include "changes.h"
#include "definition_support.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "file_stream.h"
#include "hosts_lock.h"
#include "json_service.h"
#include "paths.h"
#include "places.h"
#include "registry.h"
#include "same_place.h"
#include "shim_format.h"
#include "spisor/file.h"
#include "spisor/path.h"
#include "json_members.h"
#include "host_path.h"
#include "text_copy.h"
#include "environment_names.h"

#define COMMAND_NAME_LIMIT 64
#define ASIDE_SUFFIX ".before-spisor"
/** What a dash and the number of a later file kept aside take. */
#define ASIDE_NUMBER_SIZE 12
#define REGISTRATION_SUFFIX ".json"
#define REGISTRATION_SUFFIX_LENGTH 5
#define DEFAULT_PATH_EXTENSIONS ".COM;.EXE;.BAT;.CMD"
/** What PowerShell runs by its bare name before anything PATHEXT lists, which PATHEXT itself never names. */
#define POWERSHELL_EXTENSION ".PS1"

#if defined(_WIN32)
#define PATH_LIST_SEPARATOR ';'
#define SHIM_FILE_COUNT 2
#define LAUNCHER_FILE_NAME L"runtime-launcher.exe"
#else
#define PATH_LIST_SEPARATOR ':'
#define SHIM_FILE_COUNT 1
#endif

typedef struct command_call {
    const char *state;
    const char *host;
    const runtime_command_request *request;
    char *shims;
    cJSON *registration;
    char name[RUNTIME_COMMAND_NAME_SIZE];
    int answers_name;
    char reason[1400];
    const char *fix;
    spisor_status failure;
    runtime_changes_journal journal;
    int committed;
} command_call;

typedef int (*command_step)(command_call *call);

static int refuse(command_call *call, const char *fix, const char *format, const char *subject) {
    snprintf(call->reason, sizeof call->reason, format, subject);
    call->fix = fix;
    call->failure = SPISOR_REFUSED;
    return 0;
}

/** As refuse, for a call that is the caller's mistake rather than refused for what the machine holds. */
static int refuse_malformed(command_call *call, const char *fix, const char *format, const char *subject) {
    refuse(call, fix, format, subject);
    call->failure = SPISOR_MALFORMED;
    return 0;
}

static int out_of_memory(command_call *call) {
    refuse(call, "try again", "%s", "memory ran out");
    call->failure = SPISOR_OUT_OF_MEMORY;
    return 0;
}

static char folded(char character) {
    return RUNTIME_HOST_IS_WINDOWS && character >= 'A' && character <= 'Z' ? (char)(character - 'A' + 'a') : character;
}

/** Whether two command names are one: equal, ignoring ASCII case on Windows, where file names do. */
static int names_equal(const char *left, const char *right) {
    if (left == NULL || right == NULL) {
        return 0;
    }
    while (*left != '\0' && folded(*left) == folded(*right)) {
        left++;
        right++;
    }
    return folded(*left) == folded(*right);
}

static int is_name_character(char character, int first) {
    int alphanumeric = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                       (character >= '0' && character <= '9');
    return alphanumeric || (!first && (character == '-' || character == '_' || character == '.'));
}

/** A name that is one portable file name on every OS: a letter or digit, then letters, digits, - _ or . */
static int is_command_name(const char *name) {
    size_t length = name == NULL ? 0 : strlen(name);
    if (length == 0 || length > COMMAND_NAME_LIMIT) {
        return 0;
    }
    for (size_t index = 0; index < length; index++) {
        if (!is_name_character(name[index], index == 0)) {
            return 0;
        }
    }
    return 1;
}

static const char *target_defect(const char *target) {
    if (target == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, target)) {
        return "the command's target must be an absolute path";
    }
    if (strpbrk(target, "\r\n") != NULL) {
        return "the command's target holds a line break";
    }
    return NULL;
}

/** NULL when arguments is absent or an array of strings with no line break, else what is wrong with it. */
static const char *arguments_defect(const cJSON *arguments) {
    if (arguments == NULL) {
        return NULL;
    }
    if (!cJSON_IsArray(arguments)) {
        return "the command's arguments must be an array of strings";
    }
    const cJSON *argument;
    cJSON_ArrayForEach(argument, arguments) {
        if (!cJSON_IsString(argument)) {
            return "the command's arguments must be an array of strings";
        }
        if (strpbrk(argument->valuestring, "\r\n") != NULL) {
            return "an argument of the command holds a line break";
        }
    }
    return NULL;
}

static cJSON *change_of(const char *kind, const char *member, const char *value) {
    cJSON *change = cJSON_CreateObject();
    if (change == NULL || cJSON_AddStringToObject(change, "kind", kind) == NULL ||
        cJSON_AddStringToObject(change, member, value) == NULL) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}

/**
 * The index-th file of the shim of name: on Windows <name>.exe, the launcher, then <name>.shim, the
 * target it runs; on POSIX the one script <name>.
 */
static char *shim_file(const char *shims, const char *name, size_t index) {
    char file_name[RUNTIME_COMMAND_NAME_SIZE + 8];
    if (RUNTIME_HOST_IS_WINDOWS) {
        snprintf(file_name, sizeof file_name, index == 0 ? "%s.exe" : "%s.shim", name);
    } else {
        snprintf(file_name, sizeof file_name, "%s", name);
    }
    return runtime_joined(shims, file_name);
}

#if defined(_WIN32)
static char *utf8_of(const wchar_t *wide) {
    int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    char *text = size > 0 ? spisor_memory_allocate((size_t)size) : NULL;
    if (text != NULL && WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, size, NULL, NULL) != size) {
        spisor_memory_release(text);
        text = NULL;
    }
    return text;
}

/**
 * The launcher every Windows shim is a copy of, runtime-launcher.exe in the directory of the module
 * holding this code: runtime.dll, or a test executable that links the runtime objects.
 *
 * @implNote Found beside the library rather than passed by the caller because the launcher is built
 * and shipped with the library, so the library is the one thing that knows where it is; a passed path
 * would make every host carry the location of a build artefact. This reads the module's own location,
 * never the user's environment.
 */
static wchar_t *module_path(HMODULE module, size_t *capacity) {
    for (*capacity = MAX_PATH; *capacity <= 32768; *capacity *= 2) {
        wchar_t *path = spisor_memory_allocate(*capacity * sizeof(wchar_t));
        DWORD length = path == NULL ? 0 : GetModuleFileNameW(module, path, (DWORD)*capacity);
        if (length > 0 && length < *capacity) {
            return path;
        }
        spisor_memory_release(path);
        if (length == 0) {
            return NULL;
        }
    }
    return NULL;
}

static char *launcher_path(void) {
    HMODULE module = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(void *)launcher_path, &module)) {
        return NULL;
    }
    size_t capacity = 0;
    wchar_t *path = module_path(module, &capacity);
    wchar_t *slash = path == NULL ? NULL : wcsrchr(path, L'\\');
    size_t name_offset = slash == NULL ? 0 : (size_t)(slash + 1 - path);
    size_t needed = name_offset + wcslen(LAUNCHER_FILE_NAME) + 1;
    size_t launcher_capacity = needed > capacity ? needed : capacity;
    wchar_t *launcher = slash == NULL ? NULL : spisor_memory_reallocate(path, launcher_capacity * sizeof(wchar_t));
    if (launcher == NULL) {
        spisor_memory_release(path);
        return NULL;
    }
    wcscpy_s(launcher + name_offset, needed - name_offset, LAUNCHER_FILE_NAME);
    char *text = utf8_of(launcher);
    spisor_memory_release(launcher);
    return text;
}

static char *backslashed(const char *path) {
    size_t length = strlen(path);
    char *copy = spisor_memory_allocate(length + 1);
    if (copy != NULL) {
        for (size_t index = 0; index <= length; index++) {
            copy[index] = path[index] == '/' ? '\\' : path[index];
        }
    }
    return copy;
}

static size_t append_line(char *content, size_t used, const char *line) {
    size_t length = strlen(line);
    memcpy(content + used, line, length);
    content[used + length] = '\n';
    return used + length + 1;
}

/** The .shim file: the format line, the target with backslashes, then each fixed argument, one per line. */
static char *shim_text(const char *target, const cJSON *arguments) {
    size_t size = strlen(RUNTIME_SHIM_FORMAT) + strlen(target) + 3;
    const cJSON *argument;
    cJSON_ArrayForEach(argument, arguments) {
        size += strlen(argument->valuestring) + 1;
    }
    char *content = spisor_memory_allocate(size);
    char *windows_target = backslashed(target);
    if (content == NULL || windows_target == NULL) {
        spisor_memory_release(content);
        spisor_memory_release(windows_target);
        return NULL;
    }
    size_t used = append_line(content, 0, RUNTIME_SHIM_FORMAT);
    used = append_line(content, used, windows_target);
    cJSON_ArrayForEach(argument, arguments) {
        used = append_line(content, used, argument->valuestring);
    }
    content[used] = '\0';
    spisor_memory_release(windows_target);
    return content;
}

static cJSON *shim_change(const char *path, size_t index, const runtime_command_request *request) {
    const char *target = request->target;
    const cJSON *arguments = request->arguments;
    cJSON *change = path == NULL ? NULL : change_of("file", "path", path);
    char *launcher = index != 0                  ? NULL
                     : request->launcher != NULL ? spisor_copy_text(request->launcher)
                                                 : launcher_path();
    char *content = index == 0 ? NULL : shim_text(target, arguments);
    int complete = change != NULL &&
                   (index == 0 ? launcher != NULL && cJSON_AddStringToObject(change, "source", launcher) != NULL
                               : content != NULL && cJSON_AddStringToObject(change, "content", content) != NULL) &&
                   cJSON_AddTrueToObject(change, "executable") != NULL;
    spisor_memory_release(launcher);
    spisor_memory_release(content);
    if (!complete) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}
#else
static size_t quoted_size(const char *word) {
    size_t size = strlen(word) + 3;
    for (const char *cursor = word; *cursor != '\0'; cursor++) {
        size += *cursor == '\'' ? 3 : 0;
    }
    return size;
}

/** Appends word single-quoted and preceded by a space; a ' in it is written as '\''. */
static size_t append_quoted(char *content, size_t used, const char *word) {
    content[used++] = ' ';
    content[used++] = '\'';
    for (const char *cursor = word; *cursor != '\0'; cursor++) {
        if (*cursor == '\'') {
            memcpy(content + used, "'\\''", 4);
            used += 4;
        } else {
            content[used++] = *cursor;
        }
    }
    content[used++] = '\'';
    return used;
}

/** An sh script that execs target and each fixed argument, every one single-quoted, then "$@". */
static char *shim_content(const char *target, const cJSON *arguments) {
    static const char opening[] = "#!/bin/sh\nexec";
    static const char closing[] = " \"$@\"\n";
    size_t size = sizeof opening + sizeof closing + quoted_size(target);
    const cJSON *argument;
    cJSON_ArrayForEach(argument, arguments) {
        size += quoted_size(argument->valuestring);
    }
    char *content = spisor_memory_allocate(size);
    if (content == NULL) {
        return NULL;
    }
    memcpy(content, opening, sizeof opening - 1);
    size_t used = append_quoted(content, sizeof opening - 1, target);
    cJSON_ArrayForEach(argument, arguments) {
        used = append_quoted(content, used, argument->valuestring);
    }
    memcpy(content + used, closing, sizeof closing);
    return content;
}

static cJSON *shim_change(const char *path, size_t index, const runtime_command_request *request) {
    const char *target = request->target;
    const cJSON *arguments = request->arguments;
    (void)index;
    cJSON *change = path == NULL ? NULL : change_of("file", "path", path);
    char *content = shim_content(target, arguments);
    int complete = change != NULL && content != NULL &&
                   cJSON_AddStringToObject(change, "content", content) != NULL &&
                   cJSON_AddTrueToObject(change, "executable") != NULL;
    spisor_memory_release(content);
    if (!complete) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}
#endif

static const char *environment_value(const cJSON *environment, const char *name) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, environment) {
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, entry->string, name) && cJSON_IsString(entry)) {
            return entry->valuestring;
        }
    }
    return NULL;
}

#if defined(_WIN32)
static int is_file_entry(const char *path, int *out_of_memory) {
    runtime_entry_kind found = path == NULL ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : runtime_probe_entry(path);
    *out_of_memory = found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY;
    return found == RUNTIME_ENTRY_OTHER || found == RUNTIME_ENTRY_UNKNOWN;
}

static int ends_with_extension(const char *name, const char *extension, size_t extension_length) {
    size_t length = strlen(name);
    if (extension_length == 0 || length <= extension_length) {
        return 0;
    }
    for (size_t index = 0; index < extension_length; index++) {
        if (folded(name[length - extension_length + index]) != folded(extension[index])) {
            return 0;
        }
    }
    return 1;
}

/**
 * The file name with the first `length` characters of extension in directory; NULL when there is none.
 *
 * @implNote The extension is written small, as files have it: PATHEXT lists them large, and the user is told this path.
 */
static char *extension_file(const char *directory, const char *name, const char *extension, size_t length,
                            int *out_of_memory) {
    char file_name[RUNTIME_COMMAND_NAME_SIZE + 64];
    *out_of_memory = 0;
    if (length > 32) {
        return NULL;
    }
    snprintf(file_name, sizeof file_name, "%s%.*s", name, (int)length, extension);
    for (char *letter = file_name + strlen(name); *letter != '\0'; letter++) {
        *letter = folded(*letter);
    }
    char *path = runtime_joined(directory, file_name);
    if (is_file_entry(path, out_of_memory)) {
        return path;
    }
    spisor_memory_release(path);
    return NULL;
}

/** Adds the file extension_file finds to files; 0 when memory runs out. */
static int add_extension_file(cJSON *files, const char *directory, const char *name, const char *extension,
                              size_t length) {
    int out_of_memory = 0;
    char *path = extension_file(directory, name, extension, length, &out_of_memory);
    int added = !out_of_memory && (path == NULL || cJSON_AddItemToArray(files, cJSON_CreateString(path)));
    spisor_memory_release(path);
    return added;
}

/**
 * Adds every file in directory that name starts, the one cmd runs first; 0 when memory runs out.
 *
 * @implNote A program beside files with an extension often keeps one without, which a POSIX shell on Windows starts, so
 * that one counts beside them and never alone.
 */
static int add_files_in(cJSON *files, const char *directory, const char *name, const char *extensions) {
    int before = cJSON_GetArraySize(files);
    int is_whole = 0;
    int added = 1;
    const char *start = extensions;
    while (added && *start != '\0') {
        const char *end = strchr(start, ';');
        size_t length = end == NULL ? strlen(start) : (size_t)(end - start);
        added = length == 0 || add_extension_file(files, directory, name, start, length);
        is_whole |= ends_with_extension(name, start, length);
        start = end == NULL ? start + length : end + 1;
    }
    if (added && !is_whole) {
        added = add_extension_file(files, directory, name, POWERSHELL_EXTENSION, sizeof POWERSHELL_EXTENSION - 1);
    }
    return added && (is_whole || cJSON_GetArraySize(files) > before ? add_extension_file(files, directory, name, "", 0) : 1);
}
#else
/** Adds the executable name of directory; 0 when memory runs out. */
static int add_files_in(cJSON *files, const char *directory, const char *name, const char *extensions) {
    (void)extensions;
    char *path = runtime_joined(directory, name);
    struct stat status;
    int is_program = path != NULL && stat(path, &status) == 0 && S_ISREG(status.st_mode) &&
                     (status.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
    int added = path != NULL && (!is_program || cJSON_AddItemToArray(files, cJSON_CreateString(path)));
    spisor_memory_release(path);
    return added;
}
#endif

/**
 * One PATH entry, its surrounding quotes dropped on Windows; NULL when it is empty or not absolute, or with
 * *out_of_memory set to 1 when memory ran out.
 */
static char *path_directory(const char *start, size_t length, int *out_of_memory) {
    if (RUNTIME_HOST_IS_WINDOWS && length >= 2 && start[0] == '"' && start[length - 1] == '"') {
        start++;
        length -= 2;
    }
    char *directory = spisor_memory_allocate(length + 1);
    *out_of_memory = directory == NULL;
    if (directory == NULL) {
        return NULL;
    }
    memcpy(directory, start, length);
    directory[length] = '\0';
    if (length == 0 || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, directory)) {
        spisor_memory_release(directory);
        return NULL;
    }
    return directory;
}

/** Whether directory is one of folders; -1 when memory runs out. */
static int is_listed(const cJSON *folders, const char *directory) {
    const cJSON *folder;
    cJSON_ArrayForEach(folder, folders) {
        int same = runtime_is_same_place(folder->valuestring, directory);
        if (same != 0) {
            return same;
        }
    }
    return 0;
}

/** Adds what add_files_in finds in directory, which joins folders for it, unless it is one of them; 0 out of memory. */
static int add_files_once(cJSON *files, cJSON *folders, const char *directory, const char *name,
                          const char *extensions) {
    int before = cJSON_GetArraySize(files);
    int listed = is_listed(folders, directory);
    return listed == 1 || (listed == 0 && add_files_in(files, directory, name, extensions) &&
                           (cJSON_GetArraySize(files) == before ||
                            cJSON_AddItemToArray(folders, cJSON_CreateString(directory))));
}

/**
 * The files on the PATH that start name, each once however often its folder is named, those that come before the shims'
 * folder alone when is_ahead; NULL out of memory.
 */
static cJSON *files_on_path(const cJSON *environment, const char *shims, const char *name, int is_ahead) {
    const char *search = environment_value(environment, "PATH");
    const char *extensions = environment_value(environment, "PATHEXT");
    extensions = extensions == NULL || extensions[0] == '\0' ? DEFAULT_PATH_EXTENSIONS : extensions;
    cJSON *files = cJSON_CreateArray();
    cJSON *folders = cJSON_CreateArray();
    int out_of_memory = files == NULL || folders == NULL;
    int is_over = 0;
    const char *start = search == NULL ? "" : search;
    while (!is_over && !out_of_memory && *start != '\0') {
        const char *end = strchr(start, PATH_LIST_SEPARATOR);
        size_t length = end == NULL ? strlen(start) : (size_t)(end - start);
        char *directory = path_directory(start, length, &out_of_memory);
        int is_shims = directory == NULL ? 0 : runtime_is_same_place(directory, shims);
        is_over = is_shims == 1 && is_ahead;
        if (directory != NULL && is_shims != 1) {
            out_of_memory = is_shims < 0 || !add_files_once(files, folders, directory, name, extensions);
        }
        spisor_memory_release(directory);
        start = end == NULL ? start + length : end + 1;
    }
    cJSON_Delete(folders);
    if (out_of_memory) {
        cJSON_Delete(files);
        return NULL;
    }
    return files;
}

char *runtime_command_holder_on_path(const cJSON *environment, const char *shims, const char *name,
                                     int *out_of_memory) {
    cJSON *files = files_on_path(environment, shims, name, 0);
    const char *first = files == NULL || files->child == NULL ? NULL : files->child->valuestring;
    char *holder = first == NULL ? NULL : spisor_memory_allocate(strlen(first) + 1);
    if (holder != NULL) {
        strcpy(holder, first);
    }
    *out_of_memory = files == NULL || (first != NULL && holder == NULL);
    cJSON_Delete(files);
    return holder;
}

cJSON *runtime_command_files_ahead(const cJSON *environment, const char *shims, const char *name) {
    return RUNTIME_HOST_IS_WINDOWS ? files_on_path(environment, shims, name, 1) : cJSON_CreateArray();
}

static cJSON *commands_of(const cJSON *registration) {
    return cJSON_GetObjectItemCaseSensitive(registration, "commands");
}

static int is_active(const cJSON *entry) {
    const char *state = runtime_json_text(entry, "state");
    return state != NULL && strcmp(state, "active") == 0;
}

static cJSON *active_named(const cJSON *registration, const char *name) {
    cJSON *entry;
    cJSON_ArrayForEach(entry, commands_of(registration)) {
        if (is_active(entry) && names_equal(runtime_json_text(entry, "name"), name)) {
            return entry;
        }
    }
    return NULL;
}

static int active_count(const cJSON *registration) {
    int count = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, commands_of(registration)) {
        count += is_active(entry);
    }
    return count;
}

/** The entry for requested, an active one first; NULL when the host never asked for it. */
static cJSON *entry_for_requested(const cJSON *registration, const char *requested) {
    cJSON *deleted = NULL;
    cJSON *entry;
    cJSON_ArrayForEach(entry, commands_of(registration)) {
        if (!names_equal(runtime_json_text(entry, "requested"), requested)) {
            continue;
        }
        if (is_active(entry)) {
            return entry;
        }
        deleted = deleted == NULL ? entry : deleted;
    }
    return deleted;
}

static int is_registration_file(const spisor_directory_entry *entry) {
    size_t length = strlen(entry->name);
    return !entry->is_directory && length > REGISTRATION_SUFFIX_LENGTH &&
           strcmp(entry->name + length - REGISTRATION_SUFFIX_LENGTH, REGISTRATION_SUFFIX) == 0;
}

typedef enum name_hold { NAME_FREE, NAME_HELD, NAME_HOLD_OUT_OF_MEMORY } name_hold;

/** Loads the registration file_name in state/hosts holds; ABSENT for a name no host id can have. */
static runtime_registry_answer load_listed(const char *state, const char *file_name, cJSON **registration) {
    char id[512];
    size_t id_length = strlen(file_name) - REGISTRATION_SUFFIX_LENGTH;
    *registration = NULL;
    if (id_length >= sizeof id) {
        return RUNTIME_REGISTRY_ABSENT;
    }
    memcpy(id, file_name, id_length);
    id[id_length] = '\0';
    return runtime_registry_load(state, id, registration);
}

static name_hold registration_holds(const char *state, const char *file_name, const char *name) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = load_listed(state, file_name, &registration);
    name_hold hold = loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY ? NAME_HOLD_OUT_OF_MEMORY
                     : loaded == RUNTIME_REGISTRY_OK && active_named(registration, name) != NULL ? NAME_HELD
                                                                                                  : NAME_FREE;
    cJSON_Delete(registration);
    return hold;
}

/**
 * @implNote A registration that cannot be read is passed over here; its shims still stand in
 * state/bin, which is_name_held checks on the disk, so its names stay held.
 */
static name_hold is_held_by_a_command(const char *state, const char *name) {
    char *directory = runtime_joined(state, "hosts");
    spisor_directory_listing listing;
    if (directory == NULL) {
        return NAME_HOLD_OUT_OF_MEMORY;
    }
    spisor_status listed = spisor_list_directory(directory, &listing);
    if (listed != SPISOR_OK) {
        spisor_memory_release(directory);
        return listed == SPISOR_OUT_OF_MEMORY ? NAME_HOLD_OUT_OF_MEMORY : NAME_FREE;
    }
    spisor_memory_release(directory);
    name_hold hold = NAME_FREE;
    for (size_t index = 0; index < listing.count && hold == NAME_FREE; index++) {
        if (is_registration_file(&listing.entries[index])) {
            hold = registration_holds(state, listing.entries[index].name, name);
        }
    }
    spisor_free_directory_listing(&listing);
    return hold;
}

static name_hold shim_hold(const command_call *call, const char *name) {
    name_hold hold = NAME_FREE;
    for (size_t index = 0; index < SHIM_FILE_COUNT && hold == NAME_FREE; index++) {
        char *path = shim_file(call->shims, name, index);
        runtime_entry_kind found = path == NULL ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : runtime_probe_entry(path);
        hold = found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? NAME_HOLD_OUT_OF_MEMORY
               : found != RUNTIME_ENTRY_MISSING         ? NAME_HELD
                                                        : NAME_FREE;
        spisor_memory_release(path);
    }
    return hold;
}

/** Whether a command or a file in the shim folder holds name; what stands on the PATH is runtime_command_holder_on_path's. */
static name_hold held_by_spisor(const command_call *call, const char *name) {
    name_hold hold = is_held_by_a_command(call->state, name);
    return hold == NAME_FREE ? shim_hold(call, name) : hold;
}

#define ANOTHER_COMMAND "another command of spisor's"

static int refuse_held(command_call *call, const char *fix, const char *name, const char *holder) {
    snprintf(call->reason, sizeof call->reason, "the name %s is already taken by %s", name, holder);
    call->fix = fix;
    call->failure = SPISOR_REFUSED;
    return 0;
}

/** 1 when name is free, with *holder NULL, or held only by the file on the PATH *holder names, freed; else refused. */
static int look_for_holder(command_call *call, const char *name, const char *fix, char **holder) {
    int ran_out = 0;
    name_hold hold = held_by_spisor(call, name);
    *holder = NULL;
    if (hold == NAME_HELD) {
        return refuse_held(call, fix, name, ANOTHER_COMMAND);
    }
    if (hold == NAME_FREE) {
        *holder = runtime_command_holder_on_path(call->request->environment, call->shims, name, &ran_out);
    }
    return hold == NAME_HOLD_OUT_OF_MEMORY || ran_out ? out_of_memory(call) : 1;
}

/** Refuses with fix when name is held; answers 1 when it is free. */
static int name_is_free(command_call *call, const char *name, const char *fix) {
    char *holder = NULL;
    int looked = look_for_holder(call, name, fix, &holder);
    int is_free = looked && (holder == NULL || refuse_held(call, fix, name, holder));
    spisor_memory_release(holder);
    return is_free;
}

static int apply_change(command_call *call, cJSON *change) {
    if (change == NULL) {
        return out_of_memory(call);
    }
    runtime_changes_outcome outcome = runtime_changes_apply_journaled(call->state, call->host, change, &call->journal);
    cJSON_Delete(change);
    if (outcome.answer == RUNTIME_CHANGES_RECORDED || outcome.answer == RUNTIME_CHANGES_UNNEEDED) {
        return 1;
    }
    if (outcome.answer == RUNTIME_CHANGES_OUT_OF_MEMORY) {
        return out_of_memory(call);
    }
    return refuse(call, "fix the cause and ask for the command again", "%s", outcome.reason);
}

#define PLACE_FIX \
    "set " RUNTIME_PATH_ENTRIES_VARIABLE " to an absolute existing folder, or unset it for the user's own PATH"

static int refuse_place(command_call *call, spisor_status failure, const char *value, const char *defect) {
    snprintf(call->reason, sizeof call->reason, RUNTIME_PATH_ENTRIES_VARIABLE " is \"%s\", %s", value, defect);
    call->fix = PLACE_FIX;
    call->failure = failure;
    return 0;
}

static const char *folder_defect(runtime_entry_kind found) {
    if (found == RUNTIME_ENTRY_MISSING) {
        return "which names no existing folder";
    }
    return found == RUNTIME_ENTRY_OTHER ? "which names something that is not a folder"
                                        : "which names a folder that could not be checked";
}

/** Whether value, as SPISOR_PATH_ENTRIES gives it, names an absolute existing folder; refused otherwise. */
static int is_usable_place(command_call *call, const char *value) {
    if (value[0] == '\0' || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, value)) {
        return refuse_place(call, SPISOR_MALFORMED, value, "which is not an absolute path");
    }
    runtime_entry_kind found = runtime_probe_followed(value);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return out_of_memory(call);
    }
    return found == RUNTIME_ENTRY_DIRECTORY || refuse_place(call, SPISOR_REFUSED, value, folder_defect(found));
}

static int is_placed_entry_of(const cJSON *entry, const char *shims) {
    const char *kind = runtime_json_text(entry, "kind");
    return kind != NULL && strcmp(kind, "path-entry") == 0 &&
           !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "reversed")) &&
           runtime_json_text(entry, "place") != NULL &&
           runtime_change_paths_equal(runtime_json_text(entry, "directory"), shims);
}

/** The place of the newest unreversed path-entry of shims in registration that names one, or NULL. */
static const char *place_recorded_in(const cJSON *registration, const char *shims) {
    const char *place = NULL;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        if (is_placed_entry_of(entry, shims)) {
            place = runtime_json_text(entry, "place");
        }
    }
    return place;
}

static int copy_place(command_call *call, const char *place, char **copy) {
    *copy = spisor_copy_text(place);
    return *copy != NULL || out_of_memory(call);
}

/** Copies the place a registration listed in state/hosts records for shims into *place; 0 when memory ran out. */
static int copy_listed_place(const command_call *call, const char *file_name, char **place) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = load_listed(call->state, file_name, &registration);
    const char *recorded = loaded == RUNTIME_REGISTRY_OK ? place_recorded_in(registration, call->shims) : NULL;
    *place = recorded == NULL ? NULL : spisor_copy_text(recorded);
    int copied = loaded != RUNTIME_REGISTRY_OUT_OF_MEMORY && (recorded == NULL || *place != NULL);
    cJSON_Delete(registration);
    return copied;
}

/**
 * The place any host of the state recorded the shims folder's PATH entry in, this host's own first, NULL in *place
 * when none did.
 *
 * @implNote A registration that cannot be read is passed over, as it is for the names a command holds.
 */
static int place_recorded_in_state(command_call *call, char **place) {
    *place = NULL;
    const char *own = place_recorded_in(call->registration, call->shims);
    if (own != NULL) {
        return copy_place(call, own, place);
    }
    char *directory = runtime_joined(call->state, "hosts");
    spisor_directory_listing listing = {NULL, 0};
    spisor_status listed = directory == NULL ? SPISOR_OUT_OF_MEMORY : spisor_list_directory(directory, &listing);
    spisor_memory_release(directory);
    int copied = listed != SPISOR_OUT_OF_MEMORY;
    for (size_t index = 0; listed == SPISOR_OK && index < listing.count && copied && *place == NULL; index++) {
        if (is_registration_file(&listing.entries[index])) {
            copied = copy_listed_place(call, listing.entries[index].name, place);
        }
    }
    if (listed == SPISOR_OK) {
        spisor_free_directory_listing(&listing);
    }
    return copied || out_of_memory(call);
}

/**
 * The place the call's PATH entry goes to, owned by the caller, NULL in *place for the user's own PATH: the one the
 * call's SPISOR_PATH_ENTRIES names, else the one a host of the state already recorded the shims folder's entry in.
 *
 * @implNote A set but unusable variable is refused rather than read as unset, as the other places' overrides are:
 * here the fallback is the user's own PATH, the one thing a caller setting it means to keep untouched. A state kept
 * in a place stays there, so a later start or session-start hook not given the install's environment never adds the
 * folder to the user's own PATH beside it.
 */
static int chosen_place(command_call *call, char **place) {
    const char *given = environment_value(call->request->environment, RUNTIME_PATH_ENTRIES_VARIABLE);
    if (given == NULL) {
        return place_recorded_in_state(call, place);
    }
    *place = NULL;
    return is_usable_place(call, given) && copy_place(call, given, place);
}

static cJSON *path_entry_change(const command_call *call, const char *home, const char *place) {
    cJSON *change = change_of("path-entry", "directory", call->shims);
    const char *shell = environment_value(call->request->environment, "SHELL");
    if (change != NULL && (cJSON_AddStringToObject(change, "home", home) == NULL ||
                           (shell != NULL && cJSON_AddStringToObject(change, "shell", shell) == NULL) ||
                           (place != NULL && cJSON_AddStringToObject(change, "place", place) == NULL))) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}

static int write_shim(command_call *call, const char *name) {
    int written = 1;
    for (size_t index = 0; index < SHIM_FILE_COUNT && written; index++) {
        char *path = shim_file(call->shims, name, index);
        written = apply_change(call, shim_change(path, index, call->request));
        spisor_memory_release(path);
    }
    return written;
}

/** Records state/bin, its PATH entry and the shim itself, each a no-op when this host already has it. */
static int make_shim(command_call *call, const char *name) {
    const char *home = call->request->home;
    if (home == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, home)) {
        return refuse_malformed(call, "send the user's home as an absolute path", "%s",
                                "the call carries no usable home");
    }
    char *place = NULL;
    int made = chosen_place(call, &place) && apply_change(call, change_of("directory", "path", call->shims)) &&
               apply_change(call, path_entry_change(call, home, place)) && write_shim(call, name);
    spisor_memory_release(place);
    return made;
}

static int load_registration(command_call *call) {
    cJSON_Delete(call->registration);
    call->registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(call->state, call->host, &call->registration);
    if (loaded == RUNTIME_REGISTRY_ABSENT) {
        return refuse(call, "register the host first", "the host %s is not registered", call->host);
    }
    if (loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        return out_of_memory(call);
    }
    if (loaded != RUNTIME_REGISTRY_OK) {
        return refuse(call, "repair or restore it", "the registration of host %s could not be read", call->host);
    }
    if (!cJSON_IsArray(commands_of(call->registration)) &&
        cJSON_AddArrayToObject(call->registration, "commands") == NULL) {
        return out_of_memory(call);
    }
    return 1;
}

static int store_registration(command_call *call) {
    runtime_registry_answer stored = runtime_registry_store(call->state, call->registration);
    if (stored == RUNTIME_REGISTRY_OK) {
        call->committed = 1;
        return 1;
    }
    if (stored == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        return out_of_memory(call);
    }
    return refuse(call, "make the registry writable and try again", "the registration of host %s could not be written",
                  call->host);
}

/** Appends an active entry; requested is NULL for a command the user added, which no host asked for. */
static int append_entry(command_call *call, const char *requested, const char *owner) {
    cJSON *entry = cJSON_CreateObject();
    int complete = entry != NULL && cJSON_AddStringToObject(entry, "name", call->name) != NULL &&
                   (requested == NULL ? cJSON_AddNullToObject(entry, "requested") != NULL
                                      : cJSON_AddStringToObject(entry, "requested", requested) != NULL) &&
                   cJSON_AddStringToObject(entry, "owner", owner) != NULL &&
                   cJSON_AddStringToObject(entry, "state", "active") != NULL &&
                   cJSON_AddItemToArray(commands_of(call->registration), entry);
    if (!complete) {
        cJSON_Delete(entry);
        return out_of_memory(call);
    }
    return 1;
}

static int set_text(cJSON *object, const char *member, const char *text) {
    cJSON *value = cJSON_CreateString(text);
    int set = value != NULL && (cJSON_GetObjectItemCaseSensitive(object, member) != NULL
                                    ? cJSON_ReplaceItemInObjectCaseSensitive(object, member, value)
                                    : cJSON_AddItemToObject(object, member, value));
    if (value != NULL && !set) {
        cJSON_Delete(value);
    }
    return set;
}

static int set_or_run_out(command_call *call, cJSON *object, const char *member, const char *text) {
    return set_text(object, member, text) || out_of_memory(call);
}

/** The record of one shim file of name, or NULL for none, with *out_of_memory set to 1 when memory ran out. */
static cJSON *shim_record(const command_call *call, const char *name, size_t index, int *out_of_memory) {
    char *path = shim_file(call->shims, name, index);
    *out_of_memory = path == NULL;
    cJSON *found = NULL;
    cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(call->registration, "changes")) {
        const char *kind = runtime_json_text(entry, "kind");
        if (found == NULL && kind != NULL && strcmp(kind, "file") == 0 &&
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "reversed")) &&
            runtime_change_paths_equal(runtime_json_text(entry, "path"), path)) {
            found = entry;
        }
    }
    spisor_memory_release(path);
    return found;
}

static int remove_shim_file(command_call *call, cJSON *record) {
    if (record == NULL) {
        return 1;
    }
    runtime_change_note note = {""};
    int failed = 0;
    runtime_change_reversal reversal =
        runtime_changes_reverse_entry(call->state, call->host, call->registration, record, &note, &failed);
    if (failed) {
        return out_of_memory(call);
    }
    if (reversal == RUNTIME_CHANGE_NOT_REVERSED) {
        return refuse(call, "fix the cause and try again", "the shim could not be removed: %s", note.detail);
    }
    return 1;
}

/** Reverses the recorded shim files of name in the loaded registration; a file with no record is left. */
static int remove_shim(command_call *call, const char *name) {
    for (size_t index = 0; index < SHIM_FILE_COUNT; index++) {
        int out_of_memory_finding;
        cJSON *record = shim_record(call, name, index, &out_of_memory_finding);
        if (out_of_memory_finding) {
            return out_of_memory(call);
        }
        if (!remove_shim_file(call, record)) {
            return 0;
        }
    }
    return 1;
}

#define TAKE_OVER_FIX RUNTIME_TAKE_COMMAND_FIX
#define OTHER_COMMAND_FIX "rename or delete that command first, or leave it as it is"

/** Whether the host moved a file aside from path that its removal puts back. */
static int has_moved(const command_call *call, const char *path) {
    const cJSON *change;
    cJSON_ArrayForEach(change, cJSON_GetObjectItemCaseSensitive(call->registration, "changes")) {
        const char *kind = runtime_json_text(change, "kind");
        if (kind != NULL && strcmp(kind, "moved-file") == 0 &&
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "reversed")) &&
            runtime_change_paths_equal(runtime_json_text(change, "path"), path)) {
            return 1;
        }
    }
    return 0;
}

/** The first name beside holder that nothing stands under, freed; NULL when memory runs out. */
static char *free_aside(const char *holder) {
    size_t size = strlen(holder) + sizeof ASIDE_SUFFIX + ASIDE_NUMBER_SIZE;
    char *aside = spisor_memory_allocate(size);
    runtime_entry_kind found = RUNTIME_ENTRY_OTHER;
    for (unsigned number = 1; aside != NULL && found != RUNTIME_ENTRY_MISSING; number++) {
        snprintf(aside, size, number == 1 ? "%s" ASIDE_SUFFIX : "%s" ASIDE_SUFFIX "-%u", holder, number);
        found = runtime_probe_entry(aside);
        if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
            spisor_memory_release(aside);
            return NULL;
        }
    }
    return aside;
}

/** Moves holder aside: the first file from its place comes back with the host's removal, every newer one stays aside. */
static int move_aside(command_call *call, const char *holder) {
    cJSON *change = change_of("moved-file", "path", holder);
    char *aside = free_aside(holder);
    if (change != NULL && (aside == NULL || cJSON_AddStringToObject(change, "aside", aside) == NULL ||
                           (has_moved(call, holder) && cJSON_AddTrueToObject(change, "stays") == NULL))) {
        cJSON_Delete(change);
        change = NULL;
    }
    spisor_memory_release(aside);
    return apply_change(call, change);
}

/**
 * Moves each file that starts name before the shims do out of the way, recorded, so removing the host puts it back.
 *
 * @implNote The shim folder stands last on a Windows PATH and first on a POSIX one, so only Windows has files to move.
 */
static int clear_the_way(command_call *call, const char *name) {
    cJSON *files = runtime_command_files_ahead(call->request->environment, call->shims, name);
    int cleared = files != NULL || out_of_memory(call);
    const cJSON *file;
    cJSON_ArrayForEach(file, files) {
        cleared = cleared && move_aside(call, file->valuestring) && load_registration(call);
    }
    cJSON_Delete(files);
    return cleared;
}

/** Makes the requested name the call's: free, or, once the user approved it, held by nothing but files on the PATH. */
static int claim_name(command_call *call, const char *requested) {
    char *holder = NULL;
    int claimed = look_for_holder(call, requested, OTHER_COMMAND_FIX, &holder);
    if (claimed && holder != NULL) {
        claimed = call->request->take_over ? clear_the_way(call, requested)
                                           : refuse_held(call, TAKE_OVER_FIX, requested, holder);
    }
    spisor_memory_release(holder);
    snprintf(call->name, sizeof call->name, "%s", requested);
    return claimed;
}

static int validated_name(command_call *call, const char *name) {
    if (!is_command_name(name)) {
        return refuse_malformed(call, "use letters, digits, - _ and ., starting with a letter or digit, at most 64",
                                "the command name %s is not a portable file name", name == NULL ? "(none)" : name);
    }
    return 1;
}

/**
 * @implNote Refused rather than read as an empty PATH: with no PATH every name looks free, so a host
 * asking for cc would shadow the compiler.
 */
static int validated_environment(command_call *call) {
    const cJSON *environment = call->request->environment;
    if (environment != NULL && !cJSON_IsObject(environment)) {
        return refuse_malformed(call, "send the user's environment as an object of names to strings", "%s",
                                "the call's environment is not an object");
    }
    if (environment_value(environment, "PATH") != NULL) {
        return 1;
    }
    return refuse_malformed(call, "send the user's environment with its PATH as a string", "%s",
                            "the call carries no PATH, so it cannot tell which names are taken");
}

static int validated_target(command_call *call) {
    const char *defect = target_defect(call->request->target);
    return defect == NULL ||
           refuse_malformed(call, "send the absolute path of the program the command runs", "%s", defect);
}

static int validated_arguments(command_call *call) {
    const char *defect = arguments_defect(call->request->arguments);
    return defect == NULL ||
           refuse_malformed(call, "send the arguments the command always passes as strings, each without a line break",
                            "%s", defect);
}

static int answer_existing(command_call *call, cJSON *entry) {
    if (!is_active(entry)) {
        call->answers_name = 0;
        return 1;
    }
    snprintf(call->name, sizeof call->name, "%s", runtime_json_text(entry, "name"));
    call->answers_name = 1;
    return (!call->request->take_over || clear_the_way(call, call->name)) && make_shim(call, call->name);
}

static int give_new_command(command_call *call, const char *requested, const char *owner) {
    if (!make_shim(call, call->name) || !load_registration(call) ||
        !append_entry(call, requested, owner) || !store_registration(call)) {
        return 0;
    }
    call->answers_name = 1;
    return 1;
}

static int request_step(command_call *call) {
    if (!validated_name(call, call->request->name) || !validated_target(call) || !validated_arguments(call) ||
        !validated_environment(call) || !load_registration(call)) {
        return 0;
    }
    const char *requested = call->request->name;
    cJSON *existing = entry_for_requested(call->registration, requested);
    if (existing != NULL) {
        return answer_existing(call, existing);
    }
    return claim_name(call, requested) && give_new_command(call, requested, "host");
}

static int add_step(command_call *call) {
    if (!validated_name(call, call->request->name) || !validated_target(call) || !validated_arguments(call) ||
        !validated_environment(call) || !load_registration(call)) {
        return 0;
    }
    const char *name = call->request->name;
    if (!name_is_free(call, name, "choose another name, or rename what holds it")) {
        return 0;
    }
    snprintf(call->name, sizeof call->name, "%s", name);
    return give_new_command(call, NULL, "user");
}

static int refuse_unknown_command(command_call *call, const char *name) {
    return refuse(call, "name one of the host's active commands", "the host has no active command named %s", name);
}

static cJSON *copy_change(const char *path, const char *source) {
    cJSON *change = path == NULL || source == NULL ? NULL : change_of("file", "path", path);
    if (change != NULL && (cJSON_AddStringToObject(change, "source", source) == NULL ||
                           cJSON_AddTrueToObject(change, "executable") == NULL)) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}

/** Copies one shim file of from to the name to, unchanged, since no shim file names itself. */
static int copy_shim_file(command_call *call, const char *from, const char *to, size_t index) {
    char *source = shim_file(call->shims, from, index);
    char *path = shim_file(call->shims, to, index);
    int copied = 0;
    runtime_entry_kind found = source == NULL ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : runtime_probe_entry(source);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        copied = out_of_memory(call);
    } else if (found == RUNTIME_ENTRY_MISSING) {
        refuse(call, "let the host ask for the command again, which writes its shim", "the shim of %s is missing",
               from);
    } else {
        copied = apply_change(call, copy_change(path, source));
    }
    spisor_memory_release(source);
    spisor_memory_release(path);
    return copied;
}

/**
 * Removes the shim of a command already stored under its new name, each file's reversal stored on its own. This is
 * cleanup after the rename took effect, so a failure leaves that file's record unreversed, to be reversed later, and
 * the call still answers OK.
 */
static void remove_old_shim(command_call *call, const char *from) {
    for (size_t index = 0; index < SHIM_FILE_COUNT; index++) {
        int out_of_memory_finding;
        cJSON *record = shim_record(call, from, index, &out_of_memory_finding);
        if (out_of_memory_finding) {
            out_of_memory(call);
            return;
        }
        if (!remove_shim_file(call, record) || !store_registration(call)) {
            if (call->failure != SPISOR_OUT_OF_MEMORY) {
                call->failure = SPISOR_OK;
                call->reason[0] = '\0';
            }
            return;
        }
    }
}

static int move_command(command_call *call, const char *from, const char *to) {
    int moved = 1;
    for (size_t index = 0; index < SHIM_FILE_COUNT && moved; index++) {
        moved = copy_shim_file(call, from, to, index);
    }
    moved = moved && load_registration(call);
    cJSON *entry = moved ? active_named(call->registration, from) : NULL;
    if (moved && entry == NULL) {
        return refuse_unknown_command(call, from);
    }
    if (!moved || !set_or_run_out(call, entry, "name", to) || !set_or_run_out(call, entry, "owner", "user") ||
        !store_registration(call)) {
        return 0;
    }
    remove_old_shim(call, from);
    return 1;
}

static int rename_step(command_call *call) {
    if (!validated_name(call, call->request->from) || !validated_name(call, call->request->to) ||
        !validated_environment(call) || !load_registration(call)) {
        return 0;
    }
    const char *from = call->request->from;
    const char *to = call->request->to;
    if (active_named(call->registration, from) == NULL) {
        return refuse_unknown_command(call, from);
    }
    snprintf(call->name, sizeof call->name, "%s", to);
    call->answers_name = 1;
    if (strcmp(from, to) == 0) {
        return 1;
    }
    if (!name_is_free(call, to, "choose another name, or rename what holds it")) {
        return 0;
    }
    return move_command(call, from, to);
}

static int delete_step(command_call *call) {
    if (!validated_name(call, call->request->name) || !load_registration(call)) {
        return 0;
    }
    const char *name = call->request->name;
    cJSON *entry = active_named(call->registration, name);
    if (entry == NULL) {
        return refuse_unknown_command(call, name);
    }
    int required = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(call->registration, "requiresCommand"));
    if (required && active_count(call->registration) == 1) {
        return refuse(call, "rename it instead, or add another command first",
                      "the host %s requires a command and this is its last one", call->host);
    }
    return set_or_run_out(call, entry, "state", "deleted") && set_or_run_out(call, entry, "owner", "user") &&
           remove_shim(call, name) && store_registration(call);
}

/** The status a failed step answers, its refusal filled unless memory ran out. */
static spisor_status refuse_failed(const command_call *call, spisor_refusal *refusal) {
    if (call->failure == SPISOR_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    spisor_status failure = call->failure == SPISOR_OK ? SPISOR_REFUSED : call->failure;
    return spisor_refuse_as(refusal, failure, call->reason, call->fix == NULL ? "try again" : call->fix);
}

/**
 * Takes back the changes a call recorded before it failed, so a call the disk refused, or memory stopped, leaves it as
 * it was; what the disk refuses to take back stays recorded for the host's removal to reverse.
 */
static void reverse_own_changes(command_call *call) {
    int ran_out = 0;
    if (!call->committed && !runtime_changes_take_back(call->state, call->host, &call->journal, &ran_out) &&
        ran_out) {
        out_of_memory(call);
    }
}

static spisor_status run_locked(command_call *call, command_step step, spisor_refusal *refusal) {
    spisor_lock *guard;
    spisor_status locked = runtime_hosts_lock(call->state, &guard);
    if (locked == SPISOR_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (locked != SPISOR_OK) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, "the registry lock could not be taken; nothing was changed",
                                 "check that the hosts directory under the state place can be written");
    }
    cJSON *unmet = NULL;
    if (!runtime_is_condition_met(call->request->condition, &unmet)) {
        spisor_unlock(guard);
        return runtime_refuse_json(refusal, unmet);
    }
    int done = step(call);
    if (!done) {
        reverse_own_changes(call);
    }
    spisor_unlock(guard);
    return done ? SPISOR_OK : refuse_failed(call, refusal);
}

static const command_step STEPS[] = {request_step, rename_step, delete_step, add_step};

spisor_status runtime_commands_serve(runtime_command_operation operation, const runtime_command_request *request,
                                     char name[RUNTIME_COMMAND_NAME_SIZE], spisor_refusal *refusal) {
    command_call call;
    spisor_status status;
    name[0] = '\0';
    memset(&call, 0, sizeof call);
    call.state = request->state;
    call.host = request->host;
    call.request = request;
    if (call.state == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, call.state)) {
        return runtime_refuse_place(refusal, "state");
    }
    if (call.host == NULL) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "the call carries no host",
                                 "pass host as the id the host registered with");
    }
    call.shims = runtime_joined(call.state, "bin");
    status = call.shims == NULL ? SPISOR_OUT_OF_MEMORY : run_locked(&call, STEPS[operation], refusal);
    if (status == SPISOR_OK && call.answers_name) {
        snprintf(name, RUNTIME_COMMAND_NAME_SIZE, "%s", call.name);
    }
    runtime_changes_end_journal(&call.journal);
    cJSON_Delete(call.registration);
    spisor_memory_release(call.shims);
    return status;
}
