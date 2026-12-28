#include "open_libraries.h"

#include <string.h>

#include <weivel/c/standard.h>

#include "boot_hint.h"
#include "cache_marker.h"
#include "host_advice.h"
#include "host_path.h"
#include "json_members.h"
#include "library_form.h"
#include "refusal_json.h"
#include "shared_library.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "text_copy.h"

#define CORE_LIBRARY SHARED_LIBRARY_PREFIX "weivel_core" SHARED_LIBRARY_ENDING

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static cJSON *broken(const char *id, const char *why, const char *what) {
    const char *parts[4] = {"what is stored as ", id, why, what == NULL ? "" : what};
    return spisor_refusal_json(parts, 4, RUNTIME_MEND_FIX);
}

/** Reads the declaration beside the library's binary; 0 with *refusal set, or with it NULL when memory runs out. */
static int read_declaration(program_library *library, const char *directory, cJSON **refusal) {
    char *path = runtime_joined(directory, RUNTIME_LIBRARY_DECLARATION);
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_OUT_OF_MEMORY;
    uint8_t *text = path == NULL ? NULL : spisor_read_file_reporting(path, &length, &outcome);
    weivel_standard_refusal why = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = text == NULL ? WEIVEL_STATUS_REFUSED
                                        : weivel_standard_read_library((const char *)text, length, &library->declaration,
                                                                       &why);
    int is_out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY || status == WEIVEL_STATUS_OUT_OF_MEMORY;
    if (status != WEIVEL_STATUS_OK && !is_out_of_memory) {
        *refusal = broken(library->id, " has no declaration that can be read, at ", path);
    }
    weivel_standard_refusal_release(&why);
    spisor_memory_release(text);
    spisor_memory_release(path);
    return status == WEIVEL_STATUS_OK;
}

static int load_binary(spisor_program *program, program_library *library, const char *binary, cJSON **refusal) {
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    weivel_c_status status = weivel_c_host_load_library(program->host, binary, &library->declaration, &library->loaded,
                                                        &failure, NULL);
    if (status == WEIVEL_C_STATUS_OK) {
        return 1;
    }
    library->loaded = NULL;
    if (status != WEIVEL_C_STATUS_OUT_OF_MEMORY) {
        *refusal = failure.missing_symbol != NULL ? broken(library->id, " could not be loaded, it lacks ", failure.missing_symbol)
                   : failure.refused_text != NULL
                       ? broken(library->id, " could not be loaded, its description is wrong: ", failure.refused_text)
                       : broken(library->id, " could not be loaded from ", binary);
    }
    return 0;
}

/**
 * Whether every file stored in directory still has its size; 0 with *refusal set, or with it NULL when memory runs out.
 *
 * @implNote Asked before anything is loaded from it, since a library cut short crashes the program on some systems.
 */
static int is_whole(const char *directory, const char *id, cJSON **refusal) {
    cJSON *check = runtime_cache_check_version_sizes(directory);
    const char *kind = runtime_json_text(check, "kind");
    int is_intact = kind != NULL && strcmp(kind, "intact") == 0;
    if (!is_intact && kind != NULL) {
        const char *detail = runtime_json_text(check, "detail");
        *refusal = broken(id, detail == NULL ? " is not stored in " : " cannot be used: ",
                          detail == NULL ? directory : detail);
    }
    cJSON_Delete(check);
    return is_intact;
}

/** Opens the library id; one the set in use names no binary for holds nothing to load, and stays without a table. */
static int open_library(spisor_program *program, program_library *library, const char *id, cJSON **refusal) {
    const cJSON *recorded = member(program->libraries, id);
    const char *binary = runtime_json_text(recorded, "binary");
    if (recorded == NULL) {
        *refusal = broken(id, " is not in the set in use", NULL);
        return 0;
    }
    library->id = spisor_copy_text(id);
    const char *directory = runtime_json_text(recorded, "directory");
    return library->id != NULL &&
           (binary == NULL ||
            (is_whole(directory, id, refusal) && read_declaration(library, directory, refusal) &&
             load_binary(program, library, binary, refusal)));
}

static int create_host(spisor_program *program, cJSON **refusal) {
    weivel_c_host_options options = WEIVEL_INIT(weivel_c_host_options);
    weivel_c_core_load_failure failure = WEIVEL_INIT(weivel_c_core_load_failure);
    char *bundle = runtime_joined(program->place.folder, "..");
    int is_stored_whole = bundle != NULL && is_whole(bundle, program->place.id, refusal);
    spisor_memory_release(bundle);
    if (!is_stored_whole) {
        return 0;
    }
    char *core = runtime_joined(program->place.folder, CORE_LIBRARY);
    options.core_path = core;
    options.contracts_reader = weivel_c_standard_contracts_reader();
    weivel_c_status status = core == NULL ? WEIVEL_C_STATUS_OUT_OF_MEMORY
                                          : weivel_c_host_create(&options, &program->host, &failure);
    if (status != WEIVEL_C_STATUS_OK && status != WEIVEL_C_STATUS_OUT_OF_MEMORY) {
        *refusal = broken("weivel", " could not be loaded from ", core);
    }
    spisor_memory_release(core);
    return status == WEIVEL_C_STATUS_OK;
}

int program_open_libraries(spisor_program *program, cJSON **refusal) {
    const cJSON *listed = member(program->manifest, "libraries");
    size_t count = (size_t)cJSON_GetArraySize(listed);
    *refusal = NULL;
    program->opened = spisor_memory_allocate_zeroed(count + 1, sizeof *program->opened);
    if (program->opened == NULL || !create_host(program, refusal)) {
        return 0;
    }
    const cJSON *id;
    cJSON_ArrayForEach(id, listed) {
        program_library *library = &program->opened[program->opened_count++];
        library->declaration.size = sizeof library->declaration;
        if (!open_library(program, library, id->valuestring, refusal)) {
            return 0;
        }
    }
    return 1;
}

static int offers(const program_library *library, const char *id, uint32_t *revision) {
    for (size_t index = 0; index < library->declaration.service_count; index++) {
        if (strcmp(library->declaration.services[index].id, id) == 0) {
            *revision = library->declaration.services[index].revision;
            return library->loaded != NULL;
        }
    }
    return 0;
}

static cJSON *not_offered(const spisor_program *program, const char *id) {
    const char *parts[4] = {"no library of ", runtime_json_text(program->manifest, "label"), " offers the service ", id};
    return spisor_refusal_json(parts, 4, RUNTIME_MEND_FIX);
}

/** The table library offers as id, once it does at revision. */
static const void *table_of(const spisor_program *program, const program_library *library, const char *id,
                            uint32_t offered, uint32_t revision, cJSON **refusal) {
    const void *table = NULL;
    if (offered != revision) {
        *refusal = broken(library->id, " offers another revision than this program was built for of ", id);
    } else if (weivel_c_library_definition(library->loaded, id, &table) != WEIVEL_C_STATUS_OK) {
        table = NULL;
        *refusal = not_offered(program, id);
    }
    return table;
}

static const void *find_service(const spisor_program *program, const char *id, uint32_t revision, cJSON **refusal) {
    uint32_t offered = 0;
    *refusal = NULL;
    for (size_t index = 0; index < program->opened_count; index++) {
        if (offers(&program->opened[index], id, &offered)) {
            return table_of(program, &program->opened[index], id, offered, revision, refusal);
        }
    }
    *refusal = not_offered(program, id);
    return NULL;
}

const void *spisor_program_service(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal) {
    const void *table = find_service(program, id, revision, refusal);
    program_name_fix(program, *refusal);
    return table;
}

/** The library that draws: the one in the set in use for this program that its host.json does not list as another. */
static const char *pages_library(const spisor_program *program) {
    const cJSON *recorded;
    cJSON_ArrayForEach(recorded, program->libraries) {
        const cJSON *listed;
        int is_listed = 0;
        cJSON_ArrayForEach(listed, member(program->manifest, "libraries")) {
            is_listed = is_listed || strcmp(listed->valuestring, recorded->string) == 0;
        }
        if (!is_listed) {
            return recorded->string;
        }
    }
    return NULL;
}

int program_has_drawing(const spisor_program *program) {
    return pages_library(program) != NULL;
}

static void close_library(program_library *library) {
    weivel_standard_library_release(&library->declaration);
    spisor_memory_release(library->id);
    library->id = NULL;
    library->loaded = NULL;
}

static const void *find_pages(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal) {
    program_library *pages = &program->pages;
    const char *chosen = pages_library(program);
    uint32_t offered = 0;
    *refusal = NULL;
    if (chosen == NULL) {
        return NULL;
    }
    if (pages->id == NULL) {
        pages->declaration.size = sizeof pages->declaration;
        if (!open_library(program, pages, chosen, refusal)) {
            close_library(pages);
            return NULL;
        }
    }
    if (!offers(pages, id, &offered)) {
        *refusal = broken(chosen, " was chosen to draw, but offers no ", id);
        return NULL;
    }
    return table_of(program, pages, id, offered, revision, refusal);
}

const void *spisor_program_pages(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal) {
    const void *table = find_pages(program, id, revision, refusal);
    program_name_fix(program, *refusal);
    return table;
}

void program_close_libraries(spisor_program *program) {
    if (program->host != NULL) {
        uint32_t finished = 0;
        weivel_c_host_destroy(program->host, &finished);
        weivel_c_host_free(program->host);
        program->host = NULL;
    }
    for (size_t index = 0; index < program->opened_count; index++) {
        close_library(&program->opened[index]);
    }
    close_library(&program->pages);
    spisor_memory_release(program->opened);
    program->opened = NULL;
    program->opened_count = 0;
}
