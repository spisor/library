#include "user_home.h"

#include <stdint.h>
#include <string.h>

#include "paths.h"

#if defined(_WIN32)
#include <windows.h>
#endif

/** One character of a name: its code point, or with `valid` 0 the byte that begins no UTF-8 sequence. */
typedef struct name_character {
    uint32_t code_point;
    int valid;
} name_character;

static char lowered(char letter) {
    return letter >= 'A' && letter <= 'Z' ? (char)(letter - 'A' + 'a') : letter;
}

int runtime_equal_ignoring_ascii_case(const char *left, const char *right) {
    while (*left != '\0' && lowered(*left) == lowered(*right)) {
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

static int is_continuation(unsigned char byte) {
    return (byte & 0xC0) == 0x80;
}

/** The bytes the UTF-8 sequence led by `lead` takes, 0 for a lead no sequence has, its second byte's range checked. */
static size_t sequence_length(unsigned char lead, unsigned char second) {
    if (lead < 0x80) {
        return 1;
    }
    if (lead >= 0xC2 && lead <= 0xDF) {
        return 2;
    }
    if (lead >= 0xE0 && lead <= 0xEF) {
        int overlong = lead == 0xE0 && second < 0xA0;
        int surrogate = lead == 0xED && second >= 0xA0;
        return overlong || surrogate ? 0 : 3;
    }
    if (lead >= 0xF0 && lead <= 0xF4) {
        int overlong = lead == 0xF0 && second < 0x90;
        int beyond = lead == 0xF4 && second >= 0x90;
        return overlong || beyond ? 0 : 4;
    }
    return 0;
}

/** The character `*text` begins with, `*text` moved past it. */
static name_character next_character(const char **text) {
    const unsigned char *bytes = (const unsigned char *)*text;
    size_t length = sequence_length(bytes[0], bytes[0] == 0 ? 0 : bytes[1]);
    name_character character = {bytes[0], length > 0};
    for (size_t index = 1; index < length && character.valid; index++) {
        character.valid = is_continuation(bytes[index]);
    }
    if (!character.valid || length == 1) {
        *text += 1;
        return character;
    }
    character.code_point = bytes[0] & (0xFFu >> (length + 1));
    for (size_t index = 1; index < length; index++) {
        character.code_point = (character.code_point << 6) | (bytes[index] & 0x3Fu);
    }
    *text += length;
    return character;
}

/**
 * Whether two code points name one character of a Windows variable name.
 *
 * @implNote Windows upper-cases each UTF-16 unit by its own table, which CompareStringOrdinal applies; a code point
 * above the BMP is two surrogates no table maps. Off Windows, where only a test reads a Windows environment, ASCII
 * letters alone are folded.
 */
static int is_same_windows_character(uint32_t left, uint32_t right) {
    if (left == right) {
        return 1;
    }
    if (left > 0xFFFF || right > 0xFFFF) {
        return 0;
    }
#if defined(_WIN32)
    WCHAR left_unit = (WCHAR)left;
    WCHAR right_unit = (WCHAR)right;
    return CompareStringOrdinal(&left_unit, 1, &right_unit, 1, TRUE) == CSTR_EQUAL;
#else
    return left < 0x80 && right < 0x80 && lowered((char)left) == lowered((char)right);
#endif
}

static int is_same_character(name_character left, name_character right) {
    if (!left.valid || !right.valid) {
        return left.valid == right.valid && left.code_point == right.code_point;
    }
    return is_same_windows_character(left.code_point, right.code_point);
}

static int windows_names_match(const char *left, const char *right) {
    while (*left != '\0' && *right != '\0') {
        if (!is_same_character(next_character(&left), next_character(&right))) {
            return 0;
        }
    }
    return *left == '\0' && *right == '\0';
}

int runtime_environment_names_match(int windows, const char *left, const char *right) {
    return windows ? windows_names_match(left, right) : strcmp(left, right) == 0;
}

const char *runtime_environment_variable(const cJSON *environment, const char *name, int windows) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, environment) {
        if (runtime_environment_names_match(windows, entry->string, name)) {
            return cJSON_IsString(entry) ? entry->valuestring : NULL;
        }
    }
    return NULL;
}

int runtime_environment_asks_no_color(const cJSON *environment) {
    const char *value = runtime_environment_text(environment, "NO_COLOR");
    return value != NULL && value[0] != '\0';
}

const char *runtime_environment_text(const cJSON *environment, const char *name) {
    return cJSON_IsObject(environment) ? runtime_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS)
                                       : NULL;
}

const char *runtime_user_home_of(const cJSON *environment) {
    const char *home = RUNTIME_HOST_IS_WINDOWS ? runtime_environment_text(environment, RUNTIME_USER_PROFILE_VARIABLE) : NULL;
    home = home == NULL ? runtime_environment_text(environment, RUNTIME_HOME_VARIABLE) : home;
    return home == NULL || home[0] == '\0' ? NULL : home;
}
