#include "install_fixture.h"
#include "recorded_hints.h"

#include "active_set.h"
#include "changes_call.h"
#include "hosts.h"
#include "hosts_call.h"
#include "install_ecosystem.h"
#include "install_finish.h"
#include "install_references.h"
#include "install_report.h"
#include "install_runtime.h"
#include "install_settings.h"
#include "text_copy.h"
#include "unfinished.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

/**
 * @file
 * Who finishes an install that was stopped after its switch, and that two who do so at once leave both results. The
 * native hosts are loaders for invented editors, and their program hands `register` on to this test itself.
 */

#define QUILL "quill-loader"
#define NIB "nib-loader"
#define DOOR "quill-proxy"
#define NOTES "quill-notes"
#define CLOSING "close every Quill window"
#define STARTS "starts.log"
#define HOOK "hook.txt"
#define UNFOLDERED "{\"refused\": {\"message\": \"no folders were handed over\", \"fix\": \"hand them over\"}}"
#define OLDER_NODE "20.0.0"
#define NEWER_NODE "22.0.0"
#define SAYS "FIXTURE_SAYS"
#define FOLDERLESS "folderless"
#define FOLDERLESS_ENTRY "folderless entry"
#if defined(_WIN32)
#define EXECUTABLE_ENDING ".exe"
#define PROGRAM_ENDING ".cmd"
#else
#define EXECUTABLE_ENDING ""
#define PROGRAM_ENDING ""
#endif

static const char *own_program;

/** The file installed as Quill's program, which hands the call on to this test, or is this test. */
static const char *quills_program = REGISTER_PROBE_PATH;

static cJSON *full_environment(const install_base *base) {
    cJSON *environment = environment_of(base);
    cJSON_AddStringToObject(environment, "SPISOR_HOME", base->portable);
    cJSON_AddStringToObject(environment, "SPISOR_STATE", base->state);
    cJSON_AddStringToObject(environment, "SPISOR_CACHE", base->cache);
    cJSON_AddStringToObject(environment, "LOCALAPPDATA", base->user);
    cJSON_AddStringToObject(environment, "PROBE_PROGRAM", own_program);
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
    cJSON_AddItemToObject(request, "environment", environment_of(base));
    cJSON_AddStringToObject(request, "handedPortable", base->portable);
    cJSON_AddStringToObject(request, "handedCache", base->cache);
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

/** The entry of a native host: a folder of its own with one file that names the version it is of. */
static cJSON *own_entry(const char *root, const char *version) {
    char content[256];
    char *hook = runtime_joined(root, HOOK);
    cJSON *entry = cJSON_CreateArray();
    cJSON *folder = cJSON_CreateObject();
    cJSON *file = cJSON_CreateObject();
    snprintf(content, sizeof content, "entry of %s", version);
    cJSON_AddStringToObject(folder, "kind", "directory");
    cJSON_AddStringToObject(folder, "path", root);
    cJSON_AddStringToObject(file, "kind", "file");
    cJSON_AddStringToObject(file, "path", hook);
    cJSON_AddStringToObject(file, "content", content);
    cJSON_AddItemToArray(entry, folder);
    cJSON_AddItemToArray(entry, file);
    spisor_memory_release(hook);
    return entry;
}

static changes_result settle_own_entry(const install_base *base, const char *id, const char *version) {
    char root[2048];
    snprintf(root, sizeof root, "%s/entries/%s", base->state, id);
    CHECK(spisor_make_directories(base->state) == SPISOR_OK);
    char *entries = runtime_joined(base->state, "entries");
    CHECK(spisor_make_directories(entries) == SPISOR_OK);
    spisor_memory_release(entries);
    return changes_settle_in_call(base->state, base->cache, id, version, root, own_entry(root, version));
}

static spisor_status write_own_entry(const install_base *base, const char *id, const char *version) {
    changes_result settled = settle_own_entry(base, id, version);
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

/** What the flag name of the call holds, a copy freed; NULL when it was not handed over. */
static char *handed(int count, char **arguments, const char *name) {
    for (int index = 2; index + 1 < count; index += 2) {
        if (strcmp(arguments[index], name) == 0) {
            return spisor_copy_text(arguments[index + 1]);
        }
    }
    return NULL;
}

static void start_program_base(install_base *base, int count, char **arguments) {
    memset(base, 0, sizeof *base);
    base->portable = handed(count, arguments, "--portable");
    base->state = handed(count, arguments, "--state");
    base->cache = handed(count, arguments, "--cache");
    base->user = variable("HOME");
    base->path = variable("PATH");
    base->entries = variable("SPISOR_PATH_ENTRIES");
}

static void release_program_base(install_base *base) {
    spisor_memory_release(base->entries);
    spisor_memory_release(base->path);
    spisor_memory_release(base->user);
    spisor_memory_release(base->cache);
    spisor_memory_release(base->state);
    spisor_memory_release(base->portable);
}

static void note_start(const install_base *base) {
    char *log = runtime_joined(base->user, STARTS);
    CHECK(spisor_append_file(log, (const uint8_t *)"start\n", 6) == SPISOR_OK);
    spisor_memory_release(log);
}

/** Writes what refused the registration, freeing it, as the answer. */
static void write_refused(const char *result, cJSON *refusal) {
    cJSON *answer = cJSON_CreateObject();
    cJSON_AddItemToObject(answer, "refused", refusal);
    char *text = cJSON_PrintUnformatted(answer);
    write_answer(result, text);
    cJSON_free(text);
    cJSON_Delete(answer);
}

static cJSON *refusal_of(const changes_result *refused) {
    cJSON *refusal = cJSON_CreateObject();
    cJSON_AddStringToObject(refusal, "message", refused->detail);
    cJSON_AddStringToObject(refusal, "fix", refused->fix);
    return refusal;
}

/**
 * Registers the host this program lies in the bundle of with the folders of base and its entry with those of
 * entry_base, and writes the answer to result; its exit code.
 */
static int register_bundle(const install_base *base, const install_base *entry_base, const char *program,
                           const char *result) {
    char id[128] = "";
    char version[128] = "";
    const char *bundle = strstr(program, "bundles");
    CHECK(bundle != NULL && sscanf(bundle, "bundles%*[/\\]%127[^/\\]%*[/\\]%127[^/\\]", id, version) == 2);
    catalog_answer registered = register_itself(base, id, version);
    if (registered.status != SPISOR_OK) {
        write_refused(result, registered.tree);
        return 1;
    }
    changes_result settled = settle_own_entry(entry_base, id, version);
    cJSON_Delete(settled.tree);
    if (settled.status != SPISOR_OK) {
        cJSON_Delete(registered.tree);
        write_refused(result, refusal_of(&settled));
        return 1;
    }
    char *home = runtime_joined(base->user, id);
    cJSON_DeleteItemFromObjectCaseSensitive(registered.tree, "provenance");
    cJSON_AddStringToObject(registered.tree, "home", home);
    char *text = cJSON_PrintUnformatted(registered.tree);
    write_answer(result, text);
    cJSON_free(text);
    spisor_memory_release(home);
    cJSON_Delete(registered.tree);
    return 0;
}

static int answer_with(const install_base *base, const char *program, const char *result) {
    const char *says = getenv(SAYS);
    if (base->portable == NULL || base->state == NULL || base->cache == NULL) {
        write_answer(result, UNFOLDERED);
        return 1;
    }
    note_start(base);
    if (says == NULL) {
        return register_bundle(base, base, program, result);
    }
    if (strcmp(says, FOLDERLESS) == 0 || strcmp(says, FOLDERLESS_ENTRY) == 0) {
        install_base forgetful = *base;
        forgetful.portable = NULL;
        forgetful.cache = NULL;
        return register_bundle(strcmp(says, FOLDERLESS) == 0 ? &forgetful : base, &forgetful, program, result);
    }
    if (strcmp(says, "nothing") == 0) {
        return 0;
    }
    if (strcmp(says, "crash") == 0) {
        fputs("the ink ran out", stderr);
        return 9;
    }
    write_answer(result, says);
    return strstr(says, "refused") != NULL;
}

/**
 * The program of a native host: `<cache>/bundles/<id>/<version>/<platform>/<id> register --result <file> --portable
 * <folder> --state <folder> --cache <folder>`, handed on with its path as --program. It goes by those folders alone.
 */
static int answer_as_program(int count, char **arguments) {
    install_base base;
    char *result = handed(count, arguments, "--result");
    char *handed_on = handed(count, arguments, "--program");
    const char *program = handed_on != NULL ? handed_on : arguments[0];
    start_program_base(&base, count, arguments);
    int code = result == NULL ? 64 : answer_with(&base, program, result);
    release_program_base(&base);
    spisor_memory_release(handed_on);
    spisor_memory_release(result);
    return code;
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
    list_native_program(base, QUILL, version, "Quill", quills_program,
                        "\"commands\": [\"quill\"], \"frontDoor\": \"" DOOR "\", \"requires\": [\"" NOTES "\"], "
                        "\"libraries\": [\"runtime\"], \"closing\": \"" CLOSING "\", \"servesInside\": true");
    list_native_program(base, NIB, version, "Nib", REGISTER_PROBE_PATH, "\"commands\": [\"nib\"]");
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
                                                 NULL,    NULL,   names,       chosen,  0};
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

static void remove_from(const char *folder, const char *rest) {
    char *path = runtime_joined(folder, rest);
    CHECK(runtime_remove_tree(path) == SPISOR_OK);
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
 * Has the install of Quill, and of Nib too with both, stand as if it had been stopped right after its switch: the set
 * keeps every part of it, and neither spisor-host nor a native host is registered or has an entry.
 */
static void stop_after_the_switch(const install_base *base, int both, const char *approved) {
    remove_from(base->user, STARTS);
    remove_from(base->state, "hosts/spisor-host.json");
    remove_from(base->state, "hosts/" QUILL ".json");
    remove_from(base->state, "hosts/" NIB ".json");
    remove_from(base->state, "entries");
    cJSON *set = recorded_set(base->cache);
    cJSON_DeleteItemFromObjectCaseSensitive(set, "unfinished");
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
}

static void start_stopped(install_base *base, const char *label, int both, const char *approved) {
    start_world(base, label);
    cJSON *report = install_hosts(base, both ? "[\"" QUILL "\", \"" NIB "\"]" : "[\"" QUILL "\"]", NULL,
                                  full_environment(base));
    expect_json(value_at(report, "unavailable"), "[]", "the install that is stopped");
    cJSON_Delete(report);
    stop_after_the_switch(base, both, approved);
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

/** do_unfinished for one whose versions an update replaced meanwhile, which may be refused. */
static void do_overtaken(finish_steps *steps) {
    CHECK(runtime_finish_steps(&steps->run, value_at(steps->run.draft, "unfinished"),
                               steps->who == A_COMMAND ? RUNTIME_FINISH_EVERYTHING : RUNTIME_FINISH_SHARED_STEPS,
                               &steps->finished));
}

static void write_finished(finish_steps *steps) {
    cJSON *refusal = NULL;
    if (steps->who == THE_HOST_ITSELF) {
        CHECK(write_own_entry(steps->base, QUILL, "1.0.0") == SPISOR_OK);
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

static void two_finish_at_once(const install_base *base, finisher first, finisher second, int is_done) {
    char label[128];
    finish_steps held;
    snprintf(label, sizeof label, "%s held %s, meanwhile %s", FINISHER_NAMES[first],
             is_done ? "before it writes" : "after it read", FINISHER_NAMES[second]);
    stop_after_the_switch(base, 0, NULL);
    read_unfinished(&held, first, base);
    if (is_done) {
        do_unfinished(&held);
    }
    finish_whole(second, base);
    if (!is_done) {
        do_unfinished(&held);
    }
    write_finished(&held);
    expect_both_results(base, first, second, label);
}

static void two_who_finish_at_once_leave_both_results(void) {
    install_base base;
    start_stopped(&base, "pairs", 0, NULL);
    for (int first = 0; first < FINISHERS; first++) {
        for (int second = 0; second < FINISHERS; second++) {
            two_finish_at_once(&base, (finisher)first, (finisher)second, 0);
            two_finish_at_once(&base, (finisher)first, (finisher)second, 1);
        }
    }
    finish_install_base(&base);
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
    CHECK(nib.status == SPISOR_OK && write_own_entry(&base, NIB, "1.0.0") == SPISOR_OK);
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
    *finished = runtime_finish_install(places, environment, scope, NULL, &refusal);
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
    expect_json(value_at(row, "entry"),
                "{\"written\": false, \"message\": \"no Quill was found\", \"fix\": \"install it\"}", "its own words");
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

/** An install of the next version of everything, whole. */
static void update_meanwhile(install_base *base) {
    list_world(base, "1.1.0");
    cJSON *report = install_hosts(base, NULL, NULL, full_environment(base));
    expect_json(value_at(report, "unavailable"), "[]", "the update meanwhile");
    cJSON_Delete(report);
    expect_unfinished(base, "", "the update meanwhile is whole");
}

static void expect_entry(const install_base *base, const char *expected, const char *label) {
    char *text = text_in(base->state, "entries/" QUILL "/" HOOK);
    check_text(text, expected, label);
    spisor_memory_release(text);
}

/** A condition that is met as often as `left` says, as an update comes in before the write after. */
static int is_met_a_few_times(const void *context, cJSON **refusal) {
    int *left = *(int *const *)context;
    if (*left > 0) {
        (*left)--;
        return 1;
    }
    *refusal = runtime_refusal("an update came in", "start it again");
    return 0;
}

/** Asks for a registration at 1.1.0 with a command, an update coming in after `writes` of its writes. */
static cJSON *register_until(const install_base *base, int writes, cJSON **refusal) {
    int left = writes;
    int *counted = &left;
    runtime_lock_condition condition = {is_met_a_few_times, &counted};
    char *home = runtime_joined(base->user, QUILL);
    char *program = runtime_joined(base->user, "a-program");
    cJSON *environment = environment_of(base);
    cJSON *identity = parsed("{\"id\": \"" QUILL "\", \"version\": \"1.1.0\", \"requiresCommand\": false, "
                             "\"commands\": [{\"name\": \"quill-new\", \"arguments\": []}]}");
    cJSON_AddStringToObject(identity, "home", home);
    cJSON_AddStringToObject(cJSON_GetObjectItemCaseSensitive(identity, "commands")->child, "target", program);
    cJSON *registration = registration_of(base, QUILL);
    runtime_hosts_registration_request request = {
        .state = base->state,
        .identity = identity,
        .provenance = cJSON_GetObjectItemCaseSensitive(registration, "provenance"),
        .environment = environment,
        .condition = &condition};
    cJSON *registered = runtime_hosts_register(&request, refusal);
    cJSON_Delete(registration);
    cJSON_Delete(identity);
    cJSON_Delete(environment);
    spisor_memory_release(program);
    spisor_memory_release(home);
    return registered;
}

/** What was so when a registration began is asked again under the lock at each write, which then does not happen. */
static void an_update_between_two_writes_of_a_registration_stops_the_next(void) {
    install_base base;
    cJSON *refusal = NULL;
    start_world(&base, "between-writes");
    cJSON_Delete(install_hosts(&base, "[\"" QUILL "\"]", NULL, full_environment(&base)));
    char *before = text_in(base.state, "hosts/" QUILL ".json");
    CHECK(register_until(&base, 0, &refusal) == NULL);
    check_text(text_at(refusal, "fix"), "start it again", "before the registration");
    cJSON_Delete(refusal);
    char *after = text_in(base.state, "hosts/" QUILL ".json");
    check_text(after, before, "the registration as it was");
    cJSON *registered = register_until(&base, 1, &refusal);
    check_text(text_at(cJSON_GetArrayItem(value_at(registered, "refusedCommands"), 0), "fix"), "start it again",
               "before its command");
    expect_json(value_at(registered, "commands"), "[]", "no command");
    cJSON_Delete(registered);
    int none = 0;
    int *counted = &none;
    runtime_lock_condition never = {is_met_a_few_times, &counted};
    char *references = text_in(base.state, "bundles/" QUILL ".json");
    cJSON *versions = parsed("{\"" QUILL "\": \"0.9.0\"}");
    CHECK(!runtime_install_reference_versions(base.state, QUILL, versions, &never, &refusal) && refusal != NULL);
    char *references_after = text_in(base.state, "bundles/" QUILL ".json");
    check_text(references_after, references, "the references as they were");
    spisor_memory_release(references_after);
    cJSON_Delete(versions);
    spisor_memory_release(references);
    cJSON_Delete(refusal);
    spisor_memory_release(after);
    spisor_memory_release(before);
    finish_install_base(&base);
}

/** Expects Quill as the update left it, and nothing left to be done. */
static void expect_the_update(const install_base *base, const char *label) {
    expect_registered_at(base, QUILL, "1.1.0", label);
    expect_registered_at(base, "spisor-host", "1.1.0", label);
    expect_entry(base, "entry of 1.1.0", label);
    expect_unfinished(base, "", label);
    cJSON *references = json_in(base->state, "bundles/" QUILL ".json");
    expect_json(value_at(references, "run"),
                "{\"" QUILL "\": \"1.1.0\", \"" DOOR "\": \"1.1.0\", \"" NOTES "\": \"1.1.0\"}", label);
    cJSON_Delete(references);
}

static void a_program_an_update_overtook_leaves_the_newer_version_alone(void) {
    install_base base;
    start_stopped(&base, "overtaken-program", 0, NULL);
    catalog_answer registered = register_itself(&base, QUILL, "1.0.0");
    CHECK(registered.status == SPISOR_OK);
    cJSON_Delete(registered.tree);
    update_meanwhile(&base);
    changes_result settled = settle_own_entry(&base, QUILL, "1.0.0");
    CHECK(settled.status == SPISOR_REFUSED);
    check_text(settled.fix, "start it again", "its entry");
    cJSON_Delete(settled.tree);
    expect_the_update(&base, "overtaken before its entry");
    finish_install_base(&base);
}

/** The folders handed over are the only ones: without one, or with another install's, nothing is registered. */
static void folders_that_are_missing_or_do_not_fit_are_refused(void) {
    install_base base;
    start_stopped(&base, "unfit-folders", 0, NULL);
    char *whole = base.cache;
    base.cache = runtime_joined(base.root, "another-cache");
    catalog_answer refused = register_itself(&base, QUILL, "1.0.0");
    CHECK(refused.status == SPISOR_REFUSED && strstr(text_at(refused.tree, "message"), "holds " QUILL) != NULL);
    cJSON_Delete(refused.tree);
    changes_result settled = settle_own_entry(&base, QUILL, "1.0.0");
    CHECK(settled.status == SPISOR_REFUSED);
    cJSON_Delete(settled.tree);
    spisor_memory_release(base.cache);
    base.cache = whole;
    char *portable = base.portable;
    base.portable = NULL;
    refused = register_itself(&base, QUILL, "1.0.0");
    CHECK(refused.status == SPISOR_MALFORMED && strstr(text_at(refused.tree, "message"), "portable") != NULL);
    cJSON_Delete(refused.tree);
    base.portable = portable;
    CHECK(registration_of(&base, QUILL) == NULL);
    finish_install_base(&base);
}

/** A native host's own program that forgets the folders, at its registration or only at its entry, is told so. */
static void a_program_that_leaves_the_folders_out_is_refused(const char *says) {
    install_base base;
    quills_program = own_program;
    start_world(&base, "folderless");
    cJSON *report = install_hosts(&base, "[\"" QUILL "\"]", NULL, environment_saying(&base, says));
    const char *message = text_at(cJSON_GetArrayItem(value_at(report, "unavailable"), 0), "message");
    CHECK(message != NULL && strstr(message, "folders") != NULL);
    cJSON_Delete(report);
    cJSON *registration = registration_of(&base, QUILL);
    CHECK((registration != NULL) == (strcmp(says, FOLDERLESS_ENTRY) == 0));
    cJSON_Delete(registration);
    char *entry = runtime_joined(base.state, "entries/" QUILL);
    CHECK(spisor_probe_file(entry) == SPISOR_FILE_MISSING);
    spisor_memory_release(entry);
    expect_unfinished(&base, "applications nativeHosts", says);
    finish_install_base(&base);
    quills_program = REGISTER_PROBE_PATH;
}

/** An item added while a finisher was held keeps it from no shared part, and is among what spisor-host references. */
static void a_plugin_added_meanwhile_leaves_no_shared_part_undone(void) {
    install_base base;
    finish_steps held;
    start_stopped(&base, "added", 0, NULL);
    read_unfinished(&held, A_LAYER, &base);
    cJSON *set = recorded_set(base.cache);
    cJSON *items = cJSON_GetObjectItemCaseSensitive(set, "items");
    cJSON_AddItemToObject(items, "added-plugin", parsed("{\"version\": \"3.0.0\", \"content\": \"any\"}"));
    write_recorded_set(base.cache, set);
    cJSON_Delete(set);
    do_unfinished(&held);
    write_finished(&held);
    expect_unfinished(&base, "applications nativeHosts", "a plugin was added meanwhile");
    cJSON *references = json_in(base.state, "bundles/spisor-host.json");
    check_text(text_at(value_at(references, "run"), "added-plugin"), "3.0.0", "the plugin that was added");
    cJSON_Delete(references);
    finish_install_base(&base);
}

/** A Node as an install acquired it into the cache, its files standing in its version's folder. */
static cJSON *acquired_node(const install_base *base, const char *version) {
    char rest[256];
    snprintf(rest, sizeof rest, "runtimes/node/%s", version);
    write_in(base->cache, rest, "");
    char *folder = runtime_joined(base->cache, rest);
    CHECK(remove(folder) == 0);
    write_in(folder, "program", version);
    char *executable = runtime_joined(folder, "program");
    cJSON *found = cJSON_CreateObject();
    cJSON_AddStringToObject(found, "name", "node");
    cJSON_AddStringToObject(found, "version", version);
    cJSON_AddStringToObject(found, "executable", executable);
    cJSON_AddTrueToObject(found, "fetched");
    cJSON_AddStringToObject(found, "source", "acquired");
    spisor_memory_release(executable);
    spisor_memory_release(folder);
    return found;
}

/** The order the settings of spisor-host look the catalogs up in, as text. */
static char *sources_in_order(const install_base *base) {
    char *home = runtime_joined(base->state, "home/spisor-host");
    runtime_install_settings settings = {home, base->portable, base->state};
    cJSON *refusal = NULL;
    cJSON *values = runtime_install_settings_values(&settings, 1, 1, &refusal);
    char *text = cJSON_PrintUnformatted(value_at(values, "catalog/sources"));
    CHECK(refusal == NULL && text != NULL);
    cJSON_Delete(values);
    spisor_memory_release(home);
    return text;
}

static void record_newer_source(const install_base *base) {
    char *home = runtime_joined(base->state, "home/spisor-host");
    runtime_install_settings settings = {home, base->portable, base->state};
    cJSON *sources = parsed("[{\"kind\": \"local\", \"path\": \"/the/newer/catalog/index.json\"}]");
    cJSON *refusal = NULL;
    CHECK(runtime_install_record_sources(&settings, sources, &refusal));
    cJSON_Delete(refusal);
    cJSON_Delete(sources);
    spisor_memory_release(home);
}

/** An update that also brought a newer Node and put another catalog first. */
static void update_node_and_sources_meanwhile(install_base *base) {
    update_meanwhile(base);
    cJSON *newer = acquired_node(base, NEWER_NODE);
    cJSON *refusal = NULL;
    CHECK(runtime_use_javascript(base->cache, newer, &refusal));
    record_newer_source(base);
    cJSON_Delete(newer);
}

static void expect_newer_node(const install_base *base) {
    cJSON *record = json_in(base->cache, "runtimes/javascript.json");
    check_text(text_at(record, "version"), NEWER_NODE, "the Node every host runs with");
    cJSON_Delete(record);
    char *program = text_in(base->cache, "runtimes/node/" NEWER_NODE "/program");
    check_text(program, NEWER_NODE, "the files of that Node");
    spisor_memory_release(program);
}

static void add_older_node(const install_base *base) {
    cJSON *set = recorded_set(base->cache);
    cJSON *unfinished = cJSON_GetObjectItemCaseSensitive(set, "unfinished");
    cJSON_AddItemToObject(unfinished, "javascript", acquired_node(base, OLDER_NODE));
    write_recorded_set(base->cache, set);
    cJSON_Delete(set);
}

static void a_finisher_an_update_overtook_brings_back_neither_node_nor_catalog_order(finisher who, int is_done) {
    install_base base;
    finish_steps held;
    start_stopped(&base, "overtaken-shared", 0, NULL);
    add_older_node(&base);
    read_unfinished(&held, who, &base);
    if (is_done) {
        do_unfinished(&held);
    }
    update_node_and_sources_meanwhile(&base);
    char *before = sources_in_order(&base);
    if (!is_done) {
        do_overtaken(&held);
    }
    write_finished(&held);
    char *after = sources_in_order(&base);
    check_text(after, before, "the order of the catalogs");
    expect_newer_node(&base);
    expect_the_update(&base, FINISHER_NAMES[who]);
    cJSON_free(after);
    cJSON_free(before);
    finish_install_base(&base);
}

/** The folders of an environment that would lead a program which goes by it to another installation. */
static cJSON *misleading_environment(const install_base *base, int is_named) {
    static const char *const NAMES[] = {"SPISOR_HOME", "SPISOR_STATE", "SPISOR_CACHE"};
    cJSON *environment = full_environment(base);
    char *elsewhere = runtime_joined(base->root, "elsewhere");
    for (size_t index = 0; index < sizeof NAMES / sizeof NAMES[0]; index++) {
        char *folder = runtime_joined(elsewhere, NAMES[index]);
        cJSON_DeleteItemFromObjectCaseSensitive(environment, NAMES[index]);
        if (is_named) {
            cJSON_AddStringToObject(environment, NAMES[index], folder);
        }
        spisor_memory_release(folder);
    }
    cJSON_DeleteItemFromObjectCaseSensitive(environment, "LOCALAPPDATA");
    cJSON_AddStringToObject(environment, "LOCALAPPDATA", elsewhere);
    cJSON_DeleteItemFromObjectCaseSensitive(environment, "XDG_DATA_HOME");
    cJSON_AddStringToObject(environment, "XDG_DATA_HOME", elsewhere);
    spisor_memory_release(elsewhere);
    return environment;
}

static void a_program_works_in_the_folders_of_the_install_whatever_the_environment_names(int is_named) {
    install_base base;
    start_world(&base, "handed-folders");
    cJSON *report = install_hosts(&base, "[\"" QUILL "\"]", NULL, misleading_environment(&base, is_named));
    expect_json(value_at(report, "unavailable"), "[]", "with folders of its own");
    cJSON_Delete(report);
    cJSON *registration = registration_of(&base, QUILL);
    check_text(text_at(registration, "label"), "Quill", "registered where the install works");
    cJSON_Delete(registration);
    expect_entry(&base, "entry of 1.0.0", "its entry there too");
    char *elsewhere = runtime_joined(base.root, "elsewhere");
    CHECK(spisor_probe_file(elsewhere) == SPISOR_FILE_MISSING);
    spisor_memory_release(elsewhere);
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
    changes_result settled = changes_settle_in_call(base.state, base.cache, QUILL, "1.0.0", root, entry);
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
    own_program = INSTALL_FINISH_TEST_PATH;
    an_install_has_a_native_host_register_itself();
    two_who_finish_at_once_leave_both_results();
    a_name_given_up_before_the_stop_is_taken_without_asking_again();
    a_host_that_registers_itself_leaves_the_others_row_and_starts_nothing();
    a_layer_finishes_the_shared_steps_and_starts_no_program();
    a_missing_application_is_done_until_the_next_install();
    a_program_that_does_not_register_leaves_its_row_and_is_named_by_its_label();
    a_version_that_is_not_in_use_is_told_to_start_again();
    a_program_an_update_overtook_leaves_the_newer_version_alone();
    an_update_between_two_writes_of_a_registration_stops_the_next();
    folders_that_are_missing_or_do_not_fit_are_refused();
    a_program_that_leaves_the_folders_out_is_refused(FOLDERLESS);
    a_program_that_leaves_the_folders_out_is_refused(FOLDERLESS_ENTRY);
    a_plugin_added_meanwhile_leaves_no_shared_part_undone();
    for (int is_done = 0; is_done < 2; is_done++) {
        a_finisher_an_update_overtook_brings_back_neither_node_nor_catalog_order(A_COMMAND, is_done);
        a_finisher_an_update_overtook_brings_back_neither_node_nor_catalog_order(A_LAYER, is_done);
    }
    a_program_works_in_the_folders_of_the_install_whatever_the_environment_names(0);
    a_program_works_in_the_folders_of_the_install_whatever_the_environment_names(1);
    a_refused_entry_leaves_the_row();
    return check_summary("install_finish_test");
}
