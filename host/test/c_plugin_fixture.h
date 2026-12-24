#ifndef HOST_TEST_C_PLUGIN_FIXTURE_H
#define HOST_TEST_C_PLUGIN_FIXTURE_H

#include "host_fixture.h"
#include "manifest_fixture.h"
#include "process_image.h"
#include "spisor/allocation.h"

#if defined(_WIN32)
#define SHARED_LIBRARY_PREFIX ""
#define SHARED_LIBRARY_ENDING ".dll"
#elif defined(__APPLE__)
#define SHARED_LIBRARY_PREFIX "lib"
#define SHARED_LIBRARY_ENDING ".dylib"
#else
#define SHARED_LIBRARY_PREFIX "lib"
#define SHARED_LIBRARY_ENDING ".so"
#endif

/** The file names the c-host bundle carries beside weivel-host, which a second staging of the program carries too. */
#define WEIVEL_HOST_FILE "weivel-host" EXECUTABLE_ENDING
#define WEIVEL_C_FILE SHARED_LIBRARY_PREFIX "weivel_c" SHARED_LIBRARY_ENDING
#define WEIVEL_C_STANDARD_FILE SHARED_LIBRARY_PREFIX "weivel_c_standard" SHARED_LIBRARY_ENDING
#define WEIVEL_CORE_FILE SHARED_LIBRARY_PREFIX "weivel_core" SHARED_LIBRARY_ENDING
#define WEIVEL_STANDARD_FILE SHARED_LIBRARY_PREFIX "weivel_standard" SHARED_LIBRARY_ENDING

/** The file name of path, after its last separator. */
static inline const char *file_name_of(const char *path) {
    const char *name = path;
    for (const char *at = path; *at != 0; at++) {
        if (*at == '/' || *at == '\\') {
            name = at + 1;
        }
    }
    return name;
}

/** Lists every file below folder, at its path relative to the item, as the platform files of version of item. */
static inline void list_tree(install_base *base, cJSON *item, const char *id, const char *version, const char *folder,
                             const char *prefix) {
    runtime_directory_listing listing;
    CHECK(runtime_list_directory(folder, &listing) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        const char *name = listing.entries[index].name;
        char key[256];
        int written = snprintf(key, sizeof key, "%s%s%s", prefix, prefix[0] == 0 ? "" : "/", name);
        CHECK(written > 0 && (size_t)written < sizeof key);
        if (written <= 0 || (size_t)written >= sizeof key) {
            continue;
        }
        char *path = runtime_joined(folder, name);
        if (listing.entries[index].is_directory) {
            list_tree(base, item, id, version, path, key);
        } else {
            list_platform_copy(base, item, id, version, key, path);
        }
        spisor_memory_release(path);
    }
    runtime_free_directory_listing(&listing);
}

/** The language host of language staged into folder, listed at its host.json's version as the catalog item it is. */
static inline void list_language_host_staged_in(install_base *base, const char *language, const char *runtime,
                                                const char *folder) {
    char id[128];
    snprintf(id, sizeof id, "%s-host", language);
    cJSON *manifest = json_in(folder, "host.json");
    const char *version = text_at(manifest, "version");
    cJSON *item = catalog_item(base, id, "language-host", runtime, version);
    cJSON_AddStringToObject(item, "language", language);
    list_tree(base, item, id, version, folder, "");
    cJSON_Delete(manifest);
}

/** runtime as staged into folder, its binary the one a layer binds weivel.host from. */
static inline void list_runtime_staged_in(install_base *base, const char *folder) {
    cJSON *declaration = json_in(folder, "library.json");
    const char *version = text_at(declaration, "version");
    cJSON *item = catalog_item(base, "runtime", "library", NULL, version);
    char *declaration_path = runtime_joined(folder, "library.json");
    char *binary = runtime_joined(folder, RUNTIME_BINARY_NAME);
    list_platform_copy(base, item, "runtime", version, "library.json", declaration_path);
    list_platform_copy(base, item, "runtime", version, RUNTIME_BINARY_NAME, binary);
    spisor_memory_release(binary);
    spisor_memory_release(declaration_path);
    cJSON_Delete(declaration);
}

/** The version of the language host staged at folder, as its host.json names it; freed. */
static inline char *staged_version(const char *folder) {
    cJSON *manifest = json_in(folder, "host.json");
    char *version = copy_text(text_at(manifest, "version") == NULL ? "" : text_at(manifest, "version"));
    cJSON_Delete(manifest);
    return version;
}

/** The c-host bundle the build staged, weivel/c's program as the host of c. */
static inline void list_staged_c_host(install_base *base) {
    char *folder = runtime_joined(STAGED_BUNDLES_PATH, "c-host");
    list_language_host_staged_in(base, "c", "native", folder);
    spisor_memory_release(folder);
}

/**
 * Stages the weivel-host spisor_add_fixture_languages built for the invented language, with stage-bundle itself, into
 * <world>/staged/<language>-host, and lists it as that language's native host.
 */
static inline void list_c_host_program_as(host_world *world, const char *language) {
    char folder_rest[128];
    char platform_rest[128];
    snprintf(folder_rest, sizeof folder_rest, "staged/%s-host", language);
    snprintf(platform_rest, sizeof platform_rest, "c-host/%s", runtime_platform_key());
    char *folder = runtime_joined(world->base.root, folder_rest);
    char *program_folder = runtime_joined(STAGED_BUNDLES_PATH, platform_rest);
    char *language_folder = runtime_joined(FIXTURE_LANGUAGE_HOSTS_PATH, language);
    char *core = runtime_joined(program_folder, WEIVEL_CORE_FILE);
    char *standard = runtime_joined(program_folder, WEIVEL_STANDARD_FILE);
    write_in(world->base.root, "staged/host-data.json", "{}");
    char *data = runtime_joined(world->base.root, "staged/host-data.json");
    const char *arguments[] = {"language-host", folder, "1.1.0", language, "native", WEIVEL_HOST_FILE, data, core,
                               standard, WEIVEL_C_FILE, WEIVEL_C_STANDARD_FILE, NULL};
    program run;
    prepare_program(&run, world->base.root, "stage-second-language");
    cJSON *list = strings_of(arguments);
    cJSON *environment = cJSON_CreateObject();
    copy_system_variable(environment, "SystemRoot");
    program_start(&run, STAGE_BUNDLE_PATH, list, environment, language_folder, 1);
    if (program_finish(&run, 120000) != 0) {
        fprintf(stderr, "staging the program as %s-host failed: %s\n", language, run.err);
        check_failures++;
    }
    list_language_host_staged_in(&world->base, language, "native", folder);
    program_free(&run);
    cJSON_Delete(environment);
    cJSON_Delete(list);
    spisor_memory_release(data);
    spisor_memory_release(standard);
    spisor_memory_release(core);
    spisor_memory_release(language_folder);
    spisor_memory_release(program_folder);
    spisor_memory_release(folder);
}

/**
 * The C fixture plugin as id in language: its manifest providing `<id>:<service>` and consuming the JSON array
 * `consumes`, with `members`, further JSON members beginning with a comma or empty, written after its services; its
 * entry the plugin library.
 */
static inline void list_c_plugin(host_world *world, const char *id, const char *language, const char *service,
                                 const char *consumes, const char *members) {
    install_base *base = &world->base;
    const char *library = file_name_of(C_FIXTURE_PLUGIN_PATH);
    size_t capacity = strlen(consumes) + strlen(members) + 1024;
    char *manifest = spisor_memory_allocate(capacity);
    snprintf(manifest, capacity,
             "{\"id\": \"%s\", \"importName\": \"%s\", \"version\": \"1.0.0\", \"language\": \"%s\", "
             "\"entry\": \"%s\", \"services\": {\"provides\": [\"%s:%s\"], \"consumes\": %s}%s}",
             id, id, language, library, id, service, consumes, members);
    char rest[256];
    snprintf(rest, sizeof rest, "inputs/%s", id);
    char *folder = runtime_joined(base->root, rest);
    write_manifest_in(folder, manifest);
    char *manifest_path = runtime_joined(folder, "plugin.json");
    cJSON *item = catalog_item(base, id, "plugin", language, "1.0.0");
    list_platform_copy(base, item, id, "1.0.0", "plugin.json", manifest_path);
    list_platform_copy(base, item, id, "1.0.0", library, C_FIXTURE_PLUGIN_PATH);
    spisor_memory_release(manifest_path);
    spisor_memory_release(folder);
    spisor_memory_release(manifest);
}

/** Lists the file each action's `ready` names, which stands beside the manifest at manifest_path. */
static inline void list_ready_files(host_world *world, cJSON *item, const cJSON *manifest, const char *manifest_path) {
    const cJSON *action;
    cJSON_ArrayForEach(action, cJSON_GetObjectItemCaseSensitive(manifest, "actions")) {
        const char *file = text_at(cJSON_GetObjectItemCaseSensitive(action, "ready"), "file");
        if (file != NULL) {
            char path[1024];
            int folder_length = (int)(strlen(manifest_path) - strlen("plugin.json"));
            CHECK((size_t)snprintf(path, sizeof path, "%.*s%s", folder_length, manifest_path, file) < sizeof path);
            list_platform_copy(&world->base, item, text_at(manifest, "id"), text_at(manifest, "version"), file, path);
        }
    }
}

/**
 * A built plugin listed from its own manifest at manifest_path, its id, language, version and entry read from it, its
 * entry the file at entry_path, and what its actions have ready beside it: how a plugin repo puts the plugin it builds in
 * a world.
 */
static inline void list_built_plugin(host_world *world, const char *manifest_path, const char *entry_path) {
    char *text = read_text_file(manifest_path);
    cJSON *manifest = cJSON_Parse(text);
    const char *id = text_at(manifest, "id");
    const char *language = text_at(manifest, "language");
    const char *version = text_at(manifest, "version");
    const char *entry = text_at(manifest, "entry");
    CHECK(id != NULL && language != NULL && version != NULL && entry != NULL);
    if (id != NULL && language != NULL && version != NULL && entry != NULL) {
        cJSON *item = catalog_item(&world->base, id, "plugin", language, version);
        list_platform_copy(&world->base, item, id, version, "plugin.json", manifest_path);
        list_platform_copy(&world->base, item, id, version, entry, entry_path);
        list_ready_files(world, item, manifest, manifest_path);
    }
    cJSON_Delete(manifest);
    spisor_memory_release(text);
}

/** The user's access settings of plugin id, the JSON object settings, in the world's portable access store. */
static inline void write_access_store(host_world *world, const char *id, const char *settings) {
    char rest[256];
    snprintf(rest, sizeof rest, "access/%s.json", id);
    write_in(world->base.portable, rest, settings);
}

/** The user's portable settings of plugin id, the JSON object settings, in `<portable>/plugins/<id>/config.json`. */
static inline void write_portable_settings(host_world *world, const char *id, const char *settings) {
    char rest[256];
    snprintf(rest, sizeof rest, "plugins/%s/config.json", id);
    write_in(world->base.portable, rest, settings);
}

/**
 * Expects the process pid to run the program of the installed bundle of item at version: its image ends
 * `/bundles/<item>/<version>/<platform>/weivel-host`, which no other item's install folder does.
 */
static inline void expect_runs_program_of(long pid, const char *item, const char *version, const char *label) {
    char ending[512];
    snprintf(ending, sizeof ending, "/bundles/%s/%s/%s/" WEIVEL_HOST_FILE, item, version, runtime_platform_key());
    char *image = process_image_of(pid);
    size_t length = image == NULL ? 0 : strlen(image);
    size_t ending_length = strlen(ending);
    if (length < ending_length || strcmp(image + length - ending_length, ending) != 0) {
        fprintf(stderr, "%s: process %ld runs %s, not one ending %s\n", label, pid, image == NULL ? "(unknown)" : image,
                ending);
        check_failures++;
    }
    spisor_memory_release(image);
}

/** Runs spisor-host action for the loader's plugin's action with no input, its code; run holds what it printed. */
static inline int run_action(host_world *world, program *run, const char *plugin, const char *action) {
    const char *arguments[] = {"action", LOADER_ID, plugin, action, NULL};
    return world_run(world, run, arguments, NULL);
}

#endif
