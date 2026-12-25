#include "interface_choice.h"

#include <string.h>

#include "text_builder.h"
#include "json_members.h"

static int is_of_kind(const cJSON *item, const char *expected) {
    const char *kind = runtime_json_text(item, "kind");
    return kind != NULL && strcmp(kind, expected) == 0;
}

static int is_interface(const cJSON *item) {
    return is_of_kind(item, "interface");
}

/** Whether chosen, the setting or NULL, is a library catalog lists. */
static int names_a_library(const cJSON *catalog, const char *chosen) {
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(catalog, "items");
    return chosen != NULL && is_of_kind(cJSON_GetObjectItemCaseSensitive(items, chosen), "library");
}

/** The ids of every item the catalog lists of kind interface, in its order; NULL when memory runs out. */
static cJSON *interface_items(const cJSON *catalog) {
    cJSON *ids = cJSON_CreateArray();
    const cJSON *items = ids == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(catalog, "items");
    const cJSON *item;
    cJSON_ArrayForEach(item, items) {
        cJSON *id = is_interface(item) ? cJSON_CreateString(item->string) : NULL;
        if (is_interface(item) && (id == NULL || !cJSON_AddItemToArray(ids, id))) {
            cJSON_Delete(id);
            cJSON_Delete(ids);
            return NULL;
        }
    }
    return ids;
}

runtime_interface_choice runtime_choose_interface(const cJSON *values, const cJSON *catalog) {
    runtime_interface_choice choice = {RUNTIME_INTERFACE_OUT_OF_MEMORY, NULL, interface_items(catalog)};
    const char *chosen = runtime_json_text(values, RUNTIME_INTERFACE_SETTING);
    int count = cJSON_GetArraySize(choice.listed);
    if (choice.listed == NULL) {
        return choice;
    }
    if (chosen != NULL && !names_a_library(catalog, chosen)) {
        choice.kind = strcmp(chosen, RUNTIME_HEADLESS) == 0 ? RUNTIME_INTERFACE_HEADLESS : RUNTIME_INTERFACE_CHOSEN;
        choice.id = choice.kind == RUNTIME_INTERFACE_CHOSEN ? chosen : NULL;
    } else if (count == 1) {
        choice.kind = RUNTIME_INTERFACE_CHOSEN;
        choice.id = choice.listed->child->valuestring;
    } else {
        choice.kind = count == 0 ? RUNTIME_INTERFACE_HEADLESS : RUNTIME_INTERFACE_UNCHOSEN;
    }
    return choice;
}

const char *runtime_choose_pages(const cJSON *values, const cJSON *catalog, const cJSON *manifest) {
    const char *chosen = runtime_json_text(values, RUNTIME_INTERFACE_SETTING);
    if (chosen != NULL && strcmp(chosen, RUNTIME_HEADLESS) == 0) {
        return NULL;
    }
    return names_a_library(catalog, chosen) ? chosen : runtime_json_text(manifest, "pages");
}

void runtime_free_interface_choice(runtime_interface_choice *choice) {
    cJSON_Delete(choice->listed);
    choice->listed = NULL;
    choice->id = NULL;
}

char *runtime_joined_interface_ids(const cJSON *ids) {
    spisor_text text;
    spisor_text_start(&text);
    spisor_text_add(&text, "");
    for (const cJSON *id = ids->child; id != NULL; id = id->next) {
        spisor_text_add(&text, id == ids->child ? "" : ", ");
        spisor_text_add(&text, id->valuestring);
    }
    return spisor_text_finish(&text);
}
