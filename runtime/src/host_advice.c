#include "host_advice.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "ascii.h"
#include "cache_folders.h"
#include "cache_place.h"
#include "cache_refusal.h"
#include "catalog_semver.h"
#include "catalog_text.h"
#include "host_path.h"
#include "install_run.h"
#include "json_members.h"
#include "platform_key.h"
#include "runnable.h"
#include "spisor/file.h"

#define PROGRAM RUNTIME_ECOSYSTEM_HOST_ID " "

static const char *const COMMANDS[] = {"install", "update", "status", "remove", "launch", "open", "action"};

/** The executable of spisor-host's version, freed; NULL when it is not there or memory runs out. */
static char *executable_of(const char *cache, const char *version, int *out_of_memory) {
#if defined(_WIN32)
    static const char *const file = RUNTIME_ECOSYSTEM_HOST_ID ".exe";
#else
    static const char *const file = RUNTIME_ECOSYSTEM_HOST_ID;
#endif
    char *directory = runtime_cache_bundle_directory(cache, RUNTIME_ECOSYSTEM_HOST_ID, version, out_of_memory);
    if (directory == NULL) {
        return NULL;
    }
    const char *segments[2] = {runtime_platform_key(), file};
    char *executable = runtime_cache_resolve(directory, segments, 2);
    spisor_memory_release(directory);
    spisor_file_presence presence = executable == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(executable);
    *out_of_memory = presence == SPISOR_FILE_OUT_OF_MEMORY;
    if (presence != SPISOR_FILE_PRESENT) {
        spisor_memory_release(executable);
        return NULL;
    }
    return executable;
}

static char *newest_executable(const char *cache, int *out_of_memory) {
    const char *segments[3] = {cache, "bundles", RUNTIME_ECOSYSTEM_HOST_ID};
    cJSON *versions = runtime_cache_folder_names(segments, 3);
    char *newest = NULL;
    const char *newest_version = NULL;
    const cJSON *version;
    *out_of_memory = versions == NULL;
    cJSON_ArrayForEach(version, versions) {
        if (*out_of_memory ||
            (newest != NULL && runtime_catalog_compare_versions(version->valuestring, newest_version) <= 0)) {
            continue;
        }
        char *executable = executable_of(cache, version->valuestring, out_of_memory);
        if (executable != NULL) {
            spisor_memory_release(newest);
            newest = executable;
            newest_version = version->valuestring;
        }
    }
    cJSON_Delete(versions);
    return newest;
}

char *runtime_host_to_name(const char *cache, int *out_of_memory) {
    cJSON *set = runtime_read_active_set(cache, out_of_memory);
    const char *version = runtime_json_text(set, "host");
    char *executable = version == NULL || *out_of_memory ? NULL : executable_of(cache, version, out_of_memory);
    cJSON_Delete(set);
    executable = executable != NULL || *out_of_memory ? executable : newest_executable(cache, out_of_memory);
    if (executable != NULL) {
        runtime_make_runnable(executable);
    }
    return executable;
}

static int is_word_end(char character) {
    return !spisor_is_ascii_letter(character) && !spisor_is_ascii_digit(character) && character != '-';
}

/** Whether text at `at` names spisor-host as a program: a word of its own, a command after it. */
static int names_program(const char *text, const char *at) {
    if (strncmp(at, PROGRAM, strlen(PROGRAM)) != 0 || (at != text && at[-1] != ' ')) {
        return 0;
    }
    const char *word = at + strlen(PROGRAM);
    for (size_t index = 0; index < sizeof COMMANDS / sizeof COMMANDS[0]; index++) {
        size_t length = strlen(COMMANDS[index]);
        if (strncmp(word, COMMANDS[index], length) == 0 && is_word_end(word[length])) {
            return 1;
        }
    }
    return 0;
}

/**
 * Adds executable as a shell takes it for one word.
 *
 * @implNote On Windows as PowerShell reads it, where a path in quotes alone is a text and no program.
 */
static void add_program(runtime_catalog_text *text, const char *executable) {
    int is_plain = strpbrk(executable, " &()'`$;,!%^") == NULL;
#if defined(_WIN32)
    const char *before = is_plain ? "" : "& \"";
    const char *after = is_plain ? "" : "\"";
#else
    const char *before = is_plain ? "" : "'";
    const char *after = before;
#endif
    runtime_catalog_text_add(text, before);
    runtime_catalog_text_add(text, executable);
    runtime_catalog_text_add(text, after);
}

int runtime_names_host(const char *fix) {
    for (const char *at = fix; *at != 0; at++) {
        if (names_program(fix, at)) {
            return 1;
        }
    }
    return 0;
}

char *runtime_named_fix(const char *fix, const char *executable) {
    runtime_catalog_text text;
    runtime_catalog_text_start(&text);
    for (const char *at = fix; *at != 0; at++) {
        if (names_program(fix, at)) {
            add_program(&text, executable);
            at += strlen(RUNTIME_ECOSYSTEM_HOST_ID) - 1;
        } else {
            runtime_catalog_text_add_character(&text, *at);
        }
    }
    return runtime_catalog_text_finish(&text);
}

char *runtime_runnable_mend_fix(const char *cache) {
    int out_of_memory = 0;
    char *executable = runtime_host_to_name(cache, &out_of_memory);
    char *fix = out_of_memory        ? NULL
                : executable == NULL ? runtime_catalog_copy(RUNTIME_RELEASE_FIX)
                                     : runtime_named_fix(RUNTIME_MEND_FIX, executable);
    spisor_memory_release(executable);
    return fix;
}

static int name_fix(cJSON *value, const char *executable) {
    char *named = runtime_named_fix(value->valuestring, executable);
    int is_set = named != NULL && cJSON_SetValuestring(value, named) != NULL;
    spisor_memory_release(named);
    return is_set;
}

int runtime_name_every_fix(cJSON *value, const char *executable) {
    int named = 1;
    cJSON *member;
    cJSON_ArrayForEach(member, value) {
        int is_fix = cJSON_IsString(member) && member->string != NULL && strcmp(member->string, "fix") == 0;
        named = named && (is_fix ? name_fix(member, executable) : runtime_name_every_fix(member, executable));
    }
    return named;
}
