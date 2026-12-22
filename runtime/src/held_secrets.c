#include "held_secrets.h"

#include <string.h>

#include "allocation.h"
#include "spisor/definition.h"
#include "text_copy.h"

static cJSON *held_secrets;

static size_t count_of(const char *text, const char *hidden) {
    size_t count = 0;
    for (const char *at = strstr(text, hidden); at != NULL; at = strstr(at + strlen(hidden), hidden)) {
        count++;
    }
    return count;
}

/** text with each place hidden stands at replaced by `<name>`, freed; NULL when memory runs out. */
static char *replaced(const char *text, const char *hidden, const char *name) {
    size_t name_length = strlen(name);
    char *built = spisor_memory_allocate(strlen(text) + count_of(text, hidden) * (name_length + 2) + 1);
    char *end = built;
    if (built == NULL) {
        return NULL;
    }
    for (const char *at = strstr(text, hidden); at != NULL; at = strstr(text, hidden)) {
        memcpy(end, text, (size_t)(at - text));
        end += at - text;
        *end++ = '<';
        memcpy(end, name, name_length);
        end += name_length;
        *end++ = '>';
        text = at + strlen(hidden);
    }
    strcpy(end, text);
    return built;
}

/** The value of secret as JSON writes it between its quotes, freed with cJSON_free; NULL when memory runs out. */
static char *escaped(const cJSON *secret) {
    char *quoted = cJSON_PrintUnformatted(secret);
    if (quoted != NULL) {
        size_t length = strlen(quoted) - 2;
        memmove(quoted, quoted + 1, length);
        quoted[length] = 0;
    }
    return quoted;
}

/** text, freed here, with secret replaced in both its forms; NULL when memory runs out. */
static char *hide(char *text, const cJSON *secret) {
    char *escaped_value = escaped(secret);
    char *plain = escaped_value == NULL ? NULL : replaced(text, secret->valuestring, secret->string);
    char *hidden = plain == NULL ? NULL : replaced(plain, escaped_value, secret->string);
    if (escaped_value != NULL) {
        spisor_overwrite(escaped_value, strlen(escaped_value));
    }
    cJSON_free(escaped_value);
    spisor_memory_release(plain);
    spisor_memory_release(text);
    return hidden;
}

char *runtime_text_without(const char *text, const cJSON *secrets) {
    char *hidden = spisor_copy_text(text);
    const cJSON *secret;
    cJSON_ArrayForEach(secret, secrets) {
        if (hidden != NULL && cJSON_IsString(secret) &&
            strlen(secret->valuestring) >= RUNTIME_SHORTEST_HIDDEN_SECRET) {
            hidden = hide(hidden, secret);
        }
    }
    return hidden;
}

void runtime_hold_secrets(cJSON *secrets) {
    runtime_forget_held_secrets();
    held_secrets = secrets;
}

void runtime_free_secrets(cJSON *secrets) {
    cJSON *secret;
    cJSON_ArrayForEach(secret, secrets) {
        if (cJSON_IsString(secret)) {
            spisor_overwrite(secret->valuestring, strlen(secret->valuestring));
        }
    }
    cJSON_Delete(secrets);
}

void runtime_forget_held_secrets(void) {
    runtime_free_secrets(held_secrets);
    held_secrets = NULL;
}

char *runtime_text_without_held_secrets(const char *text) {
    return runtime_text_without(text, held_secrets);
}
