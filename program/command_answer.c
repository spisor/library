#include "program/command_answer.h"

#include <stdio.h>
#include <string.h>

#include "cli/refusal.h"
#include "program/asker.h"
#include "spisor/allocation.h"
#include "spisor/json_file.h"

static cJSON *refuse(const char *command, const char *what, const char *detail) {
    const char *message[3] = {command, what, detail};
    const char *fix[3] = {"run `", command, "` in a terminal of its own to see all it says"};
    char *joined = spisor_joined_text(fix, 3);
    cJSON *refusal = joined == NULL ? NULL : cli_refusal(message, 3, joined);
    spisor_memory_release(joined);
    return refusal;
}

static int is_space(char character) {
    return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

/** The last line of text that is not blank, without the space around it, freed by the caller; NULL when memory runs out. */
static char *last_line(const char *text) {
    size_t end = strlen(text);
    while (end > 0 && is_space(text[end - 1])) {
        end--;
    }
    size_t start = end;
    while (start > 0 && text[start - 1] != '\n') {
        start--;
    }
    while (start < end && is_space(text[start])) {
        start++;
    }
    char *line = spisor_memory_allocate(end - start + 1);
    if (line != NULL) {
        memcpy(line, text + start, end - start);
        line[end - start] = '\0';
    }
    return line;
}

cJSON *spisor_program_said_failure(const cli_quiet_answer *answer, const char *command) {
    char code[32];
    char *line = last_line(answer->errors);
    snprintf(code, sizeof code, "%d", answer->exit_code);
    cJSON *refusal = line == NULL      ? NULL
                     : line[0] == '\0' ? refuse(command, " ended with ", code)
                                       : refuse(command, " failed: ", line);
    spisor_memory_release(line);
    return refusal;
}

/** @implNote An exit code tells nothing of the JSON: a command may end with 1 to answer no. */
static cJSON *parsed(const cli_quiet_answer *answer, const char *text, const char *command, cJSON **refusal) {
    spisor_json_file_state state;
    if (answer->is_output_cut) {
        *refusal = refuse(command, " said more than can be read", "");
        return NULL;
    }
    cJSON *value = spisor_parse_json_text((const uint8_t *)text, strlen(text), &state);
    if (value == NULL && state != SPISOR_JSON_FILE_OUT_OF_MEMORY) {
        *refusal = answer->exit_code != 0 ? spisor_program_said_failure(answer, command)
                                          : refuse(command, " did not answer with JSON", "");
    }
    return value;
}

cJSON *spisor_program_said_json(const cli_quiet_answer *answer, const char *command, cJSON **refusal) {
    return parsed(answer, answer->output, command, refusal);
}

cJSON *spisor_program_said_of_change(const cli_quiet_answer *answer, const char *command, cJSON **refusal) {
    char *line = last_line(answer->output);
    cJSON *why = NULL;
    cJSON *value = line == NULL ? NULL : parsed(answer, line, command, &why);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(why, "message"));
    if (message != NULL) {
        *refusal = cli_refusal(&message, 1, SPISOR_PROGRAM_LOOK_AGAIN);
    }
    cJSON_Delete(why);
    spisor_memory_release(line);
    return value;
}
