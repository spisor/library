#include "said_lines.h"

#include <stdio.h>
#include <string.h>

#include "cli/output.h"
#include "json_members.h"
#include "spisor/allocation.h"

static void write_line(const char *line) {
    cli_write(1, line);
    cli_write(1, "\n");
}

static void write_counted(const char *format, double count) {
    char line[96];
    snprintf(line, sizeof line, format, count);
    write_line(line);
}

static void write_repeats(program_said *said) {
    if (said->unwritten > 0) {
        write_counted("(the last line was said %.0f times more)", said->unwritten);
        said->unwritten = 0;
    }
}

static cJSON *last_of(const program_said *said) {
    return said->kept->child == NULL ? NULL : said->kept->child->prev;
}

/** Counts text when it is what was said last; whether it is. */
static int is_said_again(program_said *said, const char *text) {
    cJSON *last = last_of(said);
    const char *before = runtime_json_text(last, "text");
    if (before == NULL || strcmp(before, text) != 0) {
        return 0;
    }
    cJSON *times = cJSON_GetObjectItemCaseSensitive(last, "times");
    cJSON_SetNumberValue(times, times->valuedouble + 1);
    said->unwritten++;
    return 1;
}

static void keep(program_said *said, const char *text) {
    cJSON *line = cJSON_CreateObject();
    int is_made = line != NULL && cJSON_AddNumberToObject(line, "times", 1) != NULL &&
                  cJSON_AddStringToObject(line, "text", text) != NULL && cJSON_AddItemToArray(said->kept, line);
    if (!is_made) {
        cJSON_Delete(line);
    } else if (!said->keeps_all && cJSON_GetArraySize(said->kept) > PROGRAM_KEPT_LINES) {
        cJSON_DeleteItemFromArray(said->kept, 0);
        said->dropped++;
    }
}

int program_start_saying(program_said *said, int keeps_all) {
    *said = (program_said){.mutex = SPISOR_MUTEX_INIT, .kept = cJSON_CreateArray(), .keeps_all = keeps_all};
    return said->kept != NULL;
}

void program_say_line(program_said *said, const char *text) {
    char *line = cli_printable(text);
    if (line == NULL) {
        return;
    }
    spisor_mutex_lock(&said->mutex);
    if (!is_said_again(said, line)) {
        write_repeats(said);
        write_line(line);
        keep(said, line);
    }
    spisor_mutex_unlock(&said->mutex);
    spisor_memory_release(line);
}

/** line as it is read, freed; NULL when memory runs out. */
static char *shown_line(const cJSON *line) {
    double times = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(line, "times"));
    char count[48] = "";
    if (times > 1) {
        snprintf(count, sizeof count, " (said %.0f times)", times);
    }
    const char *parts[2] = {runtime_json_text(line, "text"), count};
    return spisor_joined_text(parts, 2);
}

void program_say_lines_again(program_said *said) {
    const cJSON *line;
    spisor_mutex_lock(&said->mutex);
    if (said->dropped > 0) {
        write_counted("(%.0f earlier lines are not repeated)", said->dropped);
    }
    cJSON_ArrayForEach(line, said->kept) {
        char *shown = shown_line(line);
        write_line(shown == NULL ? runtime_json_text(line, "text") : shown);
        spisor_memory_release(shown);
    }
    said->unwritten = 0;
    spisor_mutex_unlock(&said->mutex);
}

cJSON *program_said_lines(program_said *said) {
    cJSON *lines = cJSON_CreateArray();
    const cJSON *line;
    int is_whole = lines != NULL;
    spisor_mutex_lock(&said->mutex);
    cJSON_ArrayForEach(line, said->kept) {
        char *shown = is_whole ? shown_line(line) : NULL;
        cJSON *item = shown == NULL ? NULL : cJSON_CreateString(shown);
        is_whole = item != NULL && cJSON_AddItemToArray(lines, item);
        spisor_memory_release(shown);
    }
    spisor_mutex_unlock(&said->mutex);
    if (!is_whole) {
        cJSON_Delete(lines);
        lines = NULL;
    }
    return lines;
}

void program_end_saying(program_said *said) {
    if (said->kept != NULL) {
        write_repeats(said);
    }
    cJSON_Delete(said->kept);
    said->kept = NULL;
}
