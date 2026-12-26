#include "own_place.h"

#include <string.h>

#include "executable_path.h"
#include "host_path.h"
#include "json_service.h"
#include "path_separator.h"
#include "platform_key.h"
#include "refusal_json.h"
#include "spisor/allocation.h"
#include "text_copy.h"

#define PLACE_FIX "start it by its command, or have spisor-host install it first"

/** The last name of path, borrowed from it. */
static const char *last_name(const char *path) {
    const char *name = path;
    for (const char *at = path; *at != 0; at++) {
        name = spisor_is_host_separator(*at) ? at + 1 : name;
    }
    return name;
}

static char *folder_of(const char *path) {
    return path == NULL ? NULL : runtime_joined(path, "..");
}

static int is_stored_layout(const char *platform_folder, const char *bundles) {
    return strcmp(last_name(platform_folder), runtime_platform_key()) == 0 && strcmp(last_name(bundles), "bundles") == 0;
}

int program_find_place(program_place *place, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    memset(place, 0, sizeof *place);
    char *executable = spisor_own_executable(&out_of_memory);
    if (executable == NULL) {
        *refusal = out_of_memory ? NULL : runtime_refusal("the system does not say where this program lies", PLACE_FIX);
        return 0;
    }
    place->folder = folder_of(executable);
    char *version = folder_of(place->folder);
    char *host = folder_of(version);
    char *bundles = folder_of(host);
    place->cache = folder_of(bundles);
    int found = place->cache != NULL && is_stored_layout(place->folder, bundles);
    if (found) {
        place->id = spisor_copy_text(last_name(host));
        place->version = spisor_copy_text(last_name(version));
    } else if (place->cache != NULL) {
        const char *parts[2] = {executable, " is not where an install stores a program, so it knows no set to run with"};
        *refusal = spisor_refusal_json(parts, 2, PLACE_FIX);
    }
    spisor_memory_release(bundles);
    spisor_memory_release(host);
    spisor_memory_release(version);
    spisor_memory_release(executable);
    return found && place->id != NULL && place->version != NULL;
}

void program_free_place(program_place *place) {
    spisor_memory_release(place->folder);
    spisor_memory_release(place->cache);
    spisor_memory_release(place->id);
    spisor_memory_release(place->version);
    memset(place, 0, sizeof *place);
}
