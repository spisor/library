#include "host_run_log.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "definition_support.h"
#include "json_members.h"
#include "scope_host.h"
#include "spisor/definition.h"
#include "text_builder.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

int runtime_read_log_start(char start[RUNTIME_CATALOG_TIME_SIZE]) {
    runtime_owned_scope_host host;
    if (runtime_scopes_host(&host) != SPISOR_OK) {
        return 0;
    }
    memcpy(start, host.start, sizeof host.start);
    runtime_scope_host_free(&host);
    return 1;
}

void runtime_write_run_warning(const runtime_host_run *run, const char *start, int64_t now, const char *const *parts,
                               size_t count, runtime_log_console *console) {
    runtime_log_request entry;
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char at[RUNTIME_CATALOG_TIME_SIZE];
    if (!runtime_catalog_format_time((double)now, at)) {
        return;
    }
    char *message = spisor_joined_text(parts, count);
    memset(&entry, 0, sizeof entry);
    entry.home = runtime_json_text(member(run->started, "identity"), "home");
    entry.portable = runtime_json_text(member(run->started, "places"), "portable");
    entry.plugin = run->host_id;
    entry.start = start;
    entry.time = at;
    entry.message = message;
    entry.level = RUNTIME_LOG_WARN;
    entry.no_color = cJSON_IsTrue(member(run->started, "noColor"));
    if (message != NULL) {
        (void)runtime_write_log(&entry, console, &refusal);
    }
    spisor_refusal_release(&refusal);
    spisor_memory_release(message);
}

void runtime_log_run_warning(const runtime_host_run *run, int64_t now, const char *const *parts, size_t count) {
    runtime_log_console console = {NULL, NULL};
    char start[RUNTIME_CATALOG_TIME_SIZE];
    if (!runtime_read_log_start(start)) {
        return;
    }
    runtime_write_run_warning(run, start, now, parts, count, &console);
    if (console.line != NULL) {
        fprintf(stderr, "%s\n", console.line);
    }
    runtime_release_storage(console.storage);
}
