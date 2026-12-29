#include <string.h>

#include "active_set.h"
#include "cli/refusal.h"
#include "cli/output.h"
#include "cli/words.h"
#include "allocation.h"
#include "catalog_time.h"
#include "fetch_waits.h"
#include "file_times.h"
#include "host_commands.h"
#include "host_advice.h"
#include "host_context.h"
#include "host_definition.h"
#include "host_notes.h"
#include "host_output.h"
#include "host_service.h"
#include "install_definition.h"
#include "install_hosts.h"
#include "install_run.h"
#include "runtime/install.h"

#define UPDATE_FIX "see each one's fix under unavailable and refused above, then update again"

/**
 * The catalog sources spisor-host's settings hold; an empty array for none, NULL with *refusal set or out of memory.
 */
static cJSON *recorded_sources(const host_context *context, cJSON **refusal) {
    char *home = runtime_install_own_home(context->state, RUNTIME_ECOSYSTEM_HOST_ID);
    cJSON *settings = home == NULL ? NULL : host_settings_of(context, home, refusal);
    cJSON *sources = cJSON_DetachItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(settings, "catalog"),
                                                             "sources");
    if (settings != NULL && !cJSON_IsArray(sources)) {
        cJSON_Delete(sources);
        sources = cJSON_CreateArray();
    }
    cJSON_Delete(settings);
    spisor_memory_release(home);
    return sources;
}

static int has_set(const host_context *context) {
    cJSON *set = NULL;
    runtime_set_presence presence = runtime_open_active_set(context->cache, &set);
    cJSON_Delete(set);
    return presence == RUNTIME_SET_READ || presence == RUNTIME_SET_OUT_OF_MEMORY;
}

/** Installs what the recorded sources list now, as one set; *report is NULL when there are none. 0 when refused. */
static int install_listed(const host_context *context, cJSON **report, cJSON **refusal) {
    cJSON *sources = recorded_sources(context, refusal);
    host_ecosystem_call call = {context->portable, context->state, context->cache, context->environment, sources,
                                NULL, NULL, NULL, NULL, 1};
    int is_listed = cJSON_GetArraySize(sources) > 0;
    if (sources != NULL && !is_listed && !has_set(context)) {
        const char *parts[1] = {"nothing says what is installed, and no catalog is recorded to install it from"};
        *refusal = cli_refusal(parts, 1, RUNTIME_RELEASE_FIX);
        cJSON_Delete(sources);
        return 0;
    }
    *report = is_listed ? host_install_ecosystem(&call, refusal) : NULL;
    cJSON_DeleteItemFromObjectCaseSensitive(*report, "offeredHosts");
    int installed = sources != NULL && (!is_listed || *report != NULL);
    cJSON_Delete(sources);
    return installed;
}

/**
 * updates.run at the current time, which checks every registered host and updates each method-installed application.
 */
static cJSON *run_updates(const host_context *context, cJSON **refusal) {
    char now[RUNTIME_CATALOG_TIME_SIZE];
    return runtime_catalog_format_time(runtime_now_milliseconds(), now)
               ? host_update_run(context->portable, context->state, context->cache, now, refusal)
               : NULL;
}

static int is_gone_catalog(const cJSON *row) {
    const char *id = host_text(row, "id");
    return id != NULL && strcmp(id, RUNTIME_INSTALL_GONE_CATALOG) == 0;
}

/** Whether the answer holds a row under name that something is wrong with, which a catalog that is gone is not. */
static int is_refusing(const cJSON *answer, const char *name) {
    const cJSON *row;
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(answer, name)) {
        if (!is_gone_catalog(row)) {
            return 1;
        }
    }
    return 0;
}

static void say_note(const char *message, const char *fix) {
    char *shown_message = cli_printable(message);
    char *shown_fix = host_shown_fix(fix);
    if (shown_message != NULL && shown_fix != NULL) {
        cli_write(1, "note: ");
        cli_write(1, shown_message);
        cli_write(1, "\nfix: ");
        cli_write(1, shown_fix);
        cli_write(1, "\n");
    }
    spisor_memory_release(shown_fix);
    spisor_memory_release(shown_message);
}

static void say_gone_catalogs(const cJSON *report) {
    const cJSON *row;
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(report, "unavailable")) {
        if (is_gone_catalog(row)) {
            say_note(host_text(row, "message"), host_text(row, "fix"));
        }
    }
}

/** Switches to the set the catalog lists, then runs updates.run; prints {install?, checks, applications, refused}. */
static int update_everything(const host_context *context) {
    cJSON *refusal = NULL;
    cJSON *report = NULL;
    if (!install_listed(context, &report, &refusal)) {
        return cli_refuse(refusal);
    }
    cJSON *summary = run_updates(context, &refusal);
    if (summary == NULL) {
        cJSON_Delete(report);
        return cli_refuse(refusal);
    }
    host_say_notes(cJSON_GetObjectItemCaseSensitive(report, "loaders"));
    int refused = is_refusing(summary, "refused") || is_refusing(report, "unavailable");
    if (report != NULL) {
        cJSON_AddItemToObject(summary, "install", report);
    }
    host_print_json(summary);
    say_gone_catalogs(report);
    cJSON_Delete(summary);
    if (!refused) {
        return CLI_EXIT_DONE;
    }
    const char *parts[1] = {"not everything could be updated"};
    return cli_refuse(cli_refusal(parts, 1, UPDATE_FIX));
}

int host_command_update(int count, char **arguments) {
    (void)arguments;
    if (count != 0) {
        return cli_misuse("update takes no arguments");
    }
    host_say_fetch_waits();
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? update_everything(&context) : cli_refuse(refusal);
    host_close_context(&context);
    return code;
}
