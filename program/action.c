#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "cli/refusal.h"
#include "cli/output.h"
#include "cli/words.h"
#include "action_declaration.h"
#include "action_inputs.h"
#include "action_manifest.h"
#include "action_setting.h"
#include "action_stays.h"
#include "allocation.h"
#include "refusal_json.h"
#include "exposed_input.h"
#include "held_secrets.h"
#include "cli/child.h"
#include "cli/options.h"
#include "definition_support.h"
#include "json_members.h"
#include "json_service.h"
#include "program/action.h"
#include "program/layer_json.h"
#include "ready_entries.h"
#include "ready_inputs.h"
#include "run_result.h"
#include "runtime/hosts.h"
#include "program/secret_answers.h"
#include "secret_pipe.h"
#include "cli/terminal_question.h"

#define ACTION_USAGE "action needs the host id, the plugin and the action, and takes --input name=value as often as it needs"
#define OWN_ACTION_USAGE "action needs the plugin and the action, and takes --input name=value as often as it needs"
#define PAIR_PROBLEM "--input takes name=value, and one given here has no name or no ="

static char *problem_of(const char *first, const char *second) {
    const char *parts[2] = {first, second};
    return spisor_joined_text(parts, 2);
}

/** Adds one --input value, name=value, to input as a string; 1, or 0 with *problem set to text for the caller to release (NULL when memory ran out). */
static int add_input(cJSON *input, const char *pair, char **problem) {
    const char *equals = strchr(pair, '=');
    if (equals == NULL || equals == pair) {
        *problem = problem_of(PAIR_PROBLEM, "");
        return 0;
    }
    char *name = spisor_memory_allocate((size_t)(equals - pair) + 1);
    if (name == NULL) {
        return 0;
    }
    memcpy(name, pair, (size_t)(equals - pair));
    name[equals - pair] = 0;
    int added = 0;
    if (cJSON_HasObjectItem(input, name)) {
        *problem = problem_of("--input names the same input twice: ", name);
    } else {
        added = cJSON_AddStringToObject(input, name, equals + 1) != NULL;
    }
    spisor_memory_release(name);
    return added;
}

/** The object of every --input pair; NULL with *problem as add_input leaves it. */
static cJSON *input_of(const cJSON *pairs, char **problem) {
    cJSON *input = cJSON_CreateObject();
    *problem = NULL;
    int added = input != NULL;
    for (const cJSON *pair = pairs == NULL ? NULL : pairs->child; added && pair != NULL; pair = pair->next) {
        added = add_input(input, pair->valuestring, problem);
    }
    if (!added) {
        cJSON_Delete(input);
        return NULL;
    }
    return input;
}

/** Whether text, what an action answered, asks its user for one more input. */
static int is_question(const char *text) {
    cJSON *answered = cJSON_Parse(text);
    int asks = runtime_is_question(answered);
    cJSON_Delete(answered);
    return asks;
}

/**
 * Prints what the action's run wrote to result: its result on standard output when it answered, or why it failed on
 * standard error; 0 when memory ran out. *asks is set to whether it asks for one more input.
 */
static int answer_result(const char *result, int exit_code, int *asks) {
    int out_of_memory = 0;
    int failed = exit_code != 0;
    char *text = failed ? runtime_take_failure(result, &out_of_memory) : runtime_take_result(result, 0, &out_of_memory);
    *asks = text != NULL && !failed && is_question(text);
    if (text != NULL) {
        cli_write(failed, text);
        cli_write(failed, "\n");
    }
    spisor_memory_release(text);
    return !out_of_memory;
}

/** The start of the one layer that runs an action of a plugin, its result written to result; NULL with *refusal set. */
static cJSON *action_layer(const program_action_caller *caller, const char *host_id,
                           const char *const *action_arguments, const char *result, cJSON **refusal) {
    const runtime_hosts_definition *hosts = caller->hosts;
    runtime_hosts_layer_start_argument argument = SPISOR_INIT(runtime_hosts_layer_start_argument);
    runtime_hosts_layer_start_answer answer = SPISOR_INIT(runtime_hosts_layer_start_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable *environment = runtime_variables_of_json(caller->environment, &argument.environment_count);
    argument.environment = environment;
    argument.loader_id = host_id;
    argument.mode = RUNTIME_HOSTS_LAYER_ACTION;
    argument.plugin = action_arguments[1];
    argument.action = action_arguments[2];
    argument.input = action_arguments[3];
    argument.result = result;
    spisor_status status = environment == NULL ? SPISOR_OUT_OF_MEMORY
                                               : hosts->layer_start(hosts->context, &argument, &answer, &why);
    cJSON *start = status == SPISOR_OK && answer.layer_count > 0 ? program_layer_json(&answer.layers[0]) : NULL;
    *refusal = runtime_refusal_of(&why);
    hosts->release_layer_start_answer(hosts->context, &answer);
    hosts->release_refusal(hosts->context, &why);
    spisor_memory_release(environment);
    return start;
}

static cJSON *command_line_start_refusal(const program_action *request) {
    const char *parts[4] = {request->host_id, " cannot hand ", request->plugin,
                            "'s action the secret it takes: its start is given every input on its command line"};
    return cli_refusal(parts, 4, "run the action through a loader that runs the plugin");
}

static int ends_with(const char *name, const char *ending) {
    size_t length = strlen(name);
    size_t ending_length = strlen(ending);
    if (length < ending_length) {
        return 0;
    }
    for (name += length - ending_length; *name != 0; name++, ending++) {
        if (tolower((unsigned char)*name) != *ending) {
            return 0;
        }
    }
    return 1;
}

/** Whether name, in any case, ends as the name of a secret does: `key`, `apiKey` and `access_token`, not `keyboard`. */
static int looks_like_a_secret(const char *name) {
    static const char *const endings[] = {"key",    "token",      "secret",     "password",
                                          "passwd", "passphrase", "credential", "credentials"};
    for (size_t index = 0; index < sizeof endings / sizeof *endings; index++) {
        if (ends_with(name, endings[index])) {
            return 1;
        }
    }
    return 0;
}

/**
 * Says of each input named like a secret that its value was shown, for an action whose plugin declares no inputs.
 *
 * @implNote Never refuses it: only the plugin knows whether it means a secret.
 */
static void warn_of_shown_secrets(const cJSON *input) {
    const cJSON *member;
    cJSON_ArrayForEach(member, input) {
        char *name = looks_like_a_secret(member->string) ? cli_printable(member->string) : NULL;
        if (name != NULL) {
            cli_write(1, "warning: the value of the input ");
            cli_write(1, name);
            cli_write(1, " stood on the command line, where every program of this user can read it, and the shell's "
                          "history may hold it; if it is a secret, replace it\n");
        }
        spisor_memory_release(name);
    }
}

static int is_yes(const char *answer) {
    return answer != NULL && (strcmp(answer, "y") == 0 || strcmp(answer, "Y") == 0 || strcmp(answer, "yes") == 0);
}

/** Asks on the terminal whether the plugin may reach what the action adds, or may no more what it takes out. */
static int asks_to_allow(const program_action *request, const cJSON *manifest, const char *reach) {
    int adds = cJSON_HasObjectItem(runtime_action_setting(manifest, request->action), "add");
    char *shown = cli_printable(reach);
    const char *name = runtime_json_text(manifest, "displayName");
    const char *parts[5] = {name == NULL ? request->plugin : name, adds ? " may then reach " : " may then no longer reach ",
                            shown, adds ? ", and what you give it for that goes there." : ".", " Go on? [y/N] "};
    char *question = shown == NULL ? NULL : spisor_joined_text(parts, 5);
    cli_terminal terminal = cli_controlling_terminal();
    char *answer = question == NULL || !cli_output_is_terminal() ? NULL : cli_ask_on_terminal(question, &terminal);
    int allowed = is_yes(answer);
    spisor_memory_release(answer);
    spisor_memory_release(question);
    spisor_memory_release(shown);
    return allowed;
}

/**
 * Has the user agree to what the action changes of what its plugin may reach, kept in *reach, freed; 0 with *refusal
 * set when nobody does, or with it NULL when memory runs out.
 */
static int agrees(const program_action_caller *caller, const program_action *request, const cJSON *manifest, char **reach,
                  cJSON **refusal) {
    runtime_action_change change = {caller->environment, request->host_id, manifest, request->action, request->input,
                                    request->allowed, NULL};
    if (!runtime_action_reach(&change, reach, refusal)) {
        return 0;
    }
    if (*reach == NULL || (request->allowed != NULL && strcmp(*reach, request->allowed) == 0) ||
        asks_to_allow(request, manifest, *reach)) {
        return 1;
    }
    const char *parts[4] = {request->plugin, " was not allowed to have changed what it may reach: ", *reach, ""};
    *refusal = cli_refusal(parts, 4, RUNTIME_ALLOW_FIX);
    return 0;
}

/**
 * Reads the secrets the action declares in the plugin's installed manifest, freed by the caller as *manifest and NULL
 * when it cannot be read, into *secrets, left NULL for an action that takes none; 0 with *refusal set when --input gave one or lacks a text the action needs, none can be read, or host_id's
 * recorded start could not hand one over, or with it NULL when memory runs out. The texts are looked at before a secret
 * is asked for, and what the action changes of what the plugin may reach is agreed to, kept in *reach, so nobody types one
 * for an action that cannot run.
 *
 * @implNote A manifest that cannot be read here refuses nothing by itself: the start of a loader refuses every input of
 * such a plugin, and a background host's plugins need not be installed in this cache.
 */
static int read_secrets(const program_action_caller *caller, const program_action *request, int in_session_host,
                        cJSON **secrets, cJSON **manifest, char **reach, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *unread = NULL;
    cJSON *description = runtime_installed_manifest(caller->environment, request->host_id, request->plugin, &unread);
    int known = description != NULL;
    *manifest = description;
    out_of_memory = !known && unread == NULL;
    cJSON_Delete(unread);
    if (known && request->input->child != NULL) {
        *refusal = runtime_exposed_input_refusal(description, request->action, request->input, &out_of_memory);
    }
    if (known && *refusal == NULL && !out_of_memory) {
        out_of_memory = !runtime_fill_from_entry(description, request->action, request->input, refusal) &&
                        *refusal == NULL;
    }
    if (known && *refusal == NULL && !out_of_memory) {
        *refusal = runtime_missing_input_refusal(description, request->action, request->input, 0, &out_of_memory);
    }
    if (known && *refusal == NULL && !out_of_memory) {
        out_of_memory = !runtime_ready_inputs(description, request->action, request->input, refusal) &&
                        *refusal == NULL;
    }
    if (*refusal == NULL && !out_of_memory && runtime_action_inputs(description, request->action) == NULL) {
        warn_of_shown_secrets(request->input);
    }
    if (known && *refusal == NULL && !out_of_memory) {
        out_of_memory = !agrees(caller, request, description, reach, refusal) && *refusal == NULL;
    }
    int takes = known && *refusal == NULL && !out_of_memory && runtime_takes_secrets(description, request->action);
    if (takes && !in_session_host) {
        *refusal = command_line_start_refusal(request);
    } else if (takes) {
        *secrets = program_read_secrets(runtime_action_inputs(description, request->action), refusal);
    }
    return *refusal == NULL && !out_of_memory && (!takes || *secrets != NULL);
}

/** cli_run_child of start, handing it secrets through a pipe when there are any. */
static int run_start(const cJSON *start, const cJSON *secrets, int *exit_code, cJSON **refusal) {
    runtime_secret_pipe pipe;
    if (secrets != NULL && !runtime_open_secret_pipe(secrets, &pipe, refusal)) {
        return 0;
    }
    int ran = cli_run_child(runtime_json_text(start, "executable"), cJSON_GetObjectItemCaseSensitive(start, "arguments"),
                             cJSON_GetObjectItemCaseSensitive(start, "environment"), secrets == NULL ? NULL : &pipe.read_end,
                             NULL, exit_code, refusal);
    if (secrets != NULL) {
        runtime_close_secret_pipe(&pipe);
    }
    return ran;
}

/**
 * Runs the start the registration of host_id records, or the layer of a loader's plugin when it records none,
 * with the arguments action, plugin, action and input, as this process's child sharing its terminal, but for the
 * standard input it reads secrets from when there are any, and answers its exit code. A loader's layer is also given a result path of this process's own, at which nothing stands,
 * whose result is printed once the child exited 0 and the file removed before answering.
 *
 * @param asks set to whether its result asks for one more input.
 * @implNote A background host's recorded start is the archived host's, which takes no result path.
 */
static int run_action(const program_action_caller *caller, const char *host_id, const char *const *action_arguments,
                      int in_session_host, const cJSON *secrets, int *asks) {
    cJSON *refusal = NULL;
    int out_of_memory = 0;
    char *result = in_session_host ? runtime_fresh_result_path(caller->state, &out_of_memory) : NULL;
    cJSON *start = NULL;
    if (in_session_host && result == NULL) {
        return cli_refuse(out_of_memory ? NULL
                                         : runtime_refusal(RUNTIME_UNNAMED_RESULT_MESSAGE, RUNTIME_UNNAMED_RESULT_FIX));
    }
    start = in_session_host ? action_layer(caller, host_id, action_arguments, result, &refusal)
                            : caller->recorded_start(caller->context, host_id, action_arguments, 4, &refusal);
    int exit_code = 1;
    int ran = start != NULL && run_start(start, secrets, &exit_code, &refusal);
    int answered = result == NULL || answer_result(result, ran ? exit_code : 1, asks);
    cJSON_Delete(start);
    spisor_memory_release(result);
    if (!answered) {
        cJSON_Delete(refusal);
        return cli_refuse(NULL);
    }
    return ran ? exit_code : cli_refuse(refusal);
}

/**
 * run_action once the setting the action declares was changed, a change it added taken back when the action failed or asks
 * for more. Where that cannot be, it is said behind what the action said, whose exit code stands.
 */
static int run_changing(const program_action_caller *caller, const program_action *request, int in_session_host,
                        const cJSON *manifest, const char *reach, const cJSON *secrets) {
    runtime_action_change change = {caller->environment, request->host_id, manifest, request->action, request->input,
                                    reach, NULL};
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    cJSON *refusal = NULL;
    char *input = cJSON_PrintUnformatted(request->input);
    const char *action_arguments[4] = {"action", request->plugin, request->action, input};
    if (input == NULL || !runtime_make_action_change(&change, &wait, &refusal)) {
        cJSON_free(input);
        return cli_refuse(refusal);
    }
    int asks = 0;
    int code = run_action(caller, request->host_id, action_arguments, in_session_host, secrets, &asks);
    int is_ended = runtime_end_action_change(&change, code == 0 && !asks, &refusal);
    cJSON_free(input);
    if (!is_ended) {
        cli_refuse(refusal == NULL ? runtime_refusal(RUNTIME_STAYS_MESSAGE, RUNTIME_STAYS_FIX) : refusal);
    }
    return code;
}

int program_run_action(const program_action_caller *caller, const program_action *request) {
    int in_session_host = caller->records_start == NULL || !caller->records_start(caller->context, request->host_id);
    cJSON *refusal = NULL;
    cJSON *secrets = NULL;
    cJSON *manifest = NULL;
    char *reach = NULL;
    int code = read_secrets(caller, request, in_session_host, &secrets, &manifest, &reach, &refusal)
                   ? run_changing(caller, request, in_session_host, manifest, reach, secrets)
                   : cli_refuse(refusal);
    spisor_memory_release(reach);
    cJSON_Delete(manifest);
    runtime_free_secrets(secrets);
    return code;
}

static int misuse_and_free(char *problem) {
    int code = cli_misuse(problem == NULL ? "out of memory" : problem);
    spisor_memory_release(problem);
    return code;
}

int program_read_action(program_action *action, const char *host_id, int count, char **arguments) {
    int names_host = host_id == NULL;
    char *problem = NULL;
    memset(action, 0, sizeof *action);
    action->options[0].name = "input";
    action->options[1].name = "allow";
    action->words = cJSON_CreateArray();
    int is_parsed = action->words != NULL &&
                    cli_parse_options(count, arguments, action->options, ACTION_OPTIONS, action->words, &problem);
    if (!is_parsed) {
        return misuse_and_free(problem);
    }
    if (cJSON_GetArraySize(action->words) != 2 + names_host) {
        return cli_misuse(names_host ? ACTION_USAGE : OWN_ACTION_USAGE);
    }
    action->input = input_of(action->options[0].values, &problem);
    action->host_id = names_host ? action->words->child->valuestring : host_id;
    action->plugin = cJSON_GetArrayItem(action->words, names_host)->valuestring;
    action->action = cJSON_GetArrayItem(action->words, names_host + 1)->valuestring;
    action->allowed = cli_last_value(&action->options[1]);
    return action->input == NULL ? misuse_and_free(problem) : CLI_EXIT_DONE;
}

void program_free_action(program_action *action) {
    cJSON_Delete(action->input);
    cJSON_Delete(action->words);
    cli_free_options(action->options, ACTION_OPTIONS);
}
