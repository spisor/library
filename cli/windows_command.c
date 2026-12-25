#include "cli/windows_command.h"
#include "allocation.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "text_builder.h"

#define SHELL_CHARACTERS "()[]%!^\"`<>&|;, *?"

int cli_needs_command_shell(const char *binary) {
    size_t length = strlen(binary);
    if (length < 4 || binary[length - 4] != '.') {
        return 1;
    }
    char extension[4] = {(char)tolower((unsigned char)binary[length - 3]), (char)tolower((unsigned char)binary[length - 2]),
                         (char)tolower((unsigned char)binary[length - 1]), 0};
    return strcmp(extension, "exe") != 0 && strcmp(extension, "com") != 0;
}

static const char *hazard_in(const char *argument) {
    return strpbrk(argument, "\r\n") != NULL ? "a line break"
           : strchr(argument, '"') != NULL   ? "a quote"
           : strchr(argument, '%') != NULL   ? "a percent sign"
           : strchr(argument, '!') != NULL   ? "an exclamation mark"
           : strchr(argument, '&') != NULL   ? "an ampersand"
           : strchr(argument, '|') != NULL   ? "a pipe character"
           : strpbrk(argument, "<>") != NULL ? "an angle bracket"
           : strchr(argument, '^') != NULL   ? "a caret"
                                             : NULL;
}

const char *cli_batch_hazard(const cJSON *arguments, int *position) {
    const cJSON *argument;
    *position = 0;
    cJSON_ArrayForEach(argument, arguments) {
        const char *hazard = cJSON_IsString(argument) ? hazard_in(argument->valuestring) : NULL;
        ++*position;
        if (hazard != NULL) {
            return hazard;
        }
    }
    return NULL;
}

static int add_shell_escaped(spisor_text *text, const char *value) {
    for (const char *character = value; *character != 0; character++) {
        if (strchr(SHELL_CHARACTERS, *character) != NULL && !spisor_text_add_character(text, '^')) {
            return 0;
        }
        if (!spisor_text_add_character(text, *character)) {
            return 0;
        }
    }
    return 1;
}

/** Adds count backslashes; 0 when memory runs out. */
static int add_backslashes(spisor_text *text, size_t count) {
    for (size_t added = 0; added < count; added++) {
        if (!spisor_text_add_character(text, '\\')) {
            return 0;
        }
    }
    return 1;
}

/**
 * value quoted as CommandLineToArgvW reads it back: a run of backslashes before a quote is doubled and the
 * quote escaped, and a run ending value is doubled, since the closing quote follows it.
 */
static char *quoted(const char *value) {
    spisor_text text;
    spisor_text_start(&text);
    int built = spisor_text_add_character(&text, '"');
    for (const char *at = value; built && *at != 0;) {
        size_t run = 0;
        while (at[run] == '\\') {
            run++;
        }
        if (at[run] == '"') {
            built = add_backslashes(&text, 2 * run + 1) && spisor_text_add_character(&text, '"');
            at += run + 1;
        } else if (at[run] == 0) {
            built = add_backslashes(&text, 2 * run);
            at += run;
        } else {
            built = add_backslashes(&text, run) && spisor_text_add_character(&text, at[run]);
            at += run + 1;
        }
    }
    if (!built || !spisor_text_add_character(&text, '"')) {
        spisor_text_discard(&text);
        return NULL;
    }
    return spisor_text_finish(&text);
}

static int add_argument(spisor_text *text, const char *value) {
    char *once = quoted(value);
    spisor_text escaped;
    spisor_text_start(&escaped);
    int built = once != NULL && add_shell_escaped(&escaped, once);
    char *escaped_once = built ? spisor_text_finish(&escaped) : NULL;
    if (!built) {
        spisor_text_discard(&escaped);
    }
    built = escaped_once != NULL && spisor_text_add_character(text, ' ') && add_shell_escaped(text, escaped_once);
    spisor_memory_release(escaped_once);
    spisor_memory_release(once);
    return built;
}

char *cli_command_shell_line(const char *binary, const cJSON *arguments) {
    spisor_text text;
    spisor_text_start(&text);
    int built = spisor_text_add_character(&text, '"') && add_shell_escaped(&text, binary);
    for (const cJSON *argument = arguments == NULL ? NULL : arguments->child; built && argument != NULL;
         argument = argument->next) {
        built = cJSON_IsString(argument) && add_argument(&text, argument->valuestring);
    }
    if (!built || !spisor_text_add_character(&text, '"')) {
        spisor_text_discard(&text);
        return NULL;
    }
    return spisor_text_finish(&text);
}
