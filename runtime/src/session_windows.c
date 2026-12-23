#include "session_windows.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "directory_tree.h"
#include "host_path.h"
#include "host_references.h"
#include "prepared_undo.h"
#include "process_alive.h"
#include "spisor/file.h"

/** Where the windows of place are noted, freed; NULL when memory runs out or its host id is no plain file name. */
static char *windows_folder(const runtime_session_place *place) {
    char name[512];
    int length = snprintf(name, sizeof name, "wire/%s.windows", place->host_id);
    int fits = length > 0 && (size_t)length < sizeof name && runtime_is_plain_host_id(place->host_id);
    return fits ? runtime_joined(place->state, name) : NULL;
}

int runtime_note_open_window(const runtime_session_place *place, double pid) {
    char name[64];
    snprintf(name, sizeof name, "%.0f-%.0f", pid, runtime_process_start(pid));
    char *folder = windows_folder(place);
    char *path = folder == NULL ? NULL : runtime_joined(folder, name);
    int noted = path != NULL && spisor_make_directories(folder) == SPISOR_OK &&
                spisor_replace_file(path, (const uint8_t *)"", 0) == SPISOR_OK;
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return noted;
}

/** @implNote Where the system does not tell a start, 0 was noted and the id alone says whether it runs. */
static int is_open(const char *name, double *pid) {
    double started = 0;
    return sscanf(name, "%lf-%lf", pid, &started) == 2 &&
           (started > 0 ? runtime_is_process(*pid, started) : runtime_process_is_alive(*pid));
}

/** Removes from folder what was noted of closed, 0 for none, and of each that ended; whether any other runs. */
static int sweep(const char *folder, const runtime_directory_listing *listing, double closed, int *out_of_memory) {
    int open = 0;
    for (size_t index = 0; index < listing->count; index++) {
        double pid = 0;
        if (is_open(listing->entries[index].name, &pid) && pid != closed) {
            open = 1;
            continue;
        }
        char *path = runtime_joined(folder, listing->entries[index].name);
        *out_of_memory = *out_of_memory || path == NULL;
        if (path != NULL) {
            spisor_remove_file_in_place(path);
        }
        spisor_memory_release(path);
    }
    return open;
}

static int is_any_open_but(const runtime_session_place *place, double closed) {
    runtime_directory_listing listing = {NULL, 0};
    char *folder = windows_folder(place);
    spisor_status listed = folder == NULL ? SPISOR_OUT_OF_MEMORY : runtime_list_directory(folder, &listing);
    int out_of_memory = listed == SPISOR_OUT_OF_MEMORY;
    int open = listed == SPISOR_REFUSED || (listed == SPISOR_OK && sweep(folder, &listing, closed, &out_of_memory));
    runtime_free_directory_listing(&listing);
    spisor_memory_release(folder);
    return out_of_memory ? -1 : open;
}

void runtime_forget_open_window(const runtime_session_place *place, double pid) {
    (void)is_any_open_but(place, pid);
}

int runtime_is_noted_window_open(const runtime_session_place *place) {
    return is_any_open_but(place, 0);
}
