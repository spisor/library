#ifndef HOST_TEST_PROOF_FIXTURE_H
#define HOST_TEST_PROOF_FIXTURE_H

#include "spisor/allocation.h"
#include "host_fixture.h"

#define PROOF_PLUGIN_ID "fixture-plugin"
#define PROOF_COMMAND "fx"

static const char *const JAVASCRIPT_RUNTIMES[] = {"node", "bun"};

/** The spisor-host the build staged into its bundle directory, the one a catalog lists. */
static inline char *staged_spisor_host(void) {
    char rest[256];
    snprintf(rest, sizeof rest, "spisor-host/%s/spisor-host" EXECUTABLE_ENDING, runtime_platform_key());
    return runtime_joined(STAGED_BUNDLES_PATH, rest);
}

/** The environment variable name of this process, read through the wide API on Windows; freed, NULL when unset. */
static inline char *environment_value(const char *name) {
#if defined(_WIN32)
    wchar_t *wide_name = wide_of(name);
    const wchar_t *wide = _wgetenv(wide_name);
    spisor_memory_release(wide_name);
    if (wide == NULL) {
        return NULL;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    char *value = spisor_memory_allocate((size_t)bytes);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, value, bytes, NULL, NULL);
    return value;
#else
    const char *value = getenv(name);
    return value == NULL ? NULL : copy_text(value);
#endif
}

static inline int holds_file(const char *directory, const char *name, const char *extension, size_t extension_length) {
    char file[128];
    snprintf(file, sizeof file, "%s%.*s", name, (int)extension_length, extension);
    char *path = runtime_joined(directory, file);
    int held = spisor_probe_file(path) == SPISOR_FILE_PRESENT;
    spisor_memory_release(path);
    return held;
}

/**
 * Whether directory holds name as a PATH lookup could find it: bare, and on Windows with any extension
 * PATHEXT names or the shell runs anyway (node.cmd, bun.bat, an npm shim).
 */
static inline int holds_runtime(const char *directory, const char *name) {
    if (holds_file(directory, name, "", 0)) {
        return 1;
    }
#if defined(_WIN32)
    char *listed = environment_value("PATHEXT");
    char extensions[2048];
    snprintf(extensions, sizeof extensions, ".EXE;.CMD;.BAT;.COM;%s", listed == NULL ? "" : listed);
    spisor_memory_release(listed);
    for (const char *start = extensions; *start != 0;) {
        const char *end = strchr(start, ';');
        size_t length = end == NULL ? strlen(start) : (size_t)(end - start);
        if (length > 0 && holds_file(directory, name, start, length)) {
            return 1;
        }
        start += length + (end == NULL ? 0 : 1);
    }
#endif
    return 0;
}

/** Whether directory holds node or bun under the name a PATH lookup would find. */
static inline int holds_javascript_runtime(const char *directory) {
    for (size_t index = 0; index < sizeof JAVASCRIPT_RUNTIMES / sizeof JAVASCRIPT_RUNTIMES[0]; index++) {
        if (holds_runtime(directory, JAVASCRIPT_RUNTIMES[index])) {
            return 1;
        }
    }
    return 0;
}

/** The directories of path_variable that hold no JavaScript runtime, joined again; freed. */
static inline char *path_without_javascript(const char *path_variable) {
    char *copy = copy_text(path_variable == NULL ? "" : path_variable);
    char *kept = spisor_memory_allocate_zeroed(strlen(copy) + 1, 1);
    for (char *directory = strtok(copy, PATH_SEPARATOR); directory != NULL; directory = strtok(NULL, PATH_SEPARATOR)) {
        if (directory[0] != 0 && !holds_javascript_runtime(directory)) {
            strcat(kept, kept[0] == 0 ? "" : PATH_SEPARATOR);
            strcat(kept, directory);
        }
    }
    spisor_memory_release(copy);
    return kept;
}

/** Fails the test naming the directory of path_variable that holds a JavaScript runtime, when any does. */
static inline void expect_no_javascript_on(const char *path_variable, const char *label) {
    char *copy = copy_text(path_variable);
    for (char *directory = strtok(copy, PATH_SEPARATOR); directory != NULL; directory = strtok(NULL, PATH_SEPARATOR)) {
        if (directory[0] != 0 && holds_javascript_runtime(directory)) {
            fprintf(stderr, "%s: %s holds a JavaScript runtime\n", label, directory);
            check_failures++;
        }
    }
    spisor_memory_release(copy);
}

/** Runs executable with the NULL-ended arguments under the world's environment and path to its end; its exit code. */
static inline int proof_run(host_world *world, program *run, const char *executable, const char *const *arguments,
                            const char *path) {
    world_start(world, run, executable, arguments, path, 1);
    int code = program_finish(run, 120000);
    if (code != 0) {
        fprintf(stderr, "%s %s answered %d:\n%s\n%s\n", executable, arguments[0], code, run->out, run->err);
    }
    return code;
}

/** A loader for Claude Code at version, served by the fake application and requesting one command. */
static inline char *write_proof_loader(const host_world *world, const char *version) {
    char rest[256];
    snprintf(rest, sizeof rest, "inputs/loader-%s", version);
    char *directory = runtime_joined(world->base.root, rest);
    char manifest[4096];
    snprintf(manifest, sizeof manifest,
             "{\"id\": \"" LOADER_ID "\", \"version\": \"%s\", \"runtime\": \"native\", \"application\": {\"id\": \"claude\", "
             "\"label\": \"Claude Code\", \"binary\": \"" APPLICATION_ID "\", \"home\": {\"candidates\": [\"~/homes/claude\"]}, "
             "\"packages\": {\"fake\": \"fixture-pkg\"}, \"entry\": " HOOK_ENTRY_JSON "}, \"pathCommands\": {\"requested\": [\"" PROOF_COMMAND "\"], \"minimum\": 0}, "
             "\"background\": [], \"plugins\": []}",
             version);
    write_in(directory, "host.json", manifest);
    return directory;
}

/** A plugin of the fixture language, whose host runs on no JavaScript runtime. */
static inline char *write_proof_plugin(const host_world *world) {
    char *directory = runtime_joined(world->base.root, "inputs/plugin");
    write_in(directory, "plugin.json",
             "{\"importName\": \"" PROOF_PLUGIN_ID "\", \"version\": \"1.0.0\", \"language\": \"fixture-one\", "
             "\"entry\": \"plugin.bin\"}");
    write_in(directory, "plugin.bin", "native plugin bytes");
    return directory;
}

/** The fixture language's host bundle, a language-host started under native, which installs beside the plugin. */
static inline char *write_proof_language_host(const host_world *world) {
    char *directory = runtime_joined(world->base.root, "inputs/fixture-one-host");
    write_in(directory, "host.json",
             "{\"kind\": \"language-host\", \"id\": \"fixture-one-host\", \"version\": \"1.0.0\", \"libraryForm\": 1, "
             "\"language\": \"fixture-one\", \"runtime\": \"native\", \"entry\": \"program\"}");
    write_in(directory, "program", "native host bytes");
    return directory;
}

/** forebay-library's directory, which every language host is hinted with, the bytes of no library its binary. */
static inline char *write_proof_forebay_library(const host_world *world) {
    char *directory = runtime_joined(world->base.root, "inputs/forebay-library");
    write_in(directory, "library.json", "{\"version\": \"0.1.0\", \"libraryForm\": 1}");
    write_in(directory, RUNTIME_FIXTURE_BINARY, "native library bytes");
    return directory;
}

/**
 * catalog build over the staged spisor-host and runtime bundles, the fixture plugin and the loader at
 * each of the NULL-ended loader_versions, written into the world's catalog, run with no PATH at all.
 */
static inline void build_proof_catalog(host_world *world, const char *const *loader_versions) {
    CHECK(runtime_remove_tree(world->base.catalog) == SPISOR_OK);
    char host_argument[1200];
    char library_argument[1200];
    snprintf(host_argument, sizeof host_argument, "%s/spisor-host@%s", STAGED_BUNDLES_PATH, runtime_platform_key());
    snprintf(library_argument, sizeof library_argument, "runtime=%s/runtime@%s", STAGED_BUNDLES_PATH, runtime_platform_key());
    char *plugin = write_proof_plugin(world);
    char *language_host = write_proof_language_host(world);
    char *forebay = write_proof_forebay_library(world);
    char forebay_argument[1200];
    snprintf(forebay_argument, sizeof forebay_argument, "forebay-library=%s@%s", forebay, runtime_platform_key());
    const char *arguments[32] = {"catalog", "build", "--host", host_argument, "--library", library_argument, "--plugin", plugin,
                                 "--host", language_host, "--library", forebay_argument};
    size_t count = 12;
    char *loaders[8] = {NULL};
    size_t loader_count = 0;
    for (; *loader_versions != NULL && loader_count < 8; loader_versions++) {
        loaders[loader_count] = write_proof_loader(world, *loader_versions);
        arguments[count++] = "--host";
        arguments[count++] = loaders[loader_count++];
    }
    arguments[count++] = "--out";
    arguments[count++] = world->base.catalog;
    arguments[count] = NULL;
    char *empty = runtime_joined(world->base.root, "empty-path");
    CHECK(spisor_make_directories(empty) == SPISOR_OK);
    char *spisor_host = staged_spisor_host();
    program run;
    CHECK(proof_run(world, &run, spisor_host, arguments, empty) == 0);
    program_free(&run);
    spisor_memory_release(spisor_host);
    spisor_memory_release(empty);
    for (size_t index = 0; index < loader_count; index++) {
        spisor_memory_release(loaders[index]);
    }
    spisor_memory_release(forebay);
    spisor_memory_release(language_host);
    spisor_memory_release(plugin);
}

/** The home of the user the world installs for, holding Claude Code's home with settings of its own. */
static inline void prepare_user(const host_world *world) {
    CHECK(spisor_make_directories(world->base.user) == SPISOR_OK);
    write_in(world->base.user, ".profile", "# profile\n");
    write_in(world->base.user, "homes/claude/settings.json", "{\n  \"theme\": \"dark\"\n}\n");
}

#endif
