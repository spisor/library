#include "session_windows.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "host_path.h"
#include "host_references.h"
#include "prepared_undo.h"
#include "process_alive.h"
#include "spisor/file.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

char *runtime_session_windows_folder(const runtime_session_place *place) {
    char name[512];
    int length = snprintf(name, sizeof name, "wire/%s.windows", place->host_id);
    int fits = length > 0 && (size_t)length < sizeof name && runtime_is_plain_host_id(place->host_id);
    return fits ? runtime_joined(place->state, name) : NULL;
}

static int tells_starts(void) {
    return runtime_process_start((double)current_process_id()) > 0;
}

int runtime_note_open_window(const runtime_session_place *place, double pid) {
    char name[64];
    double started = runtime_process_start(pid);
    if (!(started > 0) && tells_starts()) {
        return 1;
    }
    snprintf(name, sizeof name, "%.0f-%.0f", pid, started);
    char *folder = runtime_session_windows_folder(place);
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
           (started > 0 ? runtime_is_process(*pid, started) : !tells_starts() && runtime_process_is_alive(*pid));
}

/** Removes from folder what was noted of closed, 0 for none, and of each that ended; whether any other runs. */
static int sweep(const char *folder, const spisor_directory_listing *listing, double closed, int *out_of_memory) {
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

/** @implNote Only Windows refuses to list what is no folder, so what stands there is looked at first. */
static spisor_status list_windows(const char *folder, spisor_directory_listing *listing) {
    runtime_entry_kind kind = runtime_probe_followed(folder);
    return kind == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY                             ? SPISOR_OUT_OF_MEMORY
           : kind == RUNTIME_ENTRY_DIRECTORY || kind == RUNTIME_ENTRY_MISSING ? spisor_list_directory(folder, listing)
                                                                               : SPISOR_REFUSED;
}

static runtime_noted_windows look_past(const runtime_session_place *place, double closed) {
    spisor_directory_listing listing = {NULL, 0};
    char *folder = runtime_session_windows_folder(place);
    spisor_status listed = folder == NULL ? SPISOR_OUT_OF_MEMORY : list_windows(folder, &listing);
    int out_of_memory = listed == SPISOR_OUT_OF_MEMORY;
    int open = listed == SPISOR_OK && sweep(folder, &listing, closed, &out_of_memory);
    spisor_free_directory_listing(&listing);
    spisor_memory_release(folder);
    return out_of_memory              ? RUNTIME_WINDOWS_OUT_OF_MEMORY
           : listed == SPISOR_REFUSED ? RUNTIME_WINDOWS_UNREADABLE
           : open                     ? RUNTIME_WINDOWS_OPEN
                                      : RUNTIME_WINDOWS_CLOSED;
}

void runtime_forget_open_window(const runtime_session_place *place, double pid) {
    (void)look_past(place, pid);
}

runtime_noted_windows runtime_look_at_noted_windows(const runtime_session_place *place) {
    return look_past(place, 0);
}
