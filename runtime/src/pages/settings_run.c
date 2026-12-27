#include "pages/settings_run.h"

#include "download/cancel.h"
#include "json_members.h"
#include "json_service.h"
#include "pages/offer.h"
#include "spisor/allocation.h"
#include "stopping.h"
#include "text_copy.h"

typedef struct switch_work {
    const runtime_pages_run_place *place;
    char *home;
    char *plugin;
    int is_on;
    cJSON *agreed;
    download_cancel *stop;
} switch_work;

typedef struct save_work {
    runtime_pages_settings *settings;
    download_cancel *stop;
} save_work;

/** What a yes to a plugin that is installed stands on, as a runtime_lock_condition reads it. */
typedef struct switch_agreement {
    const runtime_pages_run_place *place;
    const runtime_pages_switching *switching;
} switch_agreement;

static int is_what_would_run(const void *context, cJSON **refusal) {
    const switch_agreement *agreement = context;
    const runtime_pages_switching *switching = agreement->switching;
    cJSON *offer = NULL;
    int is_agreed = runtime_pages_installed_offer(agreement->place, switching->plugin, &offer, refusal) &&
                    runtime_pages_is_agreed(offer, switching->agreed, switching->plugin, refusal);
    runtime_pages_free_offer(offer);
    return is_agreed;
}

/** {<plugin>: {enabled}}, what the settings' plugins are merged with. */
static cJSON *choice_of(const char *plugin, int is_on) {
    cJSON *choices = cJSON_CreateObject();
    cJSON *choice = cJSON_AddObjectToObject(choices, plugin);
    if (choice == NULL || cJSON_AddBoolToObject(choice, "enabled", is_on) == NULL) {
        cJSON_Delete(choices);
        return NULL;
    }
    return choices;
}

/** @implNote Merged below `plugins` and not set at a dotted key, since a plugin's id may hold a dot. */
int runtime_pages_switch_over(const runtime_pages_run_place *place, const runtime_pages_switching *switching,
                              const runtime_lock_wait *wait, cJSON **refusal) {
    switch_agreement agreement = {place, switching};
    const runtime_lock_condition condition = {is_what_would_run, &agreement};
    const runtime_config_terms terms = {switching->agreed == NULL ? NULL : &condition, wait, 0};
    cJSON *choices = choice_of(switching->plugin, switching->is_on);
    int is_switched = choices != NULL &&
                      runtime_merge_ecosystem_setting(switching->home, runtime_json_text(place->places, "portable"),
                                                      "plugins", choices, RUNTIME_SETTINGS_LAYER_APPLICATION, &terms,
                                                      refusal);
    cJSON_Delete(choices);
    return is_switched;
}

static cJSON *perform_switch(void *context, cJSON **refusal) {
    const switch_work *work = context;
    const runtime_pages_switching switching = {work->home, work->plugin, work->is_on, work->agreed};
    const runtime_lock_wait wait = runtime_wait_for_locks(work->stop);
    int is_switched = runtime_pages_switch_over(work->place, &switching, &wait, refusal);
    int is_cancelled = !is_switched && *refusal != NULL && runtime_is_stopped(work->stop);
    if (is_cancelled) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
    }
    cJSON *answer = is_switched || is_cancelled ? cJSON_CreateObject() : NULL;
    if (is_cancelled && cJSON_AddTrueToObject(answer, "cancelled") == NULL) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

static void stop_switch(void *context) {
    download_cancel_stop(((switch_work *)context)->stop);
}

static void release_switch(void *context) {
    switch_work *work = context;
    if (work->stop != NULL) {
        download_cancel_release(work->stop);
    }
    spisor_memory_release(work->home);
    spisor_memory_release(work->plugin);
    cJSON_Delete(work->agreed);
    spisor_memory_release(work);
}

runtime_pages_run *runtime_pages_switch_run(const runtime_pages_run_place *place, const runtime_pages_switching *switching) {
    switch_work *context = spisor_memory_allocate_zeroed(1, sizeof *context);
    const runtime_pages_work work = {context, perform_switch, stop_switch, release_switch};
    if (context == NULL) {
        return NULL;
    }
    context->place = place;
    context->home = spisor_copy_text(switching->home);
    context->plugin = spisor_copy_text(switching->plugin);
    context->is_on = switching->is_on;
    context->agreed = switching->agreed == NULL ? NULL : cJSON_Duplicate(switching->agreed, 1);
    context->stop = download_cancel_create();
    if (context->home == NULL || context->plugin == NULL || context->stop == NULL ||
        (switching->agreed != NULL && context->agreed == NULL)) {
        release_switch(context);
        return NULL;
    }
    return runtime_pages_run_start(place->writer, &work);
}

static cJSON *perform_save(void *context, cJSON **refusal) {
    const save_work *work = context;
    runtime_pages_saved saved;
    (void)refusal;
    if (runtime_pages_settings_save_waiting(work->settings, work->stop, &saved) != SPISOR_OK) {
        return NULL;
    }
    cJSON *answer = cJSON_CreateObject();
    if (cJSON_AddNumberToObject(answer, "saved", (double)saved.saved) == NULL ||
        cJSON_AddNumberToObject(answer, "refused", (double)saved.refused) == NULL) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

static void stop_save(void *context) {
    download_cancel_stop(((save_work *)context)->stop);
}

static void release_save(void *context) {
    save_work *work = context;
    if (work->stop != NULL) {
        download_cancel_release(work->stop);
    }
    spisor_memory_release(work);
}

runtime_pages_run *runtime_pages_save_run(const runtime_pages_run_place *place, runtime_pages_settings *settings) {
    save_work *context = spisor_memory_allocate_zeroed(1, sizeof *context);
    const runtime_pages_work work = {context, perform_save, stop_save, release_save};
    if (context == NULL) {
        return NULL;
    }
    context->settings = settings;
    context->stop = download_cancel_create();
    if (context->stop == NULL) {
        release_save(context);
        return NULL;
    }
    return runtime_pages_run_start(place->writer, &work);
}
