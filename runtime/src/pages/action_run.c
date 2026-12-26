#include "pages/action_run.h"

#include <string.h>

#include "action_cancel.h"
#include "json_members.h"
#include "processes_child_start.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "text_copy.h"

typedef struct action_work {
    const runtime_pages_run_place *place;
    char *plugin;
    char *action;
    char *input;
    char *approved_reach;
    runtime_processes_cancel *cancel;
} action_work;

static runtime_child_action_request request_of(const runtime_pages_run_place *place, const char *plugin,
                                               const char *action, const char *input) {
    runtime_child_action_request request;
    memset(&request, 0, sizeof request);
    request.cache = runtime_json_text(place->places, "cache");
    request.state = runtime_json_text(place->places, "state");
    request.environment = place->environment;
    request.loader_id = place->host_id;
    request.plugin = plugin;
    request.action = action;
    request.input = input;
    return request;
}

static cJSON *perform(void *context, cJSON **refusal) {
    const action_work *work = context;
    runtime_child_action_request request = request_of(work->place, work->plugin, work->action, work->input);
    request.cancel = work->cancel;
    request.approved_reach = work->approved_reach;
    return runtime_processes_run_action(&request, refusal);
}

static void stop(void *context) {
    spisor_process_stop_request(&((action_work *)context)->cancel->stop);
}

static void drop_secret_text(char *text) {
    if (text != NULL) {
        spisor_overwrite(text, strlen(text));
        spisor_memory_release(text);
    }
}

static char *printed(const cJSON *input) {
    char *text = cJSON_PrintUnformatted(input);
    char *copy = text == NULL ? NULL : spisor_copy_text(text);
    if (text != NULL) {
        spisor_overwrite(text, strlen(text));
        cJSON_free(text);
    }
    return copy;
}

static void release(void *context) {
    action_work *work = context;
    if (work == NULL) {
        return;
    }
    spisor_memory_release(work->plugin);
    spisor_memory_release(work->action);
    drop_secret_text(work->input);
    spisor_memory_release(work->approved_reach);
    if (work->cancel != NULL) {
        runtime_cancel_free(work->cancel);
    }
    spisor_memory_release(work);
}

/** Copies what the run is given; 0 when memory runs out. */
static int fill(action_work *work, const char *plugin, const char *action, const cJSON *input, const char *approved_reach) {
    work->plugin = spisor_copy_text(plugin);
    work->action = spisor_copy_text(action);
    work->input = printed(input);
    work->approved_reach = approved_reach == NULL ? NULL : spisor_copy_text(approved_reach);
    work->cancel = runtime_cancel_open();
    return work->plugin != NULL && work->action != NULL && work->input != NULL && work->cancel != NULL &&
           (approved_reach == NULL || work->approved_reach != NULL);
}

runtime_pages_run *runtime_pages_action_run(const runtime_pages_run_place *place, const char *plugin, const char *action,
                                            const cJSON *input, const char *approved_reach) {
    action_work *context = spisor_memory_allocate_zeroed(1, sizeof *context);
    runtime_pages_work work = {context, perform, stop, release};
    if (context == NULL || !fill(context, plugin, action, input, approved_reach)) {
        release(context);
        return NULL;
    }
    context->place = place;
    return runtime_pages_run_start(place->writer, &work);
}

cJSON *runtime_pages_reach_of(const runtime_pages_run_place *place, const char *plugin, const char *action,
                              const cJSON *input, cJSON **refusal) {
    char *text = printed(input);
    *refusal = NULL;
    if (text == NULL) {
        return NULL;
    }
    runtime_child_action_request request = request_of(place, plugin, action, text);
    cJSON *reach = runtime_processes_action_reach(&request, refusal);
    drop_secret_text(text);
    return reach;
}
