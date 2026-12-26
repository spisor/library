#include <stdlib.h>
#include <string.h>

#include "cli/refusal.h"
#include "cli/output.h"
#include "cli/words.h"
#include "absent_applications.h"
#include "application_choices.h"
#include "allocation.h"
#include "refusal_json.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_definition.h"
#include "host_notes.h"
#include "cli/options.h"
#include "fetch_waits.h"
#include "host_output.h"
#include "install_by_name.h"
#include "offered_hosts.h"
#include "install_warning_report.h"
#include "taken_commands.h"
#include "cli/terminal_question.h"
#include "spisor/file.h"

#define CHOICE_REFUSAL_PREFIX "the choice"
#define ABSENT_INDEX_FIX "check the path --catalog names, then install again"
#define UNAVAILABLE_FIX "see each item's fix under unavailable above, then install again"

static int is_url_scheme_character(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '+' || character == '.' || character == '-';
}

/** Whether catalog starts as <scheme>://, any scheme, as a url the user meant rather than a path. */
static int names_a_url(const char *catalog) {
    size_t length = 0;
    while (is_url_scheme_character(catalog[length])) {
        length++;
    }
    return length > 0 && ((catalog[0] >= 'a' && catalog[0] <= 'z') || (catalog[0] >= 'A' && catalog[0] <= 'Z')) &&
           strncmp(catalog + length, "://", 3) == 0;
}

/** The sources --catalog names: one https source, or one local source at its absolute path; NULL when misused. */
static cJSON *sources_of(const char *catalog, int *misused) {
    *misused = 0;
    cJSON *source = cJSON_CreateObject();
    if (source == NULL) {
        return NULL;
    }
    if (strncmp(catalog, "https://", 8) == 0) {
        cJSON_AddStringToObject(source, "kind", "https");
        cJSON_AddStringToObject(source, "url", catalog);
    } else if (names_a_url(catalog)) {
        *misused = 1;
        cJSON_Delete(source);
        return NULL;
    } else {
        char *absolute = host_absolute_path(catalog);
        cJSON_AddStringToObject(source, "kind", "local");
        cJSON_AddStringToObject(source, "path", absolute == NULL ? catalog : absolute);
        spisor_memory_release(absolute);
    }
    cJSON *sources = cJSON_CreateArray();
    if (sources == NULL || !cJSON_AddItemToArray(sources, source)) {
        cJSON_Delete(source);
        cJSON_Delete(sources);
        return NULL;
    }
    return sources;
}

/**
 * Whether the local index sources names is to be refused before anything is written, *refusal then the refusal, NULL
 * when memory runs out.
 *
 * @implNote The install itself goes on from what a gone index listed last, which is right for a recorded source and
 * wrong for one the user names.
 */
static int is_absent_index(const cJSON *sources, cJSON **refusal) {
    const char *path = host_text(cJSON_GetArrayItem(sources, 0), "path");
    spisor_file_presence presence = path == NULL ? SPISOR_FILE_PRESENT : spisor_probe_file(path);
    const char *parts[2] = {path, " is not there, so nothing was installed"};
    *refusal = presence == SPISOR_FILE_MISSING ? cli_refusal(parts, 2, ABSENT_INDEX_FIX) : NULL;
    return presence == SPISOR_FILE_MISSING || presence == SPISOR_FILE_OUT_OF_MEMORY;
}

/** The --application id=method flags as {id: method}; NULL with *problem set when one is not that shape or repeats. */
static cJSON *choices_of(const cJSON *flags, char **problem) {
    cJSON *choices = cJSON_CreateObject();
    for (const cJSON *flag = flags == NULL || choices == NULL ? NULL : flags->child; flag != NULL; flag = flag->next) {
        const char *value = flag->valuestring;
        const char *equals = strchr(value, '=');
        size_t id_length = equals == NULL ? 0 : (size_t)(equals - value);
        char *id = id_length == 0 || equals[1] == 0 ? NULL : spisor_memory_allocate(id_length + 1);
        if (id == NULL) {
            const char *parts[3] = {"--application ", value, " is not <id>=<method>"};
            *problem = spisor_joined_text(parts, 3);
            cJSON_Delete(choices);
            return NULL;
        }
        memcpy(id, value, id_length);
        id[id_length] = 0;
        int repeated = cJSON_HasObjectItem(choices, id);
        if (repeated || cJSON_AddStringToObject(choices, id, equals + 1) == NULL) {
            const char *parts[3] = {"--application names ", id, " twice"};
            *problem = repeated ? spisor_joined_text(parts, 3) : NULL;
            spisor_memory_release(id);
            cJSON_Delete(choices);
            return NULL;
        }
        spisor_memory_release(id);
    }
    return choices;
}

/** What the user asked an install for; what they answer on the terminal is added to choices, hosts and approved. */
typedef struct asked_install {
    const cJSON *sources;
    const cJSON *plugins;
    cJSON *choices;
    cJSON *hosts;
    cJSON *approved;
} asked_install;

static cJSON *install_ecosystem(const host_context *context, const asked_install *asked, cJSON **refusal) {
    host_ecosystem_call call = {context->portable, context->state,   context->cache,  context->environment,
                                asked->sources,    asked->choices, asked->plugins, asked->approved,
                                asked->hosts};
    return host_install_ecosystem(&call, refusal);
}

static char *ask_on_the_terminal(const char *question, void *context) {
    (void)context;
    cli_terminal terminal = cli_controlling_terminal();
    return cli_output_is_terminal() ? cli_ask_on_terminal(question, &terminal) : NULL;
}

/** Merges the methods asked for into choices; whether any was chosen. */
static int merge_asked(cJSON *choices, const cJSON *report) {
    cJSON *asked = host_choose_methods(cJSON_GetObjectItemCaseSensitive(report, "missing"), ask_on_the_terminal, NULL);
    int chosen = 0;
    for (cJSON *choice = asked == NULL ? NULL : asked->child; choice != NULL; choice = choice->next) {
        chosen = cJSON_AddStringToObject(choices, choice->string, choice->valuestring) != NULL || chosen;
    }
    cJSON_Delete(asked);
    return chosen;
}

/** Moves each of names, freed, to the end of texts; whether there was any. */
static int move_all(cJSON *texts, cJSON *names) {
    int any = cJSON_GetArraySize(names) > 0;
    while (cJSON_GetArraySize(names) > 0) {
        cJSON_AddItemToArray(texts, cJSON_DetachItemFromArray(names, 0));
    }
    cJSON_Delete(names);
    return any;
}

/** Adds the command names the user has taken over, asked for on the terminal, to approved; whether there was any. */
static int merge_approved(const host_context *context, cJSON *approved, const cJSON *report) {
    return move_all(approved, host_approve_taken_commands(context, cJSON_GetObjectItemCaseSensitive(report, "loaders"),
                                                          ask_on_the_terminal, NULL));
}

static const cJSON *offered_hosts(const cJSON *report) {
    return cJSON_GetObjectItemCaseSensitive(report, "offeredHosts");
}

/** Adds the hosts the user wants, asked for on the terminal, to hosts; whether there was any. */
static int merge_hosts(cJSON *hosts, const cJSON *report) {
    return move_all(hosts, host_choose_hosts(offered_hosts(report), ask_on_the_terminal, NULL));
}

/** Refuses the plugins the report could not install; the exit code, CLI_EXIT_DONE when it installed each. */
static int refuse_unavailable(const cJSON *unavailable) {
    if (cJSON_GetArraySize(unavailable) == 0) {
        return CLI_EXIT_DONE;
    }
    char ids[2048] = "";
    for (const cJSON *row = unavailable->child; row != NULL; row = row->next) {
        const char *id = host_text(row, "id");
        if (id != NULL && strlen(ids) + strlen(id) + 3 < sizeof ids) {
            strcat(ids, ids[0] == 0 ? "" : ", ");
            strcat(ids, id);
        }
    }
    const char *parts[2] = {ids, " could not be installed"};
    return cli_refuse(cli_refusal(parts, 2, UNAVAILABLE_FIX));
}

/** Refuses everything the report left undone, each on standard error; the exit code, CLI_EXIT_DONE when nothing was. */
static int refuse_undone(const cJSON *report) {
    int unavailable = refuse_unavailable(cJSON_GetObjectItemCaseSensitive(report, "unavailable"));
    int absent = host_refuse_absent_applications(cJSON_GetObjectItemCaseSensitive(report, "applications"));
    return unavailable != CLI_EXIT_DONE ? unavailable : absent;
}

/**
 * Installs once with the flags' choices, then, when the report leaves applications missing, hosts out or a command name
 * taken and the terminal answers, once more with what was chosen there.
 *
 * @implNote A refusal of a choice is the command line's misuse, a flag naming an application or method
 * install does not offer, so it exits 2 with the usage as any misused flag does.
 */
static int install_through(const host_context *context, asked_install *asked) {
    cJSON *refusal = NULL;
    cJSON *report = install_ecosystem(context, asked, &refusal);
    int is_changed = report != NULL && merge_asked(asked->choices, report);
    is_changed = (report != NULL && merge_hosts(asked->hosts, report)) || is_changed;
    if (is_changed) {
        cJSON_Delete(report);
        report = install_ecosystem(context, asked, &refusal);
    }
    if (report != NULL && merge_approved(context, asked->approved, report)) {
        cJSON_Delete(report);
        report = install_ecosystem(context, asked, &refusal);
    }
    if (report == NULL) {
        const char *message = host_text(refusal, "message");
        if (message != NULL && strncmp(message, CHOICE_REFUSAL_PREFIX, strlen(CHOICE_REFUSAL_PREFIX)) == 0) {
            int code = cli_misuse(message);
            cJSON_Delete(refusal);
            return code;
        }
        return cli_refuse(refusal);
    }
    host_print_json(report);
    host_print_install_warnings(context, report);
    int untaken = host_report_names_left_out(cJSON_GetObjectItemCaseSensitive(report, "loaders"), asked->approved);
    host_report_hosts_left_out(offered_hosts(report));
    host_say_notes(cJSON_GetObjectItemCaseSensitive(report, "loaders"));
    int undone = refuse_undone(report);
    int code = undone != CLI_EXIT_DONE ? undone : untaken;
    cJSON_Delete(report);
    return code;
}

#define OPTION_CATALOG 0
#define OPTION_PLUGIN 1
#define OPTION_APPLICATION 2
#define OPTION_NAME 3
#define OPTION_ACCEPT 4
#define OPTION_ACCEPT_REWRITE 5
#define OPTION_ACCEPT_NUMBER 6
#define OPTION_ACCEPT_AT 7
#define OPTION_TAKE_COMMAND 8
#define OPTION_HOST 9
#define OPTION_COUNT 10

/** The values of option, none for one not given, freed; NULL when memory runs out. */
static cJSON *values_of(const cli_option *option) {
    return option->values == NULL ? cJSON_CreateArray() : cJSON_Duplicate(option->values, 1);
}

static int installs_from_catalog(const cli_option *options) {
    const char *catalog = cli_last_value(&options[OPTION_CATALOG]);
    char *problem = NULL;
    int misused = 0;
    cJSON *absent_index = NULL;
    cJSON *sources = catalog == NULL ? NULL : sources_of(catalog, &misused);
    asked_install asked = {sources, options[OPTION_PLUGIN].values,
                           sources == NULL ? NULL : choices_of(options[OPTION_APPLICATION].values, &problem),
                           values_of(&options[OPTION_HOST]), values_of(&options[OPTION_TAKE_COMMAND])};
    int code = CLI_EXIT_DONE;
    if (catalog == NULL) {
        code = cli_misuse("--catalog <path or url> is required");
    } else if (is_absent_index(sources, &absent_index)) {
        code = cli_refuse(absent_index);
    } else if (misused) {
        const char *parts[3] = {"--catalog ", catalog, " is neither an https url nor a local path"};
        problem = spisor_joined_text(parts, 3);
        code = cli_misuse(problem == NULL ? catalog : problem);
    } else if (asked.choices == NULL || asked.hosts == NULL || asked.approved == NULL) {
        code = cli_misuse(problem == NULL ? "spisor-host ran out of memory" : problem);
    } else {
        host_context context;
        cJSON *refusal = NULL;
        code = host_open_context(&context, &refusal) ? install_through(&context, &asked) : cli_refuse(refusal);
        host_close_context(&context);
    }
    spisor_memory_release(problem);
    cJSON_Delete(asked.approved);
    cJSON_Delete(asked.hosts);
    cJSON_Delete(asked.choices);
    cJSON_Delete(sources);
    return code;
}

static int is_given(const cli_option *option) {
    return cli_last_value(option) != NULL;
}

static int is_by_name(const cli_option *options) {
    return is_given(&options[OPTION_NAME]) || is_given(&options[OPTION_ACCEPT]) ||
           is_given(&options[OPTION_ACCEPT_REWRITE]) || is_given(&options[OPTION_ACCEPT_NUMBER]) ||
           is_given(&options[OPTION_ACCEPT_AT]);
}

/** The misuse --name's other flags are in, or NULL when there is none. */
static const char *by_name_misuse(const cli_option *options) {
    if (!is_given(&options[OPTION_NAME])) {
        return "--accept, --accept-rewrite, --accept-number and --accept-at are only meaningful with --name "
               "<[marketplace/]name>";
    }
    if (is_given(&options[OPTION_CATALOG]) || is_given(&options[OPTION_PLUGIN]) || is_given(&options[OPTION_HOST])) {
        return "--name installs from the marketplaces in the settings and takes no --catalog, --plugin or --host";
    }
    if (!is_given(&options[OPTION_APPLICATION])) {
        return "--name needs --application <id>, the registered application whose plugin folder the plugin is deployed into";
    }
    return NULL;
}

static int installs_by_name(const cli_option *options) {
    const char *misuse = by_name_misuse(options);
    if (misuse != NULL) {
        return cli_misuse(misuse);
    }
    host_name_request request = {cli_last_value(&options[OPTION_NAME]), cli_last_value(&options[OPTION_APPLICATION]),
                                 cli_last_value(&options[OPTION_ACCEPT]), cli_last_value(&options[OPTION_ACCEPT_REWRITE]),
                                 cli_last_value(&options[OPTION_ACCEPT_NUMBER]), cli_last_value(&options[OPTION_ACCEPT_AT])};
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? host_install_by_name(&context, &request) : cli_refuse(refusal);
    host_close_context(&context);
    return code;
}

int host_command_install(int count, char **arguments) {
    cli_option options[OPTION_COUNT] = {
        {"catalog", NULL}, {"plugin", NULL},         {"application", NULL},   {"name", NULL},
        {"accept", NULL},  {"accept-rewrite", NULL}, {"accept-number", NULL}, {"accept-at", NULL},
        {"take-command", NULL}, {"host", NULL}};
    char *problem = NULL;
    int code = CLI_EXIT_DONE;
    host_say_fetch_waits();
    if (!cli_parse_options(count, arguments, options, OPTION_COUNT, NULL, &problem)) {
        code = cli_misuse(problem == NULL ? "spisor-host ran out of memory" : problem);
    } else if (is_by_name(options)) {
        code = installs_by_name(options);
    } else {
        code = installs_from_catalog(options);
    }
    spisor_memory_release(problem);
    cli_free_options(options, OPTION_COUNT);
    return code;
}
