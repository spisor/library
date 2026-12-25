#ifndef HOST_TEST_HOST_FIXTURE_H
#define HOST_TEST_HOST_FIXTURE_H

#include "spisor/allocation.h"
#include "install_fixture.h"

#include "active_set.h"
#include "cache.h"
#include "child_process.h"
#include "file_times.h"
#include "known_process.h"
#include "places.h"
#include "process_alive.h"
#include "recorded_hints.h"
#include "registry.h"
#include "registry_call.h"
#include "pause.h"

#if defined(_WIN32)
#include "command_line_windows.h"
#include "wide_path.h"
#define EXECUTABLE_ENDING ".exe"
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "ended_by_signal.h"
#include "spawned_program.h"
#define EXECUTABLE_ENDING ""
#endif

#define LOADER_ID "fixture-loader"
#define APPLICATION_ID "fixture-app"
#define BACKGROUND_ID "background-fixture"
#define SESSION_PLUGIN "viewer"
#define INTERVAL_MILLISECONDS 300
#define INTERVAL_TEXT "300"
/** What a background host may take beyond its holder checks to see it is unheld and exit. */
#define STOP_ALLOWANCE 4000
#define START_TIMEOUT 30000

/** One run of an executable this test started: its process, where its streams went and what it answered. */
typedef struct program {
    child_process child;
    char out_path[1200];
    char err_path[1200];
    /** The file its standard input reads, the null device when empty. */
    char in_path[1200];
    /** The state folder of its world, NULL for one of none. */
    const char *state;
    double started;
    int exit_code;
    char *out;
    char *err;
} program;

static inline char *copy_text(const char *text) {
    char *copy = spisor_memory_allocate(strlen(text) + 1);
    strcpy(copy, text);
    return copy;
}

#if defined(_WIN32)

static inline wchar_t *wide_of(const char *text) {
    int units = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    wchar_t *wide = spisor_memory_allocate((size_t)units * sizeof *wide);
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, units);
    return wide;
}

static inline wchar_t *program_line(const char *executable, const cJSON *arguments) {
    size_t capacity = strlen(executable) * 2 + 8;
    for (const cJSON *argument = arguments->child; argument != NULL; argument = argument->next) {
        capacity += 2 * strlen(argument->valuestring) + 4;
    }
    wchar_t *line = spisor_memory_allocate(capacity * sizeof *line);
    wchar_t *program_name = wide_of(executable);
    size_t used = 0;
    line[used++] = L'"';
    wcscpy(line + used, program_name);
    used += wcslen(program_name);
    line[used++] = L'"';
    for (const cJSON *argument = arguments->child; argument != NULL; argument = argument->next) {
        wchar_t *wide = wide_of(argument->valuestring);
        used = spisor_append_quoted_argument(line, used, wide);
        spisor_memory_release(wide);
    }
    line[used] = 0;
    spisor_memory_release(program_name);
    return line;
}

static inline wchar_t *program_environment(const cJSON *environment) {
    size_t capacity = 2;
    for (const cJSON *entry = environment->child; entry != NULL; entry = entry->next) {
        capacity += 2 * (strlen(entry->string) + strlen(entry->valuestring)) + 4;
    }
    wchar_t *block = spisor_memory_allocate(capacity * sizeof *block);
    size_t used = 0;
    for (const cJSON *entry = environment->child; entry != NULL; entry = entry->next) {
        char *line = spisor_memory_allocate(strlen(entry->string) + strlen(entry->valuestring) + 2);
        sprintf(line, "%s=%s", entry->string, entry->valuestring);
        wchar_t *wide = wide_of(line);
        wcscpy(block + used, wide);
        used += wcslen(wide) + 1;
        spisor_memory_release(wide);
        spisor_memory_release(line);
    }
    block[used++] = 0;
    block[used] = 0;
    return block;
}

static inline HANDLE inherited_input(const char *path) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    wchar_t *wide = wide_of(path[0] == 0 ? "NUL" : path);
    HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_EXISTING, 0, NULL);
    spisor_memory_release(wide);
    return file;
}

static inline HANDLE inherited_output(const char *path) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    wchar_t *wide = wide_of(path);
    HANDLE file = CreateFileW(wide, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherited,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return file;
}

/**
 * Starts executable with arguments under environment, its streams in files; with no terminal when
 * detached, which a hidden console would otherwise give it.
 */
static inline void program_start(program *run, const char *executable, const cJSON *arguments, const cJSON *environment,
                                 const char *directory, int detached) {
    HANDLE input = inherited_input(run->in_path);
    HANDLE output = inherited_output(run->out_path);
    HANDLE error = inherited_output(run->err_path);
    STARTUPINFOW startup;
    memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input;
    startup.hStdOutput = output;
    startup.hStdError = error;
    PROCESS_INFORMATION information;
    wchar_t *line = program_line(executable, arguments);
    wchar_t *block = program_environment(environment);
    wchar_t *folder = wide_of(directory);
    DWORD flags = CREATE_UNICODE_ENVIRONMENT | (detached ? DETACHED_PROCESS : CREATE_NO_WINDOW);
    run->child.pid = 0;
    run->child.handle = NULL;
    if (CreateProcessW(NULL, line, NULL, NULL, TRUE, flags, block, folder, &startup, &information)) {
        CloseHandle(information.hThread);
        run->child.pid = (long)information.dwProcessId;
        run->child.handle = information.hProcess;
    } else {
        fprintf(stderr, "could not start %s: %lu\n", executable, (unsigned long)GetLastError());
    }
    spisor_memory_release(folder);
    spisor_memory_release(block);
    spisor_memory_release(line);
    CloseHandle(input);
    CloseHandle(output);
    CloseHandle(error);
}

static inline int program_wait(program *run, unsigned milliseconds) {
    if (run->child.handle == NULL || WaitForSingleObject(run->child.handle, milliseconds) != WAIT_OBJECT_0) {
        return 0;
    }
    DWORD code = 0;
    GetExitCodeProcess(run->child.handle, &code);
    run->exit_code = (int)code;
    return 1;
}

#else

static inline void program_start(program *run, const char *executable, const cJSON *arguments, const cJSON *environment,
                                 const char *directory, int detached) {
    (void)detached;
    size_t count = (size_t)cJSON_GetArraySize(arguments);
    char **values = spisor_memory_allocate_zeroed(count + 2, sizeof *values);
    values[0] = (char *)executable;
    size_t index = 1;
    for (const cJSON *argument = arguments->child; argument != NULL; argument = argument->next) {
        values[index++] = argument->valuestring;
    }
    size_t variables_count = (size_t)cJSON_GetArraySize(environment);
    char **variables = spisor_memory_allocate_zeroed(variables_count + 1, sizeof *variables);
    index = 0;
    for (const cJSON *entry = environment->child; entry != NULL; entry = entry->next) {
        variables[index] = spisor_memory_allocate(strlen(entry->string) + strlen(entry->valuestring) + 2);
        sprintf(variables[index++], "%s=%s", entry->string, entry->valuestring);
    }
    const spawned_program spawned = {values, variables, directory, run->in_path[0] == 0 ? "/dev/null" : run->in_path,
                                     run->out_path, run->err_path};
    run->child.pid = spawn_program(&spawned);
    run->started = runtime_now_milliseconds();
    if (run->child.pid == 0) {
        fprintf(stderr, "could not start %s: %s\n", executable, strerror(errno));
    }
    for (index = 0; index < variables_count; index++) {
        spisor_memory_release(variables[index]);
    }
    spisor_memory_release(variables);
    spisor_memory_release(values);
}

static inline int program_wait(program *run, unsigned milliseconds) {
    double started = runtime_now_milliseconds();
    for (;;) {
        int status = 0;
        pid_t waited = run->child.pid <= 0 ? -1 : waitpid((pid_t)run->child.pid, &status, WNOHANG);
        if (waited == (pid_t)run->child.pid) {
            tell_ended_by_signal(&(ended_program){run->child.pid, run->started, run->state, status});
            run->exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
            run->child.pid = 0;
            return 1;
        }
        if (waited < 0 || runtime_now_milliseconds() - started > milliseconds) {
            return 0;
        }
        runtime_pause_milliseconds(10);
    }
}

#endif

static inline char *read_text_file(const char *path) {
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    char *text = spisor_memory_allocate(length + 1);
    if (bytes != NULL) {
        memcpy(text, bytes, length);
    }
    text[bytes == NULL ? 0 : length] = 0;
    spisor_memory_release(bytes);
    return text;
}

/** Waits for run to exit, killing it after milliseconds, and reads what it wrote; its exit code, -1 when killed. */
static inline int program_finish(program *run, unsigned milliseconds) {
    if (!program_wait(run, milliseconds)) {
        if (run->child.pid != 0) {
            fprintf(stderr, "a program did not exit within %u ms and was killed\n", milliseconds);
        }
        kill_child(&run->child);
        run->exit_code = -1;
    }
    release_child(&run->child);
    run->out = read_text_file(run->out_path);
    run->err = read_text_file(run->err_path);
    return run->exit_code;
}

static inline void program_free(program *run) {
    spisor_memory_release(run->out);
    spisor_memory_release(run->err);
    run->out = NULL;
    run->err = NULL;
}

static inline void prepare_program(program *run, const char *streams, const char *label) {
    memset(run, 0, sizeof *run);
    snprintf(run->out_path, sizeof run->out_path, "%s/%s.out", streams, label);
    snprintf(run->err_path, sizeof run->err_path, "%s/%s.err", streams, label);
}

/** A list of the strings given, ended by NULL, as one JSON array. */
static inline cJSON *strings_of(const char *const *values) {
    cJSON *list = cJSON_CreateArray();
    for (; values != NULL && *values != NULL; values++) {
        cJSON_AddItemToArray(list, cJSON_CreateString(*values));
    }
    return list;
}

/** Writes a copy of the file at source to path, keeping it runnable. */
static inline void copy_file(const char *source, const char *path) {
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(source, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    CHECK(bytes != NULL);
    char *parent = runtime_joined(path, "..");
    CHECK(spisor_make_directories(parent) == SPISOR_OK);
    CHECK(spisor_replace_file(path, bytes, length) == SPISOR_OK);
#if !defined(_WIN32)
    CHECK(chmod(path, 0755) == 0);
#endif
    spisor_memory_release(parent);
    spisor_memory_release(bytes);
}

/** A FileRef to catalog/files/<id>/<version>/<name> holding a copy of the file at source. */
static inline cJSON *served_copy(install_base *base, const char *id, const char *version, const char *name, const char *source) {
    char rest[512];
    snprintf(rest, sizeof rest, "files/%s/%s/%s", id, version, name);
    char *path = runtime_joined(base->catalog, rest);
    copy_file(source, path);
    char *url = NULL;
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, path, &url);
    char sha256[DOWNLOAD_SHA256_HEX_SIZE];
    uint64_t size = 0;
    CHECK(runtime_sha256_file_sized(path, sha256, &size) == SPISOR_OK);
    cJSON *reference = cJSON_CreateObject();
    cJSON_AddStringToObject(reference, "url", url);
    cJSON_AddStringToObject(reference, "sha256", sha256);
    cJSON_AddNumberToObject(reference, "size", (double)size);
    spisor_memory_release(url);
    spisor_memory_release(path);
    return reference;
}

/** One test's world: its places, a bin folder for the fake application, the signals it reports through. */
typedef struct host_world {
    install_base base;
    char *bin;
    char *signals;
    char *streams;
    char *starts;
    char *portable_secrets;
    char *activations;
    int runs;
    const char *layer_delay;
    const char *fixture_ready;
    const char *launch_note;
    const char *ready_timeout;
    /** What the waits between two tries of a layer, and between its turns with the hurried runtime, are divided by. */
    const char *hurry;
    const char *refusing_language;
    const char *front_door_language;
    const char *slow_plugin;
    int tags_layer;
    const char *application_exit_code;
    const char *interface_exit_code;
    /** Ends an install right before it replaces the set in use, as if it were killed there. */
    int stops_before_switch;
    int terminal_attached;
    /** What the environment calls the terminal, NULL for nothing. */
    const char *terminal;
} host_world;

static inline void start_world_at(host_world *world, const char *suite, const char *label) {
    start_install_base(&world->base, suite, label);
    world->bin = runtime_joined(world->base.root, "bin");
    world->signals = runtime_joined(world->base.root, "signals");
    world->streams = runtime_joined(world->base.root, "streams");
    world->starts = runtime_joined(world->base.root, "starts.txt");
    world->portable_secrets = runtime_joined(world->base.root, "secrets.json");
    world->activations = runtime_joined(world->base.root, "activations.txt");
    world->runs = 0;
    world->layer_delay = NULL;
    world->fixture_ready = NULL;
    world->launch_note = NULL;
    world->ready_timeout = NULL;
    world->hurry = NULL;
    world->refusing_language = NULL;
    world->front_door_language = NULL;
    world->slow_plugin = NULL;
    world->tags_layer = 0;
    world->application_exit_code = NULL;
    world->interface_exit_code = NULL;
    world->stops_before_switch = 0;
    world->terminal_attached = 0;
    world->terminal = NULL;
    CHECK(spisor_make_directories(world->bin) == SPISOR_OK && spisor_make_directories(world->signals) == SPISOR_OK &&
          spisor_make_directories(world->streams) == SPISOR_OK);
}

static inline void finish_world(host_world *world) {
    spisor_memory_release(world->bin);
    spisor_memory_release(world->signals);
    spisor_memory_release(world->streams);
    spisor_memory_release(world->starts);
    spisor_memory_release(world->portable_secrets);
    spisor_memory_release(world->activations);
    for (int attempt = 0; attempt < 50 && runtime_remove_tree(world->base.root) != SPISOR_OK; attempt++) {
        runtime_pause_milliseconds(200);
    }
    finish_install_base(&world->base);
}

/** The fake application as fixture-app on the world's bin folder. */
static inline void install_fake_application(const host_world *world) {
    char *path = runtime_joined(world->bin, APPLICATION_ID EXECUTABLE_ENDING);
    copy_file(FAKE_APPLICATION_PATH, path);
    spisor_memory_release(path);
}

static inline void copy_system_variable(cJSON *environment, const char *name) {
    const char *value = getenv(name);
    if (value != NULL) {
        cJSON_AddStringToObject(environment, name, value);
    }
}

/** The environment every program of the world runs under, PATH being path. */
static inline cJSON *world_environment_with_path(const host_world *world, const char *path) {
    cJSON *environment = environment_with_path(&world->base, path);
    cJSON_AddStringToObject(environment, "SPISOR_HOME", world->base.portable);
    cJSON_AddStringToObject(environment, "SPISOR_STATE", world->base.state);
    cJSON_AddStringToObject(environment, "SPISOR_CACHE", world->base.cache);
    cJSON_AddStringToObject(environment, "SPISOR_SECRETS", world->portable_secrets);
    cJSON_AddStringToObject(environment, "LOCALAPPDATA", world->base.root);
    cJSON_AddStringToObject(environment, "FAKE_APPLICATION_SIGNALS", world->signals);
    cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_INTERVAL", INTERVAL_TEXT);
    cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_STARTS", world->starts);
    cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_ACTIVATIONS", world->activations);
    if (world->layer_delay != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_START_DELAY", world->layer_delay);
    }
    if (world->launch_note != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_LAUNCH", world->launch_note);
    }
    if (world->fixture_ready != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_READY", world->fixture_ready);
    }
    if (world->ready_timeout != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_TEST_READY_TIMEOUT", world->ready_timeout);
    }
    if (world->hurry != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_TEST_HURRY", world->hurry);
    }
    if (world->refusing_language != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_REFUSING", world->refusing_language);
    }
    if (world->front_door_language != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_FRONT_DOOR", world->front_door_language);
    }
    if (world->slow_plugin != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_SLOW_PLUGIN", world->slow_plugin);
    }
    if (world->tags_layer) {
        cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_TAG_LAYER", "1");
    }
    if (world->application_exit_code != NULL) {
        cJSON_AddStringToObject(environment, "FAKE_APPLICATION_EXIT_CODE", world->application_exit_code);
    }
    if (world->interface_exit_code != NULL) {
        cJSON_AddStringToObject(environment, "FAKE_INTERFACE_EXIT_CODE", world->interface_exit_code);
    }
    if (world->stops_before_switch) {
        cJSON_AddStringToObject(environment, "SPISOR_TEST_STOP_BEFORE_SWITCH", "1");
    }
    if (world->terminal != NULL) {
        cJSON_AddStringToObject(environment, "TERM", world->terminal);
    }
    if (world->terminal_attached) {
        cJSON_AddStringToObject(environment, "CLI_TEST_TERMINAL_ATTACHED", "1");
    }
    copy_system_variable(environment, "SystemRoot");
    copy_system_variable(environment, "ComSpec");
    copy_system_variable(environment, "PATHEXT");
    copy_system_variable(environment, "TEMP");
    copy_system_variable(environment, "TMP");
    return environment;
}

static inline cJSON *world_environment(const host_world *world) {
    return world_environment_with_path(world, world->bin);
}

/** No install of this test reaches the places or the PATH of whoever runs it. */
static inline void expect_scratch_places(const host_world *world) {
    runtime_places_answer places = SPISOR_INIT(runtime_places_answer);
    cJSON *refusal = NULL;
    cJSON *environment = world_environment(world);
    CHECK(runtime_resolve_places_answer(environment, &places, &refusal));
    check_text(places.portable, world->base.portable, "the portable place");
    check_text(places.state, world->base.state, "the state place");
    check_text(places.cache, world->base.cache, "the cache place");
    check_text(places.path_entries, world->base.entries, "the PATH entries");
    const runtime_places_definition *definition = runtime_places_definition_of();
    definition->release_answer(definition->context, &places);
    cJSON_Delete(environment);
    cJSON_Delete(refusal);
}

/** Starts executable with the NULL-ended arguments under the world's environment and path, in directory. */
static inline void world_start_in(host_world *world, program *run, const char *executable, const char *const *arguments,
                                  const char *path, int detached, const char *directory) {
    char label[32];
    snprintf(label, sizeof label, "run-%d", ++world->runs);
    prepare_program(run, world->streams, label);
    run->state = world->base.state;
    cJSON *list = strings_of(arguments);
    cJSON *environment = world_environment_with_path(world, path == NULL ? world->bin : path);
    program_start(run, executable, list, environment, directory, detached);
    cJSON_Delete(environment);
    cJSON_Delete(list);
}

/** Starts executable with the NULL-ended arguments under the world's environment and path, in its root. */
static inline void world_start(host_world *world, program *run, const char *executable, const char *const *arguments,
                               const char *path, int detached) {
    world_start_in(world, run, executable, arguments, path, detached, world->base.root);
}

/** world_run with the file at input as the run's standard input. */
static inline int world_run_reading(host_world *world, program *run, const char *const *arguments, const char *input) {
    char label[32];
    snprintf(label, sizeof label, "run-%d", ++world->runs);
    prepare_program(run, world->streams, label);
    run->state = world->base.state;
    snprintf(run->in_path, sizeof run->in_path, "%s", input);
    cJSON *list = strings_of(arguments);
    cJSON *environment = world_environment_with_path(world, world->bin);
    program_start(run, SPISOR_HOST_PATH, list, environment, world->base.root, 1);
    cJSON_Delete(environment);
    cJSON_Delete(list);
    return program_finish(run, 120000);
}

/** Runs spisor-host's test build with the NULL-ended arguments to its end; its exit code. */
static inline int world_run(host_world *world, program *run, const char *const *arguments, const char *path) {
    world_start(world, run, SPISOR_HOST_PATH, arguments, path, 1);
    return program_finish(run, 120000);
}

static inline void expect_contains(const char *text, const char *part, const char *label) {
    if (text == NULL || strstr(text, part) == NULL) {
        fprintf(stderr, "%s: expected to find \"%s\" in \"%s\"\n", label, part, text == NULL ? "(none)" : text);
        check_failures++;
    }
}

/** Lists file key in the platform files of version of item, a copy of source. */
static inline void list_platform_copy(install_base *base, cJSON *item, const char *id, const char *version, const char *key,
                                      const char *source) {
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(item, "versions");
    cJSON *entry = cJSON_GetObjectItemCaseSensitive(versions, version);
    entry = entry != NULL ? entry : add_version(item, version);
    cJSON *platforms = cJSON_GetObjectItemCaseSensitive(entry, "platforms");
    platforms = platforms != NULL ? platforms : cJSON_AddObjectToObject(entry, "platforms");
    cJSON *platform = cJSON_GetObjectItemCaseSensitive(platforms, runtime_platform_key());
    platform = platform != NULL ? platform : cJSON_AddObjectToObject(platforms, runtime_platform_key());
    cJSON *files = cJSON_GetObjectItemCaseSensitive(platform, "files");
    files = files != NULL ? files : cJSON_AddObjectToObject(platform, "files");
    cJSON_AddItemToObject(files, key, served_copy(base, id, version, key, source));
}

/**
 * spisor-host at version as the one command would publish it: its executable, the program at starter as its spisor-boot
 * and the launcher shims copy.
 */
static inline void list_spisor_host_carrying(install_base *base, const char *version, const char *starter) {
    cJSON *item = catalog_item(base, "spisor-host", "host", "native", version);
    char key[256];
    snprintf(key, sizeof key, "%s/spisor-host" EXECUTABLE_ENDING, runtime_platform_key());
    list_platform_copy(base, item, "spisor-host", version, key, SPISOR_HOST_PATH);
    snprintf(key, sizeof key, "%s/spisor-boot" EXECUTABLE_ENDING, runtime_platform_key());
    list_platform_copy(base, item, "spisor-host", version, key, starter);
#if defined(_WIN32)
    snprintf(key, sizeof key, "%s/runtime-launcher.exe", runtime_platform_key());
    list_platform_copy(base, item, "spisor-host", version, key, RUNTIME_LAUNCHER_PATH);
#endif
}

static inline void list_native_spisor_host(install_base *base, const char *version) {
    list_spisor_host_carrying(base, version, SPISOR_BOOT_PATH);
}

/** A native background host whose layer is the fixture, its host.json naming it as the entry. */
static inline void list_native_background(install_base *base, const char *id, int with_entry) {
    cJSON *item = catalog_item(base, id, "host", "native", "1.0.0");
    cJSON *entry = add_version(item, "1.0.0");
    cJSON *files = cJSON_AddObjectToObject(entry, "files");
    const char *manifest = with_entry ? "{\"entry\": \"background-host" EXECUTABLE_ENDING "\"}" : "{}";
    cJSON_AddItemToObject(files, "host.json", served_reference(base, id, "1.0.0", "host.json", manifest));
    cJSON_AddItemToObject(files, "background-host" EXECUTABLE_ENDING,
                          served_copy(base, id, "1.0.0", "background-host" EXECUTABLE_ENDING, LAYER_FIXTURE_PATH));
}

#if defined(_WIN32)
#define RUNTIME_FIXTURE_BINARY "runtime.dll"
#elif defined(__APPLE__)
#define RUNTIME_FIXTURE_BINARY "runtime.dylib"
#else
#define RUNTIME_FIXTURE_BINARY "runtime.so"
#endif

/** The runtime library with its declaration and a binary, so a layer's hint names the binary its start passes on. */
static inline void list_runtime_library(install_base *base) {
    cJSON *item = catalog_item(base, "runtime", "library", NULL, "0.1.0");
    cJSON *entry = add_version(item, "0.1.0");
    cJSON *platform = cJSON_AddObjectToObject(cJSON_AddObjectToObject(entry, "platforms"), runtime_platform_key());
    cJSON *files = cJSON_AddObjectToObject(platform, "files");
    cJSON_AddItemToObject(files, "library.json", served_reference(base, "runtime", "0.1.0", "library.json", "{}"));
    cJSON_AddItemToObject(files, RUNTIME_FIXTURE_BINARY,
                          served_reference(base, "runtime", "0.1.0", RUNTIME_FIXTURE_BINARY, "runtime"));
}

/** Lists the library an install brings along with every language's host. */
static inline void list_hinted_library(install_base *base) {
    list_library(base, "forebay-library", "0.1.2");
}

/**
 * The launch ecosystem: spisor-host, the runtime, the fixture loader for application, served by the fake
 * application's binary, naming commands and the background host.
 */
static inline void list_launch_catalog_requiring(host_world *world, const char *application, const char *commands_json,
                                                  int javascript_plugin, const char *plugins_json) {
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    list_runtime_library(base);
    int declares_entry = strcmp(application, APPLICATION_ID) != 0;
    list_loader_requiring(base, LOADER_ID, "1.0.0",
                          (declares_entry ? application_with_hook_entry : application_json)(application, APPLICATION_ID,
                                                                                            "{\"fake\": \"fixture-pkg\"}"),
                          commands_json, 0,
                          "[\"" BACKGROUND_ID "\"]", plugins_json);
    list_native_background(base, BACKGROUND_ID, 1);
    if (javascript_plugin) {
        list_plugin(base, SESSION_PLUGIN, "1.0.0", "typescript");
        list_hinted_library(base);
        cJSON *item = catalog_item(base, "typescript-host", "language-host", "javascript", "1.0.0");
        cJSON_AddStringToObject(item, "language", "typescript");
        cJSON *entry = add_version(item, "1.0.0");
        cJSON *files = cJSON_AddObjectToObject(entry, "files");
        cJSON_AddItemToObject(files, "host.json", served_reference(base, "typescript-host", "1.0.0", "host.json",
                                                                   "{\"entry\": \"host.js\", \"runtime\": \"javascript\", "
                                                                   "\"node\": {\"pinned\": \"26.13.1\", \"minimum\": "
                                                                   "\"22.18.0\", \"builds\": {}}}"));
        cJSON_AddItemToObject(files, "host.js", served_reference(base, "typescript-host", "1.0.0", "host.js", "export {};\n"));
    }
    write_catalog(base);
}

static inline void list_launch_catalog_for(host_world *world, const char *application, const char *commands_json,
                                           int javascript_plugin) {
    list_launch_catalog_requiring(world, application, commands_json, javascript_plugin, "[]");
}

static inline void list_launch_catalog(host_world *world, const char *commands_json, int javascript_plugin) {
    list_launch_catalog_for(world, APPLICATION_ID, commands_json, javascript_plugin);
}

/** A node on its own folder, the layer fixture, which answers a version install reuses and runs a layer when asked. */
static inline char *install_fake_node(const host_world *world) {
    char *folder = runtime_joined(world->base.root, "node-bin");
    char *path = runtime_joined(folder, "node" EXECUTABLE_ENDING);
    copy_file(LAYER_FIXTURE_PATH, path);
    spisor_memory_release(path);
    return folder;
}

/** spisor-host install --catalog <catalog> with extra arguments, the NULL-ended rest; its exit code. */
static inline int world_install(host_world *world, const char *const *extra, const char *path) {
    char *index = index_path_of(&world->base);
    const char *arguments[16] = {"install", "--catalog", index};
    size_t count = 3;
    for (; extra != NULL && *extra != NULL && count < 15; extra++) {
        arguments[count++] = *extra;
    }
    arguments[count] = NULL;
    program run;
    int code = world_run(world, &run, arguments, path);
    if (code != 0) {
        fprintf(stderr, "install answered %d: %s\n%s\n", code, run.out, run.err);
    }
    program_free(&run);
    spisor_memory_release(index);
    return code;
}

static inline cJSON *registration_in(const host_world *world, const char *id) {
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "places", places_of(&world->base));
    cJSON_AddStringToObject(argument, "id", id);
    registry_result result = registry_call(REGISTRY_GET, argument);
    cJSON *registration = cJSON_DetachItemFromObjectCaseSensitive(result.tree, "registration");
    cJSON_Delete(result.tree);
    return registration;
}

/** What the fake application tagged tag recorded when it started, NULL before it has. */
static inline cJSON *application_start(const host_world *world, const char *tag) {
    char name[256];
    snprintf(name, sizeof name, "%s.started", tag);
    return json_in(world->signals, name);
}

static inline cJSON *await_application(const host_world *world, const char *tag) {
    double started = runtime_now_milliseconds();
    cJSON *start = NULL;
    while ((start = application_start(world, tag)) == NULL && runtime_now_milliseconds() - started < START_TIMEOUT) {
        runtime_pause_milliseconds(25);
    }
    if (start == NULL) {
        fprintf(stderr, "the application %s did not start\n", tag);
        check_failures++;
    }
    return start;
}

static inline void release_application(const host_world *world, const char *tag) {
    char name[256];
    snprintf(name, sizeof name, "%s.release", tag);
    write_in(world->signals, name, "");
}

/** The holders file of host id, or NULL when there is none. */
static inline cJSON *holders_of(const host_world *world, const char *id) {
    char name[256];
    snprintf(name, sizeof name, "processes/%s.json", id);
    return json_in(world->base.state, name);
}

static inline int holder_count(const cJSON *holders) {
    return cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(holders, "holders"));
}

/** The pid the holders file of id records once it names count holders; 0 when it never does. */
static inline long await_holders(const host_world *world, const char *id, int count) {
    double started = runtime_now_milliseconds();
    while (runtime_now_milliseconds() - started < START_TIMEOUT) {
        cJSON *holders = holders_of(world, id);
        const cJSON *pid = cJSON_GetObjectItemCaseSensitive(holders, "pid");
        long found = cJSON_IsNumber(pid) && holder_count(holders) == count ? (long)pid->valuedouble : 0;
        cJSON_Delete(holders);
        if (found != 0) {
            meet_process(found);
            return found;
        }
        runtime_pause_milliseconds(25);
    }
    fprintf(stderr, "%s was never held by %d\n", id, count);
    check_failures++;
    return 0;
}

static inline int gone_within(long pid, double milliseconds) {
    double started = runtime_now_milliseconds();
    while (is_met_running(pid)) {
        if (runtime_now_milliseconds() - started > milliseconds) {
            return 0;
        }
        runtime_pause_milliseconds(25);
    }
    return 1;
}

/** Hard-kills the process met under pid when it still runs, a test's last word on anything it started. */
static inline void stop_if_alive(long pid) {
    kill_pid(pid);
}

static inline cJSON *references_of(const host_world *world, const char *id) {
    char rest[256];
    snprintf(rest, sizeof rest, "bundles/%s.json", id);
    return json_in(world->base.state, rest);
}

static inline void copy_tree(const char *source, const char *destination) {
    runtime_directory_listing listing;
    CHECK(runtime_list_directory(source, &listing) == SPISOR_OK);
    CHECK(spisor_make_directories(destination) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        char *from = runtime_joined(source, listing.entries[index].name);
        char *to = runtime_joined(destination, listing.entries[index].name);
        if (listing.entries[index].is_directory) {
            copy_tree(from, to);
        } else {
            copy_file(from, to);
        }
        spisor_memory_release(to);
        spisor_memory_release(from);
    }
    runtime_free_directory_listing(&listing);
}

static inline void sweep(const host_world *world) {
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddStringToObject(argument, "cache", world->base.cache);
    cJSON_AddStringToObject(argument, "state", world->base.state);
    catalog_answer swept = cache_call(CACHE_SWEEP, argument);
    CHECK(swept.status == SPISOR_OK);
    cJSON_Delete(swept.tree);
}

/** Has the active set hold what the cache holds as id at version. */
static inline void hold_in_set(host_world *world, const char *id, const char *version) {
    int out_of_memory = 0;
    cJSON *set = recorded_set(world->base.cache);
    CHECK(runtime_put_active_bundle(set, world->base.cache, id, version, &out_of_memory));
    write_recorded_set(world->base.cache, set);
    cJSON_Delete(set);
}

/** Puts version 2.0.0 of the loader in use, as an install leaves it before it registers the loader again. */
static inline void use_second_loader(host_world *world) {
    char *bundles = runtime_joined(world->base.cache, "bundles/" LOADER_ID);
    char *first = runtime_joined(bundles, "1.0.0");
    char *second = runtime_joined(bundles, "2.0.0");
    copy_tree(first, second);
    hold_in_set(world, LOADER_ID, "2.0.0");
    spisor_memory_release(second);
    spisor_memory_release(first);
    spisor_memory_release(bundles);
}

#if defined(_WIN32)
#define PATH_SEPARATOR ";"
#else
#define PATH_SEPARATOR ":"
#endif

static inline void install_launch_world(host_world *world, const char *suite, const char *label, int javascript) {
    start_world_at(world, suite, label);
    install_fake_application(world);
    list_launch_catalog(world, "[]", javascript);
    char *node = install_fake_node(world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, node);
    const char *plugin[] = {"--plugin", SESSION_PLUGIN, NULL};
    CHECK(world_install(world, javascript ? plugin : NULL, javascript ? path : world->bin) == 0);
    spisor_memory_release(node);
}

/** The launch ecosystem whose loader requires SESSION_PLUGIN, installed with no plugin asked for beside it. */
static inline void install_launch_world_requiring_session_plugin(host_world *world, const char *suite, const char *label) {
    start_world_at(world, suite, label);
    install_fake_application(world);
    list_launch_catalog_requiring(world, APPLICATION_ID, "[]", 1, "[\"" SESSION_PLUGIN "\"]");
    char *node = install_fake_node(world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, node);
    CHECK(world_install(world, NULL, path) == 0);
    spisor_memory_release(node);
}

static inline void launch(host_world *world, program *launcher, const char *const *application_arguments, const char *path) {
    const char *arguments[16] = {"launch", LOADER_ID};
    size_t count = 2;
    for (; *application_arguments != NULL && count < 15; application_arguments++) {
        arguments[count++] = *application_arguments;
    }
    arguments[count] = NULL;
    world_start(world, launcher, SPISOR_HOST_PATH, arguments, path, 0);
}

static inline long started_pid(const cJSON *start) {
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(start, "pid");
    long started = cJSON_IsNumber(pid) ? (long)pid->valuedouble : 0;
    meet_process(started);
    return started;
}

static inline void expect_holders(const host_world *world, const char *id, long first, long second, const char *label) {
    cJSON *holders = holders_of(world, id);
    char expected[128];
    snprintf(expected, sizeof expected, second == 0 ? "[%ld]" : "[%ld,%ld]", first, second);
    expect_json(cJSON_GetObjectItemCaseSensitive(holders, "holders"), expected, label);
    cJSON_Delete(holders);
}

/**
 * What the layers started so far wrote to the starts file once it holds part, or what it holds after
 * START_TIMEOUT; freed.
 *
 * @implNote A hold records the host's pid as it starts the process, before the layer runs at all, so a held
 * host is no proof its layer has recorded its start yet; a slow start (macOS) shows it.
 */
static inline char *await_starts_holding(const host_world *world, const char *part) {
    double started = runtime_now_milliseconds();
    char *starts = text_in(world->starts, "");
    while ((starts == NULL || strstr(starts, part) == NULL) && runtime_now_milliseconds() - started < START_TIMEOUT) {
        spisor_memory_release(starts);
        runtime_pause_milliseconds(25);
        starts = text_in(world->starts, "");
    }
    return starts;
}

/** What the activations file holds once it holds part, or what it holds after START_TIMEOUT; freed. */
static inline char *await_activations_holding(const host_world *world, const char *part) {
    double started = runtime_now_milliseconds();
    char *text = text_in(world->activations, "");
    while ((text == NULL || strstr(text, part) == NULL) && runtime_now_milliseconds() - started < START_TIMEOUT) {
        spisor_memory_release(text);
        runtime_pause_milliseconds(25);
        text = text_in(world->activations, "");
    }
    return text;
}

#define INTERFACE_ENTRY "interface" EXECUTABLE_ENDING

/** Lists interface item id, native, its bundle the fake application as its entry. */
static inline void list_interface(install_base *base, const char *id) {
    cJSON *item = catalog_item(base, id, "interface", "native", "1.0.0");
    cJSON *files = cJSON_AddObjectToObject(add_version(item, "1.0.0"), "files");
    cJSON_AddItemToObject(files, "host.json",
                          served_reference(base, id, "1.0.0", "host.json",
                                           "{\"kind\": \"interface\", \"runtime\": \"native\", \"entry\": \""
                                           INTERFACE_ENTRY "\"}"));
    cJSON_AddItemToObject(files, INTERFACE_ENTRY, served_copy(base, id, "1.0.0", INTERFACE_ENTRY, FAKE_APPLICATION_PATH));
}

#endif
