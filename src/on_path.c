#include "on_path.h"

#include <string.h>

#include "allocation.h"
#include "directory_listing.h"
#include "environment_names.h"
#include "followed_entry.h"
#include "host_rules.h"

#define DEFAULT_PATH_EXTENSIONS ".COM;.EXE;.BAT;.CMD"

typedef struct accepted_names {
    char **names;
    size_t count;
} accepted_names;

static void free_names(accepted_names *accepted) {
    for (size_t index = 0; index < accepted->count; index++) {
        spisor_memory_release(accepted->names[index]);
    }
    spisor_memory_release(accepted->names);
}

static int add_name(accepted_names *accepted, const char *binary, const char *extension, size_t extension_length) {
    size_t length = strlen(binary);
    char *name = spisor_memory_allocate(length + extension_length + 1);
    size_t grown_count = accepted->count + 1;
    char **grown = name == NULL ? NULL : spisor_memory_reallocate(accepted->names, grown_count * sizeof *grown);
    if (grown == NULL) {
        spisor_memory_release(name);
        return 0;
    }
    memcpy(name, binary, length);
    memcpy(name + length, extension, extension_length);
    name[length + extension_length] = '\0';
    accepted->names = grown;
    accepted->names[accepted->count++] = name;
    return 1;
}

static int windows_names(const char *binary, const cJSON *environment, accepted_names *accepted) {
    const char *extensions = spisor_environment_variable(environment, "PATHEXT", 1);
    extensions = extensions == NULL || extensions[0] == '\0' ? DEFAULT_PATH_EXTENSIONS : extensions;
    int complete = 1;
    while (complete && *extensions != '\0') {
        size_t length = strcspn(extensions, ";");
        complete = length == 0 || add_name(accepted, binary, extensions, length);
        extensions += length + (extensions[length] == ';');
    }
    return complete && add_name(accepted, binary, "", 0);
}

static int names_match(int windows, const char *entry, const char *wanted) {
    return windows ? spisor_equal_ignoring_ascii_case(entry, wanted) : strcmp(entry, wanted) == 0;
}

static char *matching_file(int windows, const char *directory, const spisor_directory_listing *listing,
                           const char *wanted, int *out_of_memory) {
    for (size_t index = 0; index < listing->count; index++) {
        if (listing->entries[index].is_directory || !names_match(windows, listing->entries[index].name, wanted)) {
            continue;
        }
        char *path = spisor_joined_path(directory, listing->entries[index].name);
        if (path == NULL) {
            *out_of_memory = 1;
            return NULL;
        }
        if (spisor_is_followed_file(path, !windows, out_of_memory)) {
            return path;
        }
        spisor_memory_release(path);
        if (*out_of_memory) {
            return NULL;
        }
    }
    return NULL;
}

static char *found_in(int windows, const char *directory, const accepted_names *accepted, int *out_of_memory) {
    spisor_directory_listing listing;
    spisor_status listed = spisor_list_directory(directory, &listing);
    if (listed != SPISOR_OK) {
        *out_of_memory = listed == SPISOR_OUT_OF_MEMORY;
        return NULL;
    }
    char *found = NULL;
    for (size_t index = 0; found == NULL && !*out_of_memory && index < accepted->count; index++) {
        found = matching_file(windows, directory, &listing, accepted->names[index], out_of_memory);
    }
    spisor_free_directory_listing(&listing);
    return found;
}

static char *directory_of(const char *start, size_t length) {
    char *directory = spisor_memory_allocate(length + 1);
    if (directory != NULL) {
        memcpy(directory, start, length);
        directory[length] = '\0';
    }
    return directory;
}

/** @implNote The separator is ";" whenever the rules or this OS are Windows, as Node's path.delimiter is. */
static char *found_on(int windows, const char *search, const accepted_names *accepted, int *out_of_memory) {
    char separator = windows || SPISOR_HOST_IS_WINDOWS ? ';' : ':';
    char *found = NULL;
    while (found == NULL && !*out_of_memory && *search != '\0') {
        const char *end = strchr(search, separator);
        size_t length = end == NULL ? strlen(search) : (size_t)(end - search);
        char *directory = length == 0 ? NULL : directory_of(search, length);
        *out_of_memory = length != 0 && directory == NULL;
        found = directory == NULL ? NULL : found_in(windows, directory, accepted, out_of_memory);
        spisor_memory_release(directory);
        search = end == NULL ? search + length : end + 1;
    }
    return found;
}

spisor_on_path_status spisor_find_on_path(int windows, const char *binary, const cJSON *environment,
                                            char **found) {
    const char *search = spisor_environment_variable(environment, "PATH", windows);
    accepted_names accepted = {NULL, 0};
    int out_of_memory = 0;
    int named = windows ? windows_names(binary, environment, &accepted) : add_name(&accepted, binary, "", 0);
    *found = named && search != NULL ? found_on(windows, search, &accepted, &out_of_memory) : NULL;
    free_names(&accepted);
    if (!named || out_of_memory) {
        return SPISOR_ON_PATH_OUT_OF_MEMORY;
    }
    return *found == NULL ? SPISOR_ON_PATH_ABSENT : SPISOR_ON_PATH_FOUND;
}
