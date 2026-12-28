#include "abandoned_writes.h"

#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "entry_places.h"
#include "host_path.h"
#include "path_separator.h"
#include "process_alive.h"
#include "text_builder.h"

#define HEX_DIGITS "0123456789abcdef"
#define PROCESS_LENGTH 8
#define NUMBER_LENGTH 16
#define ENDING ".tmp"

/** The process that named the entry when it is one spisor_temporary_path_for gives the file called base, else 0. */
static double writer_of(const char *base, const char *entry) {
    size_t length = strlen(base);
    if (strncmp(entry, base, length) != 0 || entry[length] != '.') {
        return 0;
    }
    const char *number = entry + length + 1;
    if (strspn(number, HEX_DIGITS) != NUMBER_LENGTH || strcmp(number + NUMBER_LENGTH, ENDING) != 0) {
        return 0;
    }
    char process[PROCESS_LENGTH + 1] = "";
    memcpy(process, number, PROCESS_LENGTH);
    return (double)strtoul(process, NULL, 16);
}

static int remove_from(const char *folder, const char *base, const spisor_directory_listing *listing) {
    int complete = 1;
    for (size_t index = 0; index < listing->count && complete; index++) {
        const spisor_directory_entry *entry = &listing->entries[index];
        double writer = entry->is_directory ? 0 : writer_of(base, entry->name);
        if (writer > 0 && !runtime_process_is_alive(writer)) {
            char *path = runtime_joined(folder, entry->name);
            complete = path != NULL && runtime_remove_file_entry(path) != RUNTIME_ENTRY_OUT_OF_MEMORY;
            spisor_memory_release(path);
        }
    }
    return complete;
}

int runtime_remove_abandoned_writes(const char *path) {
    size_t length = strlen(path);
    while (length > 0 && !spisor_is_host_separator(path[length - 1])) {
        length--;
    }
    if (length == 0) {
        return 1;
    }
    char *folder = spisor_copy_bytes(path, length);
    spisor_directory_listing listing = {NULL, 0};
    spisor_status listed = folder == NULL ? SPISOR_OUT_OF_MEMORY : spisor_list_directory(folder, &listing);
    int complete = listed == SPISOR_OK ? remove_from(folder, path + length, &listing) : listed != SPISOR_OUT_OF_MEMORY;
    if (listed == SPISOR_OK) {
        spisor_free_directory_listing(&listing);
    }
    spisor_memory_release(folder);
    return complete;
}

int runtime_remove_abandoned_writes_of(const cJSON *changes) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        const char *place = runtime_entry_place(change);
        if (place != NULL && !runtime_remove_abandoned_writes(place)) {
            return 0;
        }
    }
    return 1;
}
