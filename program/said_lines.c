#include "said_lines.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cli/output.h"
#include "json_members.h"
#include "spisor/allocation.h"

static void write_entry(const char *text, const char *count, const char *fix) {
    cli_write(1, text);
    cli_write(1, count);
    if (fix != NULL) {
        cli_write(1, "\nfix: ");
        cli_write(1, fix);
    }
    cli_write(1, "\n");
}

static int is_same(const char *one, const char *other) {
    return one == NULL || other == NULL ? one == other : strcmp(one, other) == 0;
}

typedef char counted_text[48];

/** How often entry was said, as it stands beside its text; empty for once. */
static void count_of(const cJSON *entry, counted_text count) {
    double times = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(entry, "times"));
    count[0] = 0;
    if (times > 1) {
        snprintf(count, sizeof(counted_text), " (said %.0f times)", times);
    }
}

static int is_power_of_two(double times) {
    uint64_t whole = (uint64_t)times;
    return (whole & (whole - 1)) == 0;
}

/** Counts text and fix when they are what was said last, and writes each doubling of the count; whether they are. */
static int is_said_again(program_said *said, const char *text, const char *fix) {
    cJSON *last = said->kept->child == NULL ? NULL : said->kept->child->prev;
    if (last == NULL || !is_same(runtime_json_text(last, "text"), text) ||
        !is_same(runtime_json_text(last, "fix"), fix)) {
        return 0;
    }
    cJSON *times = cJSON_GetObjectItemCaseSensitive(last, "times");
    cJSON_SetNumberValue(times, times->valuedouble + 1);
    if (is_power_of_two(times->valuedouble)) {
        counted_text count;
        count_of(last, count);
        write_entry(text, count, fix);
    }
    return 1;
}

static void keep(program_said *said, const char *text, const char *fix) {
    cJSON *entry = cJSON_CreateObject();
    int is_made = entry != NULL && cJSON_AddNumberToObject(entry, "times", 1) != NULL &&
                  cJSON_AddStringToObject(entry, "text", text) != NULL &&
                  (fix == NULL || cJSON_AddStringToObject(entry, "fix", fix) != NULL) &&
                  cJSON_AddItemToArray(said->kept, entry);
    if (!is_made) {
        cJSON_Delete(entry);
    } else if (!said->keeps_all && cJSON_GetArraySize(said->kept) > PROGRAM_KEPT_ENTRIES) {
        cJSON_DeleteItemFromArray(said->kept, 0);
        said->dropped++;
    }
}

int program_start_saying(program_said *said, int keeps_all) {
    *said = (program_said){.mutex = SPISOR_MUTEX_INIT, .kept = cJSON_CreateArray(), .keeps_all = keeps_all};
    return said->kept != NULL;
}

void program_say_entry(program_said *said, const char *text, const char *fix) {
    char *line = cli_printable(text);
    char *way_out = line == NULL || fix == NULL ? NULL : cli_printable(fix);
    if (line != NULL) {
        spisor_mutex_lock(&said->mutex);
        if (!is_said_again(said, line, way_out)) {
            write_entry(line, "", way_out);
            keep(said, line, way_out);
        }
        spisor_mutex_unlock(&said->mutex);
    }
    spisor_memory_release(way_out);
    spisor_memory_release(line);
}

void program_say_passing_entry(program_said *said, const char *text, const char *fix) {
    char *line = cli_printable(text);
    char *way_out = line == NULL || fix == NULL ? NULL : cli_printable(fix);
    if (line != NULL) {
        spisor_mutex_lock(&said->mutex);
        write_entry(line, "", way_out);
        spisor_mutex_unlock(&said->mutex);
    }
    spisor_memory_release(way_out);
    spisor_memory_release(line);
}

void program_say_entries_again(program_said *said) {
    const cJSON *entry;
    counted_text count;
    spisor_mutex_lock(&said->mutex);
    if (said->dropped > 0) {
        char left_out[96];
        snprintf(left_out, sizeof left_out, "(%.0f earlier messages are not repeated)", said->dropped);
        write_entry(left_out, "", NULL);
    }
    cJSON_ArrayForEach(entry, said->kept) {
        count_of(entry, count);
        write_entry(runtime_json_text(entry, "text"), count, runtime_json_text(entry, "fix"));
    }
    spisor_mutex_unlock(&said->mutex);
}

/** Adds entry to entries as program_said_entries answers it; 0 when memory runs out. */
static int add_entry(cJSON *entries, const cJSON *entry) {
    counted_text count;
    count_of(entry, count);
    const char *parts[2] = {runtime_json_text(entry, "text"), count};
    const char *fix = runtime_json_text(entry, "fix");
    char *message = spisor_joined_text(parts, 2);
    cJSON *shown = cJSON_CreateObject();
    int is_added = message != NULL && shown != NULL && cJSON_AddStringToObject(shown, "message", message) != NULL &&
                   (fix == NULL || cJSON_AddStringToObject(shown, "fix", fix) != NULL) &&
                   cJSON_AddItemToArray(entries, shown);
    if (!is_added) {
        cJSON_Delete(shown);
    }
    spisor_memory_release(message);
    return is_added;
}

cJSON *program_said_entries(program_said *said) {
    cJSON *entries = cJSON_CreateArray();
    const cJSON *entry;
    int is_whole = entries != NULL;
    spisor_mutex_lock(&said->mutex);
    cJSON_ArrayForEach(entry, said->kept) {
        is_whole = is_whole && add_entry(entries, entry);
    }
    spisor_mutex_unlock(&said->mutex);
    if (!is_whole) {
        cJSON_Delete(entries);
        entries = NULL;
    }
    return entries;
}

void program_end_saying(program_said *said) {
    cJSON_Delete(said->kept);
    said->kept = NULL;
}
