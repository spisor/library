#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_open.h"

#include <string.h>

#include "allocation.h"
#include "cache_folders.h"
#include "directory_tree.h"
#include "host_path.h"
#include "session_layers.h"
#include "session_windows.h"
#include "spisor/allocation.h"

#define READY "ready"

/**
 * The identity of the layer of host_id whose holders the file name keeps, freed: host_id itself or `<host_id>.<language>`;
 * NULL for another file, or with *out_of_memory set.
 */
static char *layer_of(const char *name, const char *host_id, int *out_of_memory) {
    size_t length = strlen(host_id);
    size_t whole = strlen(name);
    size_t extension = strlen(RUNTIME_JSON_EXTENSION);
    if (whole < length + extension || strncmp(name, host_id, length) != 0 ||
        strcmp(name + whole - extension, RUNTIME_JSON_EXTENSION) != 0) {
        return NULL;
    }
    char *identity = spisor_memory_duplicate_text(name);
    *out_of_memory = *out_of_memory || identity == NULL;
    if (identity == NULL) {
        return NULL;
    }
    identity[whole - extension] = '\0';
    const char *language = identity + length;
    int is_layer = language[0] == '\0' ||
                   (language[0] == '.' && strchr(language + 1, '.') == NULL && strcmp(language + 1, READY) != 0);
    if (!is_layer) {
        spisor_memory_release(identity);
        return NULL;
    }
    return identity;
}

static int is_any_layer_held(const runtime_session_place *place, double holder, int *out_of_memory) {
    runtime_directory_listing listing = {NULL, 0};
    char *folder = runtime_joined(place->state, "processes");
    spisor_status listed = folder == NULL ? SPISOR_OUT_OF_MEMORY : runtime_list_directory(folder, &listing);
    int held = 0;
    *out_of_memory = listed == SPISOR_OUT_OF_MEMORY;
    for (size_t index = 0; listed == SPISOR_OK && !held && !*out_of_memory && index < listing.count; index++) {
        char *identity = layer_of(listing.entries[index].name, place->host_id, out_of_memory);
        int others = identity == NULL ? 0 : runtime_is_held_by_others(place->state, identity, holder);
        *out_of_memory = *out_of_memory || others < 0;
        held = others > 0;
        spisor_memory_release(identity);
    }
    runtime_free_directory_listing(&listing);
    spisor_memory_release(folder);
    return held;
}

runtime_session_openness runtime_look_for_windows(const runtime_session_place *place, double holder) {
    int out_of_memory = 0;
    int is_held = is_any_layer_held(place, holder, &out_of_memory);
    if (out_of_memory || is_held) {
        return out_of_memory ? RUNTIME_SESSION_OPENNESS_OUT_OF_MEMORY : RUNTIME_SESSION_OPEN;
    }
    switch (runtime_look_at_noted_windows(place)) {
    case RUNTIME_WINDOWS_CLOSED:
        return RUNTIME_SESSION_CLOSED;
    case RUNTIME_WINDOWS_OPEN:
        return RUNTIME_SESSION_OPEN;
    case RUNTIME_WINDOWS_UNREADABLE:
        return RUNTIME_SESSION_UNREAD;
    default:
        return RUNTIME_SESSION_OPENNESS_OUT_OF_MEMORY;
    }
}
