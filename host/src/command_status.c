#include <string.h>

#include "cli/answer.h"
#include "cli/output.h"
#include "cli/refusal.h"
#include "cli/words.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_definition.h"
#include "host_output.h"
#include "host_service.h"

#define COLUMNS(heads) (sizeof(heads) / sizeof *(heads))

static int add_answer(cJSON *status, const char *member, cJSON *answer) {
    if (answer == NULL || !cJSON_AddItemToObject(status, member, answer)) {
        cJSON_Delete(answer);
        return 0;
    }
    return 1;
}

/** {hosts, unreadable, installed, damaged}: what hosts.list answers, what the cache holds and what cache.damaged finds. */
static cJSON *status_of(const host_context *context, cJSON **refusal) {
    cJSON *status = host_listing_of(context->state, refusal);
    if (status == NULL || !add_answer(status, "installed", host_installed_of(context->cache, refusal)) ||
        !add_answer(status, "damaged", host_damaged_of(context->cache, refusal))) {
        cJSON_Delete(status);
        return NULL;
    }
    return status;
}

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_damaged(const cJSON *damaged, const char *id, const char *version) {
    const cJSON *damage;
    cJSON_ArrayForEach(damage, damaged) {
        const char *damaged_id = host_text(damage, "id");
        const char *damaged_version = host_text(damage, "version");
        if (damaged_id != NULL && damaged_version != NULL && strcmp(damaged_id, id) == 0 &&
            strcmp(damaged_version, version) == 0) {
            return 1;
        }
    }
    return 0;
}

static int print_hosts(const cJSON *status) {
    static const char *const heads[] = {"Host", "Version", "Application", "State"};
    cli_table table;
    cli_start_table(&table, heads, COLUMNS(heads), COLUMNS(heads) - 1);
    const cJSON *host;
    cJSON_ArrayForEach(host, member(status, "hosts")) {
        const cJSON *registration = member(host, "registration");
        int is_orphan = cJSON_IsTrue(member(host, "orphan"));
        const cli_cell row[] = {{host_text(registration, "id"), CLI_LOOK_PLAIN},
                                {host_text(registration, "version"), CLI_LOOK_PLAIN},
                                {host_text(member(registration, "application"), "id"), CLI_LOOK_PLAIN},
                                {is_orphan ? "its files are gone" : "ok", is_orphan ? CLI_LOOK_WARNING : CLI_LOOK_GOOD}};
        cli_add_row(&table, row);
    }
    cJSON_ArrayForEach(host, member(status, "unreadable")) {
        const cli_cell row[] = {{cJSON_GetStringValue(host), CLI_LOOK_PLAIN},
                                {NULL, CLI_LOOK_PLAIN},
                                {NULL, CLI_LOOK_PLAIN},
                                {"its record cannot be read", CLI_LOOK_BAD}};
        cli_add_row(&table, row);
    }
    int printed = cli_print_table(&table);
    cli_free_table(&table);
    return printed;
}

/** Adds a row for each version of each item in items, an object of version lists. */
static void add_installed(cli_table *table, const cJSON *items, const char *kind, const cJSON *damaged) {
    const cJSON *item;
    cJSON_ArrayForEach(item, items) {
        const cJSON *version;
        cJSON_ArrayForEach(version, item) {
            int has_damage = is_damaged(damaged, item->string, version->valuestring);
            const cli_cell row[] = {{item->string, CLI_LOOK_PLAIN},
                                    {kind, CLI_LOOK_PLAIN},
                                    {version->valuestring, CLI_LOOK_PLAIN},
                                    {has_damage ? "damaged" : "ok", has_damage ? CLI_LOOK_BAD : CLI_LOOK_GOOD}};
            cli_add_row(table, row);
        }
    }
}

static int print_installed(const cJSON *status) {
    static const char *const heads[] = {"Installed", "Kind", "Version", "State"};
    cli_table table;
    cli_start_table(&table, heads, COLUMNS(heads), COLUMNS(heads) - 1);
    const cJSON *installed = member(status, "installed");
    add_installed(&table, member(installed, "bundles"), "bundle", member(status, "damaged"));
    add_installed(&table, member(installed, "libraries"), "library", member(status, "damaged"));
    int printed = cli_print_table(&table);
    cli_free_table(&table);
    return printed;
}

static int print_tables(const cJSON *status) {
    if (!print_hosts(status)) {
        return 0;
    }
    cli_write(0, "\n");
    return print_installed(status);
}

static int refuse_damaged(const cJSON *damaged) {
    const cJSON *first = cJSON_GetArrayItem(damaged, 0);
    const char *parts[1] = {host_text(first, "detail")};
    return cli_refuse(cli_refusal(parts, 1, host_text(first, "fix")));
}

/**
 * Prints the status, as tables for a person, and refuses when anything is damaged.
 *
 * @implNote A start checks only sizes, so status is where a same-size corruption is found.
 */
static int print_status(const host_context *context, int json_asked) {
    cJSON *refusal = NULL;
    cJSON *status = status_of(context, &refusal);
    if (status == NULL) {
        return cli_refuse(refusal);
    }
    int printed = 1;
    if (cli_answers_a_person(json_asked)) {
        printed = print_tables(status);
    } else {
        host_print_json(status);
    }
    const cJSON *damaged = member(status, "damaged");
    int code = !printed                           ? cli_refuse(NULL)
               : cJSON_GetArraySize(damaged) == 0 ? CLI_EXIT_DONE
                                                  : refuse_damaged(damaged);
    cJSON_Delete(status);
    return code;
}

int host_command_status(int count, char **arguments) {
    int json_asked = cli_take_json_option(&count, arguments);
    if (count != 0) {
        return cli_misuse("status takes no argument but --json");
    }
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? print_status(&context, json_asked) : cli_refuse(refusal);
    host_close_context(&context);
    return code;
}
