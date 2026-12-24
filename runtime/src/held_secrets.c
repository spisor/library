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

static int is_hidden(const cJSON *secret) {
    return cJSON_IsString(secret) && strlen(secret->valuestring) >= RUNTIME_SHORTEST_HIDDEN_SECRET;
}

/**
 * The longest secret of secrets that is hidden after previous was, NULL for the first: as long and further on, or
 * shorter. NULL once every one was.
 *
 * @implNote Longest first, since a secret that begins another would leave the other's end standing.
 */
static const cJSON *next_longest(const cJSON *secrets, const cJSON *previous) {
    size_t limit = previous == NULL ? 0 : strlen(previous->valuestring);
    const cJSON *longest = NULL;
    int passed = 0;
    const cJSON *secret;
    cJSON_ArrayForEach(secret, secrets) {
        size_t length = is_hidden(secret) ? strlen(secret->valuestring) : 0;
        int follows = previous == NULL || length < limit || (length == limit && passed);
        passed = passed || secret == previous;
        if (length > 0 && follows && (longest == NULL || length > strlen(longest->valuestring))) {
            longest = secret;
        }
    }
    return longest;
}

char *runtime_text_without(const char *text, const cJSON *secrets) {
    char *hidden = spisor_copy_text(text);
    const cJSON *secret = NULL;
    while (hidden != NULL && (secret = next_longest(secrets, secret)) != NULL) {
        hidden = hide(hidden, secret);
    }
    return hidden;
}

/** How many bytes at the start of text are the end of secret, 0 for none. */
static size_t end_at_start(const char *text, const char *secret) {
    for (const char *end = secret; *end != 0; end++) {
        if (strncmp(text, end, strlen(end)) == 0) {
            return strlen(end);
        }
    }
    return 0;
}

/** end_at_start of secret in the longer of its two forms, into *length; 0 when memory runs out. */
static int measure_end(const char *text, const cJSON *secret, size_t *length) {
    char *escaped_value = escaped(secret);
    if (escaped_value == NULL) {
        return 0;
    }
    size_t plain = end_at_start(text, secret->valuestring);
    size_t written = end_at_start(text, escaped_value);
    *length = plain > written ? plain : written;
    spisor_overwrite(escaped_value, strlen(escaped_value));
    cJSON_free(escaped_value);
    return 1;
}

char *runtime_cut_text_without(const char *text, const cJSON *secrets) {
    size_t cut = 0;
    const cJSON *secret;
    cJSON_ArrayForEach(secret, secrets) {
        size_t length = 0;
        if (is_hidden(secret) && !measure_end(text, secret, &length)) {
            return NULL;
        }
        cut = length > cut ? length : cut;
    }
    return runtime_text_without(text + cut, secrets);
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
