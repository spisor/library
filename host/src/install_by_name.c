#include "install_by_name.h"
#include "cli/refusal.h"
#include "cli/output.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "refusal_json.h"
#include "host_definition.h"
#include "host_output.h"
#include "host_service.h"
#include "install_by_id.h"
#include "install_warning_report.h"
#include "marketplace_copies.h"
#include "marketplace_memory.h"
#include "marketplace_name_lookup.h"
#include "runtime/install.h"
#include "runtime/marketplace.h"
#include "runtime/paths.h"

#define NO_MARKETPLACE_FIX "list marketplaces in the portable settings.json as marketplaces: [{id, url}], or fix the ones refused above"
#define RUN_AGAIN_FIX "run the command again"
#define RUNTIME_DISPUTE_SHOWN 8

/** The name as it was found: which marketplace gave which id and places, and how the user asked for it. */
typedef struct found_name {
    const char *marketplace;
    const char *id;
    const char *const *at;
    size_t at_count;
    const char *bare;
    int was_asked_bare;
} found_name;

/** The part of a name after its marketplace, as marketplace.lookup splits it at the first slash. */
static const char *bare_name_of(const char *name) {
    const char *slash = strchr(name, '/');
    return slash == NULL ? name : slash + 1;
}

static const char *text_or_empty(const char *text) {
    return text == NULL ? "" : text;
}

static int refuse_out_of_memory(void) {
    return cli_refuse_printably(NULL);
}

static int refuse_with(const char *const *parts, size_t count, const char *fix) {
    return cli_refuse_printably(cli_refusal(parts, count, fix));
}

static int refuse_with_fix_parts(const char *const *parts, size_t count, const char *const *fix_parts, size_t fix_count) {
    char *fix = spisor_joined_text(fix_parts, fix_count);
    int code = refuse_with(parts, count, fix == NULL ? RUN_AGAIN_FIX : fix);
    spisor_memory_release(fix);
    return code;
}

static int refuse_ambiguous(const char *name, const char *const *forms, size_t count) {
    char *joined_forms = NULL;
    for (size_t index = 0; index < count; index++) {
        const char *parts[3] = {joined_forms == NULL ? "" : joined_forms, joined_forms == NULL ? "" : ", ",
                                forms[index]};
        char *longer = spisor_joined_text(parts, 3);
        spisor_memory_release(joined_forms);
        joined_forms = longer;
    }
    const char *parts[3] = {name, " is in more than one marketplace under different ids: ", joined_forms == NULL ? "" : joined_forms};
    int code = refuse_with(parts, 3, "install it by the form that names the marketplace you mean, as --name <marketplace>/<name>");
    spisor_memory_release(joined_forms);
    return code;
}

static int refuse_not_found(const char *name) {
    const char *parts[2] = {name, " is not listed in any marketplace that could be read"};
    return refuse_with(parts, 2, "check the spelling, or name its marketplace as <marketplace>/<name>");
}

static int refuse_rewritten_history(const char *name, const char *application,
                                    const runtime_install_by_id_answer *answer) {
    const char *offered = answer->offered_tip;
    const char *parts[5] = {name, "'s history was rewritten: no admitted home that answered holds its true tip ",
                            answer->recorded_tip, " any more, and every admitted home that answered now serves ",
                            offered};
    const char *fix_parts[6] = {"check with its maintainers that the rewrite is genuine, then run "
                                "spisor-host install --name ",
                                name, " --application ", application, " --accept-rewrite ", offered};
    return refuse_with_fix_parts(parts, 5, fix_parts, 6);
}

/** The `count` texts joined by `separator`, freed; NULL when memory runs out. */
static char *joined_texts(const char *const *texts, size_t count, const char *separator) {
    char *joined = spisor_joined_text((const char *const[]){""}, 1);
    for (size_t index = 0; joined != NULL && index < count; index++) {
        const char *parts[3] = {joined, index == 0 ? "" : separator, texts[index]};
        char *longer = spisor_joined_text(parts, 3);
        spisor_memory_release(joined);
        joined = longer;
    }
    return joined;
}

static int refuse_changed_name(const char *label, const runtime_marketplace_remember_answer *answer,
                               const char *application) {
    char *now_at = joined_texts(answer->now_at, answer->now_at_count, ",");
    const char *places = now_at == NULL ? "" : now_at;
    const char *parts[7] = {label, " was ", answer->was, " when it was first installed, and it now means ", answer->now,
                            " at the places ", places};
    const char *fix_parts[10] = {"check that ", answer->now, " at the places ", places,
                                 " is the plugin you mean, then run spisor-host install --name ", label,
                                 " --application ", application, " --accept ", answer->now};
    int code = refuse_with_fix_parts(parts, 7, fix_parts, 10);
    spisor_memory_release(now_at);
    return code;
}

static int refuse_changed_number(const char *name, const char *application,
                                 const runtime_install_by_id_answer *answer) {
    const char *shown[RUNTIME_DISPUTE_SHOWN];
    const char *accepts[RUNTIME_DISPUTE_SHOWN];
    size_t count = answer->dispute_count < RUNTIME_DISPUTE_SHOWN ? answer->dispute_count : RUNTIME_DISPUTE_SHOWN;
    char *lines[RUNTIME_DISPUTE_SHOWN] = {NULL};
    for (size_t index = 0; index < count; index++) {
        const runtime_identity_dispute *dispute = &answer->disputes[index];
        const char *parts[6] = {"the account ", dispute->account, " was confirmed as ", dispute->recorded_number,
                                " and now answers as ", dispute->offered_number};
        lines[index] = spisor_joined_text(parts, 6);
        shown[index] = lines[index] == NULL ? "" : lines[index];
        accepts[index] = dispute->accept;
    }
    char *disputes = joined_texts(shown, count, "; ");
    char *accept = joined_texts(accepts, count, ",");
    const char *parts[3] = {name, ": ", disputes == NULL ? "" : disputes};
    const char *fix_parts[8] = {"check that each account still belongs to the plugin's owner, then run spisor-host "
                                "install --name ",
                                name, " --application ", application, " --accept-number ", accept == NULL ? "" : accept,
                                "", ""};
    int code = refuse_with_fix_parts(parts, 3, fix_parts, 6);
    for (size_t index = 0; index < count; index++) {
        spisor_memory_release(lines[index]);
    }
    spisor_memory_release(accept);
    spisor_memory_release(disputes);
    return code;
}

static int refuse_changed_at(const char *label, const runtime_marketplace_remember_answer *answer,
                             const char *application) {
    char *was = joined_texts(answer->was_at, answer->was_at_count, ",");
    char *now = joined_texts(answer->now_at, answer->now_at_count, ",");
    const char *parts[5] = {label, " was installed from the places ", was == NULL ? "" : was,
                            ", and its marketplace now lists it at ", now == NULL ? "" : now};
    const char *fix_parts[8] = {"check that ", now == NULL ? "" : now,
                                " are the places of the plugin you mean, then run spisor-host install --name ", label,
                                " --application ", application, " --accept-at ", now == NULL ? "" : now};
    int code = refuse_with_fix_parts(parts, 5, fix_parts, 8);
    spisor_memory_release(now);
    spisor_memory_release(was);
    return code;
}

static int refuse_no_marketplace(const char *name) {
    const char *parts[3] = {"no marketplace could be read, so ", name, " cannot be looked up"};
    return refuse_with(parts, 3, NO_MARKETPLACE_FIX);
}

/** The plugin folder under home, resolved by the paths service. NULL with *refusal set. */
static char *plugin_directory_under(const char *home, cJSON **refusal) {
    const runtime_paths_definition *paths = runtime_paths_definition_of();
    runtime_paths_resolve_argument argument = SPISOR_INIT(runtime_paths_resolve_argument);
    runtime_paths_answer answer = SPISOR_INIT(runtime_paths_answer);
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    char *directory = NULL;
    argument.home = home;
    if (paths->resolve(paths->context, &argument, &answer, &refused) == SPISOR_OK) {
        directory = spisor_memory_allocate(strlen(answer.plugin) + 1);
        if (directory != NULL) {
            strcpy(directory, answer.plugin);
        }
    } else {
        *refusal = host_refusal_json(&refused);
    }
    paths->release_answer(paths->context, &answer);
    paths->release_refusal(paths->context, &refused);
    return directory;
}

/** The plugin folder of the registered application: its home, resolved by the paths service. NULL with *refusal set. */
static char *plugin_directory_of(const host_context *context, const char *application, cJSON **refusal) {
    cJSON *registration = host_registration(context, application, refusal);
    const char *home = host_text(registration, "home");
    char *directory = home == NULL ? NULL : plugin_directory_under(home, refusal);
    cJSON_Delete(registration);
    return directory;
}

static int add_verdict(cJSON *verdicts, const runtime_identity_verdict *verdict) {
    cJSON *row = cJSON_CreateObject();
    if (row == NULL || cJSON_AddStringToObject(row, "home", text_or_empty(verdict->home)) == NULL ||
        cJSON_AddBoolToObject(row, "admitted", verdict->admitted != 0) == NULL ||
        cJSON_AddStringToObject(row, "code", text_or_empty(verdict->code)) == NULL ||
        cJSON_AddStringToObject(row, "detail", text_or_empty(verdict->detail)) == NULL ||
        !cJSON_AddItemToArray(verdicts, row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int add_verdicts(cJSON *json, const runtime_install_by_id_answer *installed) {
    cJSON *verdicts = cJSON_AddArrayToObject(json, "verdicts");
    for (size_t index = 0; verdicts != NULL && index < installed->verdict_count; index++) {
        if (!add_verdict(verdicts, &installed->verdicts[index])) {
            return 0;
        }
    }
    return verdicts != NULL;
}

/** What install.byId answered, as it is printed: unset texts as empty ones. NULL when memory runs out. */
static cJSON *installed_json(const runtime_install_by_id_answer *installed) {
    cJSON *json = cJSON_CreateObject();
    cJSON *homes = json == NULL ? NULL : cJSON_CreateArray();
    int built = homes != NULL;
    for (size_t index = 0; built && index < installed->home_count; index++) {
        cJSON *home = cJSON_CreateString(installed->homes[index]);
        built = home != NULL && cJSON_AddItemToArray(homes, home);
        if (!built) {
            cJSON_Delete(home);
        }
    }
    built = built && cJSON_AddStringToObject(json, "id", text_or_empty(installed->id)) != NULL &&
            cJSON_AddStringToObject(json, "name", text_or_empty(installed->name)) != NULL &&
            cJSON_AddStringToObject(json, "fullName", text_or_empty(installed->full_name)) != NULL &&
            cJSON_AddItemToObject(json, "homes", homes);
    if (!built) {
        cJSON_Delete(homes);
        cJSON_Delete(json);
        return NULL;
    }
    built = add_verdicts(json, installed) &&
            cJSON_AddStringToObject(json, "releaseHome", text_or_empty(installed->release_home)) != NULL &&
            cJSON_AddStringToObject(json, "trueTip", text_or_empty(installed->true_tip)) != NULL &&
            cJSON_AddStringToObject(json, "version", text_or_empty(installed->version)) != NULL &&
            cJSON_AddStringToObject(json, "commit", text_or_empty(installed->commit)) != NULL &&
            cJSON_AddStringToObject(json, "sha256", text_or_empty(installed->sha256)) != NULL &&
            (!installed->sole_offer || cJSON_AddTrueToObject(json, "soleOffer") != NULL) &&
            (!installed->unwitnessed || cJSON_AddTrueToObject(json, "unwitnessed") != NULL) &&
            cJSON_AddStringToObject(json, "trustStart", text_or_empty(installed->trust_start)) != NULL;
    if (!built) {
        cJSON_Delete(json);
        return NULL;
    }
    return json;
}

/** A report in the shape host_print_install_warnings reads, holding the one plugin install.byId installed. */
static cJSON *report_of(const runtime_install_by_id_answer *installed) {
    cJSON *report = cJSON_CreateObject();
    cJSON *rows = report == NULL ? NULL : cJSON_AddArrayToObject(report, "installed");
    cJSON *row = rows == NULL ? NULL : cJSON_CreateObject();
    if (row == NULL || cJSON_AddStringToObject(row, "id", text_or_empty(installed->id)) == NULL ||
        cJSON_AddStringToObject(row, "version", text_or_empty(installed->version)) == NULL ||
        !cJSON_AddItemToArray(rows, row)) {
        cJSON_Delete(row);
        cJSON_Delete(report);
        return NULL;
    }
    return report;
}

/** naula's own word for where its trust started, said only when it is not this install's record of its places. */
static void print_trust_start(const runtime_install_by_id_answer *installed) {
    const char *start = text_or_empty(installed->trust_start);
    const char *where = strcmp(start, "first-contact") == 0
                            ? " started at first contact: the tip served by the first of its places, in their order, "
                              "that answered and serves it\n"
                        : strcmp(start, "lineage") == 0
                            ? " started at the newest true tip naula recorded for another list of its places that "
                              "includes one of these\n"
                            : NULL;
    if (where == NULL) {
        return;
    }
    char *shown = cli_printable(installed->id);
    cli_write(1, "note: naula's trust in ");
    cli_write(1, shown == NULL ? "" : shown);
    cli_write(1, where);
    spisor_memory_release(shown);
}

static int print_installed(const host_context *context, const runtime_install_by_id_answer *installed) {
    if (installed->cache_problem != NULL) {
        char *shown = cli_printable(installed->cache_problem);
        cli_write(1, "warning: ");
        cli_write(1, shown == NULL ? "" : shown);
        cli_write(1, "\n");
        spisor_memory_release(shown);
    }
    if (installed->sole_offer) {
        char *version = cli_printable(installed->version);
        char *shown = cli_printable(installed->id);
        char *home = cli_printable(installed->release_home);
        cli_write(1, "note: version ");
        cli_write(1, version == NULL ? "" : version);
        cli_write(1, " of ");
        cli_write(1, shown == NULL ? "" : shown);
        cli_write(1, " is offered only by ");
        cli_write(1, home == NULL ? "" : home);
        cli_write(1, " of the homes serving its true tip that publish a release index\n");
        spisor_memory_release(version);
        spisor_memory_release(shown);
        spisor_memory_release(home);
    }
    if (installed->unwitnessed) {
        char *shown = cli_printable(installed->id);
        char *home = cli_printable(installed->release_home);
        cli_write(1, "note: only ");
        cli_write(1, home == NULL ? "" : home);
        cli_write(1, ", the home that published this release of ");
        cli_write(1, shown == NULL ? "" : shown);
        cli_write(1, ", vouched that its commit is on the true tip\n");
        spisor_memory_release(shown);
        spisor_memory_release(home);
    }
    print_trust_start(installed);
    cJSON *printed = installed_json(installed);
    if (printed == NULL) {
        return refuse_out_of_memory();
    }
    host_print_json(printed);
    cJSON_Delete(printed);
    cJSON *report = report_of(installed);
    host_print_install_warnings(context, report);
    cJSON_Delete(report);
    return CLI_EXIT_DONE;
}

/**
 * Asks marketplace.remember about the name under marketplace, or under its bare name when marketplace is NULL, recording
 * it only when is_recording. 1 when it is settled; 0 with *code the exit code after saying why it is not.
 */
static int settles_name(const host_context *context, const host_name_request *request, const found_name *found,
                        const char *marketplace, int is_recording, int *code) {
    const runtime_marketplace_definition *names = runtime_marketplace_definition_of();
    runtime_marketplace_remember_argument argument = SPISOR_INIT(runtime_marketplace_remember_argument);
    runtime_marketplace_remember_answer answer = SPISOR_INIT(runtime_marketplace_remember_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    argument.state = context->state;
    argument.marketplace = marketplace;
    argument.name = found->bare;
    argument.id = found->id;
    argument.at = found->at;
    argument.at_count = found->at_count;
    argument.accept = request->accepted_name_id;
    argument.accept_at = request->accepted_at;
    argument.check_only = is_recording ? 0 : 1;
    spisor_status status = names->remember(names->context, &argument, &answer, &declined);
    int is_settled = status == SPISOR_OK && answer.memory != RUNTIME_MARKETPLACE_NEEDS_USER_ACCEPTANCE &&
                     answer.memory != RUNTIME_MARKETPLACE_NEEDS_AT_ACCEPTANCE;
    if (status != SPISOR_OK) {
        *code = cli_refuse_printably(host_refusal_json(&declined));
    } else if (!is_settled) {
        const char *label_parts[3] = {marketplace == NULL ? "" : marketplace, "/", found->bare};
        char *label = marketplace == NULL ? NULL : spisor_joined_text(label_parts, 3);
        const char *shown = marketplace == NULL || label == NULL ? found->bare : label;
        *code = answer.memory == RUNTIME_MARKETPLACE_NEEDS_AT_ACCEPTANCE
                    ? refuse_changed_at(shown, &answer, request->application)
                    : refuse_changed_name(shown, &answer, request->application);
        spisor_memory_release(label);
    }
    names->release_remember_answer(names->context, &answer);
    names->release_refusal(names->context, &declined);
    return is_settled;
}

/** Settles the qualified name and, when the user asked for a bare name, the bare one too. */
static int settles_names(const host_context *context, const host_name_request *request, const found_name *found, int is_recording,
                         int *code) {
    return settles_name(context, request, found, found->marketplace, is_recording, code) &&
           (!found->was_asked_bare || settles_name(context, request, found, NULL, is_recording, code));
}

static int install_found(const host_context *context, const host_name_request *request, const found_name *found) {
    cJSON *refusal = NULL;
    char *plugin_directory = plugin_directory_of(context, request->application, &refusal);
    if (plugin_directory == NULL) {
        return refusal == NULL ? refuse_out_of_memory() : cli_refuse_printably(refusal);
    }
    int code = CLI_EXIT_DONE;
    if (!settles_names(context, request, found, 0, &code)) {
        spisor_memory_release(plugin_directory);
        return code;
    }
    const runtime_install_definition *install = runtime_install_definition_of();
    runtime_install_by_id_argument argument = SPISOR_INIT(runtime_install_by_id_argument);
    runtime_install_by_id_answer installed = SPISOR_INIT(runtime_install_by_id_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    argument.id = found->id;
    argument.at = found->at;
    argument.at_count = found->at_count;
    argument.cache = context->cache;
    argument.plugin_directory = plugin_directory;
    argument.accept_rewrite = request->accepted_rewrite;
    argument.accept_number = request->accepted_number;
    spisor_status status = install->by_id(install->context, &argument, &installed, &declined);
    spisor_memory_release(plugin_directory);
    if (status != SPISOR_OK) {
        code = cli_refuse_printably(host_refusal_json(&declined));
    } else if (installed.needs_rewrite_acceptance) {
        code = refuse_rewritten_history(request->name, request->application, &installed);
    } else if (installed.needs_number_acceptance) {
        code = refuse_changed_number(request->name, request->application, &installed);
    } else if (settles_names(context, request, found, 1, &code)) {
        code = print_installed(context, &installed);
    }
    install->release_by_id_answer(install->context, &installed);
    install->release_refusal(install->context, &declined);
    return code;
}

static int install_looked_up(const host_context *context, const host_name_request *request,
                             const runtime_marketplace_lookup_answer *answer) {
    if (answer->match == RUNTIME_MARKETPLACE_AMBIGUOUS) {
        return refuse_ambiguous(request->name, answer->ambiguous, answer->ambiguous_count);
    }
    found_name found = {answer->marketplace, answer->id,          answer->at, answer->at_count,
                        bare_name_of(request->name), strchr(request->name, '/') == NULL};
    return found.id == NULL || found.marketplace == NULL ? refuse_not_found(request->name)
                                                         : install_found(context, request, &found);
}

/** Looks the name up in the copies and installs what it means. */
static int look_up_and_install(const host_context *context, const host_name_request *request,
                               const host_marketplace_copies *copies) {
    const runtime_marketplace_definition *marketplace = runtime_marketplace_definition_of();
    runtime_marketplace_lookup_argument argument = SPISOR_INIT(runtime_marketplace_lookup_argument);
    runtime_marketplace_lookup_answer answer = SPISOR_INIT(runtime_marketplace_lookup_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    argument.copies = copies->copies;
    argument.copy_count = copies->count;
    argument.name = request->name;
    spisor_status status = marketplace->lookup(marketplace->context, &argument, &answer, &declined);
    int code = status == SPISOR_OK     ? install_looked_up(context, request, &answer)
               : status == SPISOR_NONE ? refuse_not_found(request->name)
                                       : cli_refuse_printably(host_refusal_json(&declined));
    marketplace->release_lookup_answer(marketplace->context, &answer);
    marketplace->release_refusal(marketplace->context, &declined);
    return code;
}

int host_install_by_name(const host_context *context, const host_name_request *request) {
    cJSON *refusal = NULL;
    host_marketplace_copies copies;
    int code;
    if (!host_read_marketplace_copies(context, &copies, &refusal)) {
        code = refusal == NULL ? refuse_out_of_memory() : cli_refuse_printably(refusal);
    } else if (copies.count == 0) {
        code = refuse_no_marketplace(request->name);
    } else {
        code = look_up_and_install(context, request, &copies);
    }
    host_release_marketplace_copies(&copies);
    return code;
}
