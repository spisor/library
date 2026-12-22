#include "network_entry.h"

#include <string.h>

#include "json_members.h"

#define SETTING_TARGET "setting:"

int runtime_is_network_entry(const cJSON *entry, const char *mode) {
    const char *kind = runtime_json_text(entry, "kind");
    const char *entry_mode = runtime_json_text(entry, "mode");
    return kind != NULL && entry_mode != NULL && strcmp(kind, "network") == 0 && strcmp(entry_mode, mode) == 0;
}

const char *runtime_entry_setting(const cJSON *entry) {
    const char *target = runtime_json_text(entry, "target");
    size_t length = strlen(SETTING_TARGET);
    if (target == NULL || strncmp(target, SETTING_TARGET, length) != 0 || target[length] == '\0') {
        return NULL;
    }
    return target + length;
}
