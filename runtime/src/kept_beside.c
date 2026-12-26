#include "kept_beside.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "directory_tree.h"
#include "host_path.h"
#include "path_separator.h"
#include "text_builder.h"

#define ENDING ".yours"

int runtime_kept_beside_path(const char *path, int number, char *kept, size_t size) {
    char counted[16] = "";
    if (number > 1) {
        snprintf(counted, sizeof counted, "-%d", number);
    }
    int length = snprintf(kept, size, "%s" ENDING "%s", path, counted);
    return length > 0 && (size_t)length < size;
}

/** Whether entry is the name runtime_kept_beside_path gives a file kept beside the one called base. */
static int is_kept_beside(const char *base, const char *entry) {
    size_t length = strlen(base);
    if (strncmp(entry, base, length) != 0 || strncmp(entry + length, ENDING, strlen(ENDING)) != 0) {
        return 0;
    }
    const char *number = entry + length + strlen(ENDING);
    return *number == 0 || (*number == '-' && number[1] != 0 && strspn(number + 1, "0123456789") == strlen(number + 1));
}

static int add_kept(const char *folder, const char *name, cJSON *paths) {
    char *path = runtime_joined(folder, name);
    cJSON *text = path == NULL ? NULL : cJSON_CreateString(path);
    spisor_memory_release(path);
    if (text == NULL || !cJSON_AddItemToArray(paths, text)) {
        cJSON_Delete(text);
        return 0;
    }
    return 1;
}

int runtime_name_kept_beside(const char *path, cJSON *paths) {
    size_t length = strlen(path);
    while (length > 0 && !spisor_is_host_separator(path[length - 1])) {
        length--;
    }
    char *folder = spisor_copy_bytes(path, length > 1 ? length - 1 : length);
    runtime_directory_listing listing = {NULL, 0};
    spisor_status listed = folder == NULL ? SPISOR_OUT_OF_MEMORY : runtime_list_directory(folder, &listing);
    int complete = listed != SPISOR_OUT_OF_MEMORY;
    for (size_t index = 0; listed == SPISOR_OK && complete && index < listing.count; index++) {
        const runtime_directory_entry *entry = &listing.entries[index];
        complete = entry->is_directory || !is_kept_beside(path + length, entry->name) ||
                   add_kept(folder, entry->name, paths);
    }
    if (listed == SPISOR_OK) {
        runtime_free_directory_listing(&listing);
    }
    spisor_memory_release(folder);
    return complete;
}
