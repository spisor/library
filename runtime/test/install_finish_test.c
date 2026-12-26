#include "install_fixture.h"
#include "recorded_hints.h"

#include "active_set.h"
#include "changes_call.h"
#include "hosts_call.h"
#include "install_ecosystem.h"
#include "install_finish.h"
#include "install_report.h"
#include "text_copy.h"
#include "unfinished.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

/**
 * @file
 * Who finishes an install that was stopped after its switch, and that two who do so at once leave both results. The
 * native hosts are loaders for invented editors, and their program is this test itself, asked as `register`.
 */

#define QUILL "quill-loader"
#define NIB "nib-loader"
#define DOOR "quill-proxy"
#define NOTES "quill-notes"
#define CLOSING "close every Quill window"
#define STARTS "starts.log"
#define SAYS "FIXTURE_SAYS"
#if defined(_WIN32)
#define EXECUTABLE_ENDING ".exe"
#define PROGRAM_ENDING ".cmd"
#else
#define EXECUTABLE_ENDING ""
#define PROGRAM_ENDING ""
#endif

static const char *own_program;

static cJSON *full_environment(const install_base *base) {
    cJSON *environment = environment_of(base);
    cJSON_AddStringToObject(environment, "SPISOR_HOME", base->portable);
    cJSON_AddStringToObject(environment, "SPISOR_STATE", base->state);
    cJSON_AddStringToObject(environment, "SPISOR_CACHE", base->cache);
    cJSON_AddStringToObject(environment, "LOCALAPPDATA", base->user);
#if defined(_WIN32)
    cJSON_AddStringToObject(environment, "SystemRoot", getenv("SystemRoot"));
#endif
    return environment;
}

/** What a native host does for itself: its registration first, held apart from the entry that ends it. */
static catalog_answer register_itself(const install_base *base, const char *id, const char *version) {
    cJSON *request = cJSON_CreateObject();
    char *home = runtime_joined(base->user, id);
    cJSON_AddItemToObject(request, "places", places_of(base));
    cJSON_AddItemToObject(request, "environment", full_environment(base));
    cJSON *identity = cJSON_AddObjectToObject(request, "identity");
    cJSON_AddStringToObject(identity, "id", id);
    cJSON_AddStringToObject(identity, "kind", "host");
    cJSON_AddStringToObject(identity, "version", version);
    cJSON_AddStringToObject(identity, "home", home);
    cJSON_AddFalseToObject(identity, "requiresCommand");
    cJSON_AddItemToObject(identity, "commands", cJSON_CreateArray());
    cJSON *provenance = cJSON_AddObjectToObject(request, "provenance");
    cJSON_AddStringToObject(provenance, "method", "catalog");
    cJSON_AddStringToObject(provenance, "version", version);
    cJSON_AddStringToObject(provenance, "location", home);
    cJSON_AddStringToObject(provenance, "os", "fixture");
    cJSON_AddStringToObject(provenance, "architecture", "fixture");
    cJSON_AddStringToObject(provenance, "installedAt", "2026-12-26T10:00:00Z");
    spisor_memory_release(home);
    return hosts_call(HOSTS_REGISTER, request);
}

static spisor_status write_own_entry(const install_base *base, const char *id) {
    char root[2048];
    snprintf(root, sizeof root, "%s/entries/%s", base->state, id);
    cJSON *entry = cJSON_CreateArray();
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "directory");
    cJSON_AddStringToObject(change, "path", root);
    CHECK(spisor_make_directories(base->state) == SPISOR_OK);
    char *entries = runtime_joined(base->state, "entries");
    CHECK(spisor_make_directories(entries) == SPISOR_OK);
    spisor_memory_release(entries);
    cJSON_AddItemToArray(entry, change);
    changes_result settled = changes_settle_in_call(base->state, base->cache, id, root, entry);
    cJSON_Delete(settled.tree);
    return settled.status;
}

static char *variable(const char *name) {
    const char *value = getenv(name);
    return value == NULL ? NULL : spisor_copy_text(value);
}

static void write_answer(const char *result, const char *text) {
    write_file(result, text);
}

/** The program of a native host: `<cache>/bundles/<id>/<version>/<platform>/<id> register --result <file>`. */
static int answer_as_program(int count, char **arguments) {
    char id[128] = "";
    char version[128] = "";
    install_base base;
    memset(&base, 0, sizeof base);
    base.portable = variable("SPISOR_HOME");
    base.state = variable("SPISOR_STATE");
    base.cache = variable("SPISOR_CACHE");
    base.user = variable("HOME");
    base.path = variable("PATH");
    base.entries = variable("SPISOR_PATH_ENTRIES");
    const char *says = getenv(SAYS);
    const char *bundle = strstr(arguments[0], "bundles");
    CHECK(count == 4 && strcmp(arguments[2], "--result") == 0 && bundle != NULL);
    CHECK(bundle != NULL && sscanf(bundle, "bundles%*[/\\]%127[^/\\]%*[/\\]%127[^/\\]", id, version) == 2);
    char *log = runtime_joined(base.user, STARTS);
    CHECK(spisor_append_file(log, (const uint8_t *)"start\n", 6) == SPISOR_OK);
    if (says != NULL && strcmp(says, "nothing") == 0) {
        return 0;
    }
    if (says != NULL && strcmp(says, "crash") == 0) {
        fputs("the ink ran out", stderr);
        return 9;
    }
    if (says != NULL) {
        write_answer(arguments[3], says);
        return strstr(says, "refused") != NULL;
    }
    catalog_answer registered = register_itself(&base, id, version);
    int is_whole = registered.status == SPISOR_OK && write_own_entry(&base, id) == SPISOR_OK;
    cJSON_DeleteItemFromObjectCaseSensitive(registered.tree, "provenance");
    char *home = runtime_joined(base.user, id);
    cJSON_AddStringToObject(registered.tree, "home", home);
    char *text = cJSON_PrintUnformatted(registered.tree);
    write_answer(arguments[3], text);
    return !is_whole;
}

static int starts_of(const install_base *base) {
    char *log = text_in(base->user, STARTS);
    int count = 0;
    for (const char *line = log; line != NULL && *line != 0; line++) {
        count += *line == '\n';
    }
    spisor_memory_release(log);
    return count;
}

/** spisor-host, on Windows with the launcher a command's shim is a copy of, which no other bundle carries. */
static void list_spisor_host(install_base *base, const char *version) {
    list_host(base, "spisor-host", version, "native", NULL);
#if defined(_WIN32)
    char key[256];
    snprintf(key, sizeof key, "%s/runtime-launcher.exe", runtime_platform_key());
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(base->items, "spisor-host"), "versions");
    cJSON *files = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(versions, version), "files");
    cJSON_AddItemToObject(files, key,
                          served_copy(base, "spisor-host", version, key, RUNTIME_LAUNCHER_PATH));
#endif
}

static void list_world(install_base *base, const char *version) {
    list_spisor_host(base, version);
    list_library(base, "runtime", version);
    list_library(base, "forebay-library", version);
    list_language_host(base, "fixture-one", "native", version, "{\"entry\": \"program\", \"runtime\": \"native\"}");
    list_plugin(base, DOOR, version, "fixture-one");
    list_plugin(base, NOTES, version, "fixture-one");
    list_native_program(base, QUILL, version, "Quill", own_program,
                        "\"commands\": [\"quill\"], \"frontDoor\": \"" DOOR "\", \"requires\": [\"" NOTES "\"], "
                        "\"libraries\": [\"runtime\"], \"closing\": \"" CLOSING "\", \"servesInside\": true");
    list_native_program(base, NIB, version, "Nib", own_program, "\"commands\": [\"nib\"]");
    write_catalog(base);
}

/** Installs base's catalog with the hosts chosen, both NULL or arrays; environment is deleted. The report. */
static cJSON *install_hosts(const install_base *base, const char *hosts, const char *approved, cJSON *environment) {
    cJSON *sources = local_sources(base);
    cJSON *places = places_of(base);
    cJSON *choices = cJSON_CreateObject();
    cJSON *chosen = hosts == NULL ? NULL : parsed(hosts);
    cJSON *names = approved == NULL ? NULL : parsed(approved);
    cJSON *refusal = NULL;
    runtime_install_ecosystem_request request = {sources, places, environment, choices, NULL,
                                                 NULL,    NULL,   names,       chosen};
    cJSON *report = runtime_install_ecosystem(&request, NULL, NULL, &refusal);
    if (report == NULL) {
        fprintf(stderr, "the install was refused: %s\n", text_at(refusal, "message"));
        check_failures++;
    }
    cJSON_Delete(refusal);
    cJSON_Delete(names);
    cJSON_Delete(chosen);
    cJSON_Delete(choices);
    cJSON_Delete(places);
    cJSON_Delete(environment);
    cJSON_Delete(sources);
    return report;
}

static cJSON *environment_saying(const install_base *base, const char *says) {
    cJSON *environment = full_environment(base);
    if (says != NULL) {
        cJSON_AddStringToObject(environment, SAYS, says);
    }
    return environment;
}

static cJSON *registration_of(const install_base *base, const char *id) {
    char rest[256];
    snprintf(rest, sizeof rest, "hosts/%s.json", id);
    return json_in(base->state, rest);
}

static void forget_registration(const install_base *base, const char *id) {
    char rest[256];
    snprintf(rest, sizeof rest, "hosts/%s.json", id);
    char *path = runtime_joined(base->state, rest);
    CHECK(remove(path) == 0);
    spisor_memory_release(path);
}

static void expect_registered_at(const install_base *base, const char *id, const char *version, const char *label) {
    cJSON *registration = registration_of(base, id);
    check_text(text_at(registration, "version"), version, label);
    cJSON_Delete(registration);
}

/** The parts the set in use still keeps, joined by blanks and sorted as they stand there. */
static void expect_unfinished(const install_base *base, const char *expected, const char *label) {
    char parts[512] = "";
    cJSON *set = recorded_set(base->cache);
    const cJSON *part;
    cJSON_ArrayForEach(part, cJSON_GetObjectItemCaseSensitive(set, "unfinished")) {
        strcat(parts, parts[0] == 0 ? "" : " ");
        strcat(parts, part->string);
    }
    check_text(parts, expected, label);
    cJSON_Delete(set);
}

static void expect_no_own_reference(const install_base *base, const char *label) {
    cJSON *references = json_in(base->state, "bundles/spisor-host.json");
    cJSON *run = cJSON_GetObjectItemCaseSensitive(references, "run");
    CHECK(cJSON_GetObjectItemCaseSensitive(run, "runtime") != NULL);
    if (cJSON_GetObjectItemCaseSensitive(run, QUILL) != NULL || cJSON_GetObjectItemCaseSensitive(run, NIB) != NULL) {
        fprintf(stderr, "%s: spisor-host references a native host\n", label);
        check_failures++;
    }
    cJSON_Delete(references);
}

static void start_world(install_base *base, const char *label) {
    start_install_base(base, "finish", label);
    list_world(base, "1.0.0");
}

/**
 * An install of Quill, and of Nib too with both, stopped right after its switch: the set keeps every part of it, and
 * neither spisor-host nor a native host is registered.
 */
static void start_stopped(install_base *base, const char *label, int both, const char *approved) {
    start_world(base, label);
    cJSON *report = install_hosts(base, both ? "[\"" QUILL "\", \"" NIB "\"]" : "[\"" QUILL "\"]", NULL,
                                  full_environment(base));
    expect_json(value_at(report, "unavailable"), "[]", "the install that is stopped");
    cJSON_Delete(report);
    char *command = runtime_joined(base->user, STARTS);
    CHECK(remove(command) == 0);
    spisor_memory_release(command);
    cJSON *places = places_of(base);
    cJSON *refusal = NULL;
    forget_registration(base, "spisor-host");
    forget_registration(base, QUILL);
    if (both) {
        forget_registration(base, NIB);
    }
    cJSON *set = recorded_set(base->cache);
    cJSON *unfinished = cJSON_AddObjectToObject(set, "unfinished");
    cJSON_AddItemToObject(unfinished, "sources", local_sources(base));
    cJSON_AddItemToObject(unfinished, "enable", parsed("[\"" NOTES "\"]"));
    cJSON_AddTrueToObject(unfinished, "ownHost");
    cJSON_AddItemToObject(unfinished, "applications", cJSON_CreateArray());
    cJSON_AddItemToObject(unfinished, "nativeHosts",
                          parsed(both ? "[{\"id\": \"" QUILL "\"}, {\"id\": \"" NIB "\"}]"
                                      : "[{\"id\": \"" QUILL "\"}]"));
    if (approved != NULL) {
        cJSON_AddItemToObject(unfinished, "approvedCommands", parsed(approved));
    }
    write_recorded_set(base->cache, set);
    cJSON_Delete(set);
    cJSON_Delete(refusal);
    cJSON_Delete(places);
}

/** Who finishes. */
typedef enum finisher { A_COMMAND, A_LAYER, THE_HOST_ITSELF, FINISHERS } finisher;

static const char *const FINISHER_NAMES[] = {"a command", "a layer", "the host itself"};

/** One finisher taken apart, so that another can come in between: what it read, what it did, and what it writes. */
typedef struct finish_steps {
    finisher who;
    const install_base *base;
    cJSON *places;
    cJSON *environment;
    runtime_install_run run;
    runtime_finished finished;
} finish_steps;

static void read_unfinished(finish_steps *steps, finisher who, const install_base *base) {
    memset(steps, 0, sizeof *steps);
    steps->who = who;
    steps->base = base;
    steps->places = places_of(base);
    steps->environment = full_environment(base);
    steps->run.places = steps->places;
    steps->run.portable = base->portable;
    steps->run.state = base->state;
    steps->run.cache = base->cache;
    steps->run.environment = steps->environment;
    steps->run.platform = runtime_platform_key();
    steps->run.draft = recorded_set(base->cache);
    steps->run.approved_commands = runtime_unfinished_approvals(steps->run.draft);
    steps->run.report = runtime_install_new_report();
}

static void do_unfinished(finish_steps *steps) {
    if (steps->who == THE_HOST_ITSELF) {
        catalog_answer registered = register_itself(steps->base, QUILL, "1.0.0");
        CHECK(registered.status == SPISOR_OK);
        cJSON_Delete(registered.tree);
        return;
    }
    CHECK(runtime_finish_steps(&steps->run, value_at(steps->run.draft, "unfinished"),
                               steps->who == A_COMMAND ? RUNTIME_FINISH_EVERYTHING : RUNTIME_FINISH_SHARED_STEPS,
                               &steps->finished));
    CHECK(!steps->finished.is_refused);
}

static void write_finished(finish_steps *steps) {
    cJSON *refusal = NULL;
    if (steps->who == THE_HOST_ITSELF) {
        CHECK(write_own_entry(steps->base, QUILL) == SPISOR_OK);
    } else {
        CHECK(runtime_settle_done(&steps->run, steps->finished.done, &refusal));
    }
    cJSON_Delete(refusal);
    cJSON_Delete(steps->finished.done);
    cJSON_Delete(steps->run.report);
    cJSON_Delete(steps->run.draft);
    cJSON_Delete(steps->environment);
    cJSON_Delete(steps->places);
}

static void finish_whole(finisher who, const install_base *base) {
    finish_steps steps;
    read_unfinished(&steps, who, base);
    if (value_at(steps.run.draft, "unfinished") == NULL && who != THE_HOST_ITSELF) {
        cJSON_Delete(steps.run.report);
        cJSON_Delete(steps.run.draft);
        cJSON_Delete(steps.environment);
        cJSON_Delete(steps.places);
        return;
    }
    do_unfinished(&steps);
    write_finished(&steps);
}

static void expect_both_results(const install_base *base, finisher first, finisher second, const char *label) {
    int shared = first != THE_HOST_ITSELF || second != THE_HOST_ITSELF;
    int native = first != A_LAYER || second != A_LAYER;
    cJSON *own = registration_of(base, "spisor-host");
    cJSON *quill = registration_of(base, QUILL);
    CHECK((own != NULL) == shared);
    CHECK((quill != NULL) == native);
    cJSON_Delete(quill);
    cJSON_Delete(own);
    expect_unfinished(base,
                      shared && native ? "" : native ? "sources enable ownHost" : "applications nativeHosts", label);
    if (shared) {
        expect_no_own_reference(base, label);
    }
    CHECK(first == A_COMMAND || second == A_COMMAND || starts_of(base) == 0);
}

static void two_who_finish_at_once_leave_both_results(void) {
    for (int first = 0; first < FINISHERS; first++) {
        for (int second = 0; second < FINISHERS; second++) {
            for (int is_done = 0; is_done < 2; is_done++) {
                char label[128];
                install_base base;
                finish_steps held;
                snprintf(label, sizeof label, "%s held %s, meanwhile %s", FINISHER_NAMES[first],
                         is_done ? "before it writes" : "after it read", FINISHER_NAMES[second]);
                start_stopped(&base, "pair", 0, NULL);
                read_unfinished(&held, (finisher)first, &base);
                if (is_done) {
                    do_unfinished(&held);
                }
                finish_whole((finisher)second, &base);
                if (!is_done) {
                    do_unfinished(&held);
                }
                write_finished(&held);
                expect_both_results(&base, (finisher)first, (finisher)second, label);
                finish_install_base(&base);
            }
        }
    }
}

static void an_install_has_a_native_host_register_itself(void) {
    install_base base;
    start_world(&base, "registers");
    cJSON *report = install_hosts(&base, "[\"" QUILL "\"]", NULL, full_environment(&base));
    expect_json(value_at(report, "unavailable"), "[]", "nothing refused");
    const cJSON *row = cJSON_GetArrayItem(value_at(report, "loaders"), 0);
    check_text(text_at(row, "label"), "Quill", "the row's label");
    expect_json(value_at(row, "commands"), "[\"quill\"]", "the commands it has");
    expect_json(value_at(row, "refusedCommands"), "[]", "none refused");
    cJSON_Delete(report);
    CHECK(starts_of(&base) == 1);
    expect_unfinished(&base, "", "nothing left");
    cJSON *registration = registration_of(&base, QUILL);
    check_text(text_at(registration, "version"), "1.0.0", "the version");
    check_text(text_at(registration, "label"), "Quill", "the label");
    check_text(text_at(registration, "closing"), CLOSING, "the closing words");
    check_text(text_at(registration, "frontDoor"), DOOR, "the front door");
    expect_json(value_at(registration, "requires"), "[\"" NOTES "\"]", "what it requires");
    CHECK(cJSON_IsTrue(value_at(registration, "servesInside")));
    cJSON_Delete(registration);
    cJSON *references = json_in(base.state, "bundles/" QUILL ".json");
    expect_json(value_at(references, "run"),
                "{\"" QUILL "\": \"1.0.0\", \"" DOOR "\": \"1.0.0\", \"" NOTES "\": \"1.0.0\"}", "its references");
    cJSON_Delete(references);
    expect_no_own_reference(&base, "after an install");
    finish_install_base(&base);
}

/** A program that wrote its own name's command again over the shim a host holds. */
static void place_command(const install_base *base, const char *name) {
    char file[128];
    snprintf(file, sizeof file, "%s" PROGRAM_ENDING, name);
    write_in(base->path, file, "@echo off\r\n");
#if !defined(_WIN32)
    char *path = runtime_joined(base->path, file);
    CHECK(chmod(path, 0755) == 0);
    spisor_memory_release(path);
#endif
}

static void expect_command(const install_base *base, const char *id, int is_held, const char *label) {
    cJSON *registration = registration_of(base, id);
    int held = 0;
    const cJSON *command;
    cJSON_ArrayForEach(command, value_at(registration, "commands")) {
        const char *state = text_at(command, "state");
        held = held || (state != NULL && strcmp(state, "active") == 0);
    }
    if (held != is_held) {
        fprintf(stderr, "%s: %s %s its command\n", label, id, held ? "holds" : "lacks");
        check_failures++;
    }
    cJSON_Delete(registration);
}

static void a_name_given_up_before_the_stop_is_taken_without_asking_again(void) {
    install_base base;
    start_world(&base, "refused-name");
    place_command(&base, "quill");
    cJSON_Delete(install_hosts(&base, "[\"" QUILL "\"]", NULL, full_environment(&base)));
    expect_command(&base, QUILL, 0, "nobody gave the name up");
    finish_install_base(&base);

    start_stopped(&base, "given-up", 1, "[\"quill\"]");
    char *shims = runtime_joined(base.state, "bin");
    CHECK(runtime_remove_tree(shims) == SPISOR_OK);
    spisor_memory_release(shims);
    place_command(&base, "quill");
    catalog_answer nib = register_itself(&base, NIB, "1.0.0");
    CHECK(nib.status == SPISOR_OK && write_own_entry(&base, NIB) == SPISOR_OK);
    cJSON_Delete(nib.tree);
    expect_unfinished(&base, "sources enable ownHost applications nativeHosts approvedCommands", "Nib went first");
    finish_whole(THE_HOST_ITSELF, &base);
    expect_command(&base, QUILL, 1, "given up before the stop");
    finish_whole(A_LAYER, &base);
    expect_unfinished(&base, "", "the last host is out");
    finish_install_base(&base);
}

static void a_host_that_registers_itself_leaves_the_others_row_and_starts_nothing(void) {
    install_base base;
    start_stopped(&base, "others-row", 1, NULL);
    finish_whole(THE_HOST_ITSELF, &base);
    cJSON *set = recorded_set(base.cache);
    expect_json(value_at(set, "unfinished/nativeHosts"), "[{\"id\": \"" NIB "\"}]", "the other's row");
    cJSON_Delete(set);
    CHECK(starts_of(&base) == 0);
    CHECK(registration_of(&base, NIB) == NULL);
    finish_install_base(&base);
}

static cJSON *finish_as(const install_base *base, runtime_finish_scope scope, const char *says, int *finished) {
    cJSON *places = places_of(base);
    cJSON *environment = environment_saying(base, says);
    cJSON *refusal = NULL;
    *finished = runtime_finish_install(places, environment, scope, &refusal);
    cJSON_Delete(environment);
    cJSON_Delete(places);
    return refusal;
}

static void a_layer_finishes_the_shared_steps_and_starts_no_program(void) {
    install_base base;
    int finished = 0;
    start_stopped(&base, "layer", 1, NULL);
    CHECK(finish_as(&base, RUNTIME_FINISH_SHARED_STEPS, NULL, &finished) == NULL && finished);
    CHECK(starts_of(&base) == 0);
    expect_registered_at(&base, "spisor-host", "1.0.0", "a shared step");
    expect_unfinished(&base, "applications nativeHosts", "the hosts' rows are left");
    CHECK(finish_as(&base, RUNTIME_FINISH_EVERYTHING, NULL, &finished) == NULL && finished);
    CHECK(starts_of(&base) == 2);
    expect_unfinished(&base, "", "a command did the rest");
    finish_install_base(&base);
}

static void a_missing_application_is_done_until_the_next_install(void) {
    static const char *const MISSING = "{\"missing\": {\"message\": \"no Quill was found\", \"fix\": \"install it\"}}";
    install_base base;
    int finished = 0;
    start_world(&base, "missing");
    cJSON *report = install_hosts(&base, "[\"" QUILL "\"]", NULL, environment_saying(&base, MISSING));
    expect_json(value_at(report, "unavailable"), "[]", "it is no failure");
    const cJSON *row = cJSON_GetArrayItem(value_at(report, "loaders"), 0);
    check_text(text_at(value_at(row, "missing"), "message"), "no Quill was found", "its own words");
    cJSON_Delete(report);
    expect_unfinished(&base, "", "its row is out");
    CHECK(starts_of(&base) == 1);
    CHECK(finish_as(&base, RUNTIME_FINISH_EVERYTHING, MISSING, &finished) == NULL && finished);
    CHECK(starts_of(&base) == 1);
    CHECK(registration_of(&base, QUILL) == NULL);
    cJSON_Delete(install_hosts(&base, NULL, NULL, full_environment(&base)));
    expect_registered_at(&base, QUILL, "1.0.0", "the next install tries again");
    finish_install_base(&base);
}

static void expect_left(const char *says, const char *said, const char *label) {
    install_base base;
    int finished = 1;
    start_stopped(&base, "left", 0, NULL);
    cJSON *refusal = finish_as(&base, RUNTIME_FINISH_EVERYTHING, says, &finished);
    CHECK(!finished);
    const char *message = text_at(refusal, "message");
    if (message == NULL || strstr(message, said) == NULL || text_at(refusal, "fix") == NULL) {
        fprintf(stderr, "%s: expected \"%s\" in \"%s\"\n", label, said, message == NULL ? "(none)" : message);
        check_failures++;
    }
    cJSON_Delete(refusal);
    expect_unfinished(&base, "applications nativeHosts", label);
    CHECK(finish_as(&base, RUNTIME_FINISH_EVERYTHING, NULL, &finished) == NULL && finished);
    expect_unfinished(&base, "", "the next command did it");
    finish_install_base(&base);
}

static void a_program_that_does_not_register_leaves_its_row_and_is_named_by_its_label(void) {
    expect_left("crash", "Quill could not be registered: its program ended with 9, saying: the ink ran out", "a crash");
    expect_left("nothing", "Quill could not be registered: its program wrote no answer", "no answer");
    expect_left("{\"home\": \"nowhere\"}", "Quill could not be registered: its program ended without having done it",
                "a claim that is not so");
    expect_left("{\"refused\": {\"message\": \"the desk is locked\", \"fix\": \"unlock it\"}}", "the desk is locked",
                "its own refusal");
}

static void a_version_that_is_not_in_use_is_told_to_start_again(void) {
    install_base base;
    start_stopped(&base, "older", 0, NULL);
    catalog_answer refused = register_itself(&base, QUILL, "0.9.0");
    CHECK(refused.status == SPISOR_REFUSED);
    check_text(text_at(refused.tree, "fix"), "start it again", "what to do");
    cJSON_Delete(refused.tree);
    CHECK(registration_of(&base, QUILL) == NULL);
    expect_unfinished(&base, "sources enable ownHost applications nativeHosts", "nothing done");
    finish_install_base(&base);
}

/** A finisher that was held while another install took its set's place did its work for the versions before. */
static void what_was_done_for_the_set_before_is_done_again_for_this_one(void) {
    install_base base;
    finish_steps held;
    start_stopped(&base, "overtaken", 0, NULL);
    read_unfinished(&held, A_COMMAND, &base);
    do_unfinished(&held);
    list_world(&base, "1.1.0");
    cJSON *report = install_hosts(&base, NULL, NULL, full_environment(&base));
    expect_json(value_at(report, "unavailable"), "[]", "the install in between");
    cJSON_Delete(report);
    expect_unfinished(&base, "", "the install in between is whole");
    write_finished(&held);
    expect_unfinished(&base, "ownHost nativeHosts", "done for another version");
    int finished = 0;
    CHECK(finish_as(&base, RUNTIME_FINISH_EVERYTHING, NULL, &finished) == NULL && finished);
    expect_registered_at(&base, "spisor-host", "1.1.0", "spisor-host");
    expect_registered_at(&base, QUILL, "1.1.0", "Quill");
    expect_unfinished(&base, "", "done again");
    finish_install_base(&base);
}

/** An entry that is refused is no finished registration, so its row stays for whoever starts next. */
static void a_refused_entry_leaves_the_row(void) {
    install_base base;
    start_stopped(&base, "entry-refused", 0, NULL);
    catalog_answer registered = register_itself(&base, QUILL, "1.0.0");
    CHECK(registered.status == SPISOR_OK);
    cJSON_Delete(registered.tree);
    expect_unfinished(&base, "sources enable ownHost applications nativeHosts", "registered without its entry");
    char *entries = runtime_joined(base.state, "entries");
    CHECK(runtime_remove_tree(entries) == SPISOR_OK);
    write_file(entries, "a file in the place of the folder");
    cJSON *entry = parsed("[{\"kind\": \"directory\"}]");
    char *root = runtime_joined(entries, QUILL);
    cJSON_AddStringToObject(entry->child, "path", root);
    changes_result settled = changes_settle_in_call(base.state, base.cache, QUILL, root, entry);
    CHECK(settled.status == SPISOR_REFUSED);
    cJSON_Delete(settled.tree);
    expect_unfinished(&base, "sources enable ownHost applications nativeHosts", "its entry was refused");
    spisor_memory_release(root);
    spisor_memory_release(entries);
    finish_install_base(&base);
}

int main(int count, char **arguments) {
    if (count > 1 && strcmp(arguments[1], "register") == 0) {
        return answer_as_program(count, arguments);
    }
    own_program = arguments[0];
    an_install_has_a_native_host_register_itself();
    two_who_finish_at_once_leave_both_results();
    a_name_given_up_before_the_stop_is_taken_without_asking_again();
    a_host_that_registers_itself_leaves_the_others_row_and_starts_nothing();
    a_layer_finishes_the_shared_steps_and_starts_no_program();
    a_missing_application_is_done_until_the_next_install();
    a_program_that_does_not_register_leaves_its_row_and_is_named_by_its_label();
    a_version_that_is_not_in_use_is_told_to_start_again();
    what_was_done_for_the_set_before_is_done_again_for_this_one();
    a_refused_entry_leaves_the_row();
    return check_summary("install_finish_test");
}
