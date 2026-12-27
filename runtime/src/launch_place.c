#include "launch_place.h"

#include "host_advice.h"
#include "spisor/allocation.h"
#include "text_copy.h"

cJSON *runtime_places_argument(const runtime_launch_place *place) {
    cJSON *argument = cJSON_CreateObject();
    cJSON *places = argument == NULL ? NULL : cJSON_AddObjectToObject(argument, "places");
    if (places == NULL || cJSON_AddStringToObject(places, "portable", place->portable) == NULL ||
        cJSON_AddStringToObject(places, "state", place->state) == NULL ||
        cJSON_AddStringToObject(places, "cache", place->cache) == NULL) {
        cJSON_Delete(argument);
        return NULL;
    }
    return argument;
}

/** text with the spisor-host of the install named in it, or missing where it has none; freed, NULL out of memory. */
static char *with_program(const runtime_launch_place *place, const char *text, const char *missing) {
    int out_of_memory = 0;
    if (!runtime_names_host(text)) {
        return spisor_copy_text(text);
    }
    char *program = runtime_host_to_name(place->cache, &out_of_memory);
    char *named = out_of_memory ? NULL : program == NULL ? spisor_copy_text(missing) : runtime_named_fix(text, program);
    spisor_memory_release(program);
    return named;
}

char *runtime_runnable_fix(const runtime_launch_place *place, const char *fix) {
    return with_program(place, fix, RUNTIME_RELEASE_FIX);
}

char *runtime_runnable_text(const runtime_launch_place *place, const char *text) {
    return with_program(place, text, text);
}
