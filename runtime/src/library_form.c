#include "library_form.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "boot_hint.h"
#include "host_path.h"
#include "interface_choice.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"
#include "refusal_json.h"
#include "text_builder.h"

/** One version of an item: what the catalog lists of it, else what is `read` from its manifest on the disk. */
typedef struct described_version {
    const char *id;
    const char *version;
    const cJSON *listed;
    cJSON *read;
} described_version;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_text(const char *text, const char *expected) {
    return text != NULL && strcmp(text, expected) == 0;
}

static const cJSON *listed_item(const runtime_install_run *run, const char *id) {
    return member(member(run->catalog, "items"), id);
}

static cJSON *read_manifest(char *path, int *out_of_memory) {
    cJSON *manifest = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    *out_of_memory = *out_of_memory || path == NULL;
    spisor_memory_release(path);
    return manifest;
}

static cJSON *read_bundle(const runtime_install_run *run, const char *id, const char *version, const char *name,
                          int *out_of_memory) {
    const char *segments[5] = {run->cache, "bundles", id, version, name};
    return read_manifest(runtime_joined_segments(segments, 5), out_of_memory);
}

static double form_of(const described_version *described) {
    const cJSON *form = member(described->listed != NULL ? described->listed : described->read,
                               RUNTIME_LIBRARY_FORM_MEMBER);
    return cJSON_IsNumber(form) ? form->valuedouble : 0;
}

/** What the catalog says of item id, else what its manifest does, by name; borrowed. */
static const char *said_of(const runtime_install_run *run, const described_version *described, const char *name) {
    const cJSON *item = listed_item(run, described->id);
    return runtime_json_text(item != NULL ? item : described->read, name);
}

static described_version program_of(const runtime_install_run *run, const cJSON *hint, int *out_of_memory) {
    described_version program = {hint->string, runtime_json_text(hint, "host"), NULL, NULL};
    program.listed = program.version == NULL ? NULL
                                             : member(member(listed_item(run, program.id), "versions"), program.version);
    if (program.version != NULL && program.listed == NULL) {
        program.read = read_bundle(run, program.id, program.version, "host.json", out_of_memory);
    }
    return program;
}

static described_version library_of(const runtime_install_run *run, const cJSON *hinted, int *out_of_memory) {
    described_version library = {hinted->string, runtime_json_text(hinted, "version"), NULL, NULL};
    library.listed = member(member(listed_item(run, library.id), "versions"), library.version);
    if (library.listed == NULL) {
        const char *directory = runtime_json_text(hinted, "directory");
        library.read = directory == NULL
                           ? NULL
                           : read_manifest(runtime_joined(directory, RUNTIME_LIBRARY_DECLARATION), out_of_memory);
    }
    return library;
}

/** Whether a plugin of set is written in language, one the catalog lists no more by its own manifest. */
static int has_plugin_in(const runtime_install_run *run, const cJSON *set, const char *language, int *out_of_memory) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(set, "items")) {
        const cJSON *listed = listed_item(run, item->string);
        cJSON *read = listed != NULL ? NULL
                                     : read_bundle(run, item->string, runtime_json_text(item, "version"),
                                                   "plugin.json", out_of_memory);
        const char *kind = runtime_json_text(listed, "kind");
        int is_plugin = listed == NULL ? read != NULL : is_text(kind, "plugin");
        int is_written_in = is_plugin && is_text(runtime_json_text(listed != NULL ? listed : read, "language"), language);
        cJSON_Delete(read);
        if (is_written_in) {
            return 1;
        }
    }
    return 0;
}

static int would_start(const runtime_install_run *run, const cJSON *set, const described_version *program,
                       const runtime_interface_choice *chosen, int *out_of_memory) {
    const char *kind = said_of(run, program, "kind");
    const char *language = said_of(run, program, "language");
    if (is_text(kind, "language-host")) {
        return language != NULL && has_plugin_in(run, set, language, out_of_memory);
    }
    int is_chosen = is_text(kind, "interface") && chosen->kind == RUNTIME_INTERFACE_CHOSEN &&
                    strcmp(chosen->id, program->id) == 0;
    return is_chosen || is_text(kind, "host");
}

static int is_pinned(const runtime_install_run *run, const char *id) {
    return runtime_json_text(member(member(run->values, "plugins"), id), "pin") != NULL;
}

static cJSON *unfit_refusal(const runtime_install_run *run, const described_version *program,
                            const described_version *library) {
    const char *pinned = is_pinned(run, library->id) ? library->id : is_pinned(run, program->id) ? program->id : NULL;
    const char *parts[8] = {program->id, " ", program->version, " cannot load ", library->id, " ", library->version,
                            ", since they are built for two forms of a library, so what is installed runs on unchanged"};
    const char *fix_parts[3] = {"take plugins.", pinned, ".pin out of the settings, then install again"};
    char *fix = pinned == NULL ? spisor_copy_text("install again once the catalog's sources list versions of both that "
                                                  "were released together")
                               : spisor_joined_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 8, fix);
    spisor_memory_release(fix);
    return refusal;
}

/** Whether program states the form of every library hint has it boot. */
static int loads_its_libraries(const runtime_install_run *run, const described_version *program, const cJSON *hint,
                               cJSON **refusal, int *out_of_memory) {
    const cJSON *hinted;
    double form = form_of(program);
    cJSON_ArrayForEach(hinted, member(hint, "libraries")) {
        described_version library = library_of(run, hinted, out_of_memory);
        int fits = form != 0 && form_of(&library) == form;
        if (!fits && !*out_of_memory) {
            *refusal = unfit_refusal(run, program, &library);
        }
        cJSON_Delete(library.read);
        if (!fits) {
            return 0;
        }
    }
    return 1;
}

int runtime_forms_fit(const runtime_install_run *run, const cJSON *set, cJSON **refusal) {
    runtime_interface_choice chosen = runtime_choose_interface(run->values, run->catalog);
    int out_of_memory = chosen.kind == RUNTIME_INTERFACE_OUT_OF_MEMORY;
    int fit = !out_of_memory;
    const cJSON *hint;
    cJSON_ArrayForEach(hint, member(set, "hosts")) {
        described_version program = {NULL, NULL, NULL, NULL};
        if (!fit) {
            break;
        }
        program = program_of(run, hint, &out_of_memory);
        fit = !out_of_memory && (!would_start(run, set, &program, &chosen, &out_of_memory) ||
                                 loads_its_libraries(run, &program, hint, refusal, &out_of_memory)) &&
              !out_of_memory;
        cJSON_Delete(program.read);
    }
    runtime_free_interface_choice(&chosen);
    return fit;
}
