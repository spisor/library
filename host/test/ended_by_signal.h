#ifndef HOST_TEST_ENDED_BY_SIGNAL_H
#define HOST_TEST_ENDED_BY_SIGNAL_H

/**
 * @file
 * What a test says of a program that a signal ended although no test sent it: a SIGKILL leaves no other word, and one
 * that is met once in hundreds of runs has to explain itself then.
 */

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "directory_tree.h"
#include "file_times.h"
#include "process_alive.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "cJSON.h"

/** What a shell and a launch answer for a program a signal ended, beyond the signal. */
#define SIGNAL_ANSWER 128
#define LAST_ANSWERED_SIGNAL 64
/** How long before a program's start the system's words may matter, and the longest span they are asked of. */
#define SYSTEM_WORDS_MARGIN 5
#define SYSTEM_WORDS_SPAN 300
/** A minute at most, by an alarm that outlives the exec: a mac has no timeout command. */
#define SYSTEM_WORDS_COMMAND                                                                                          \
    "/usr/bin/perl -e 'alarm 60; exec @ARGV' /usr/bin/log show --style compact --last %ds --predicate '(process == "   \
    "\"kernel\" OR process == \"amfid\") AND (eventMessage CONTAINS[c] \"kill\" OR eventMessage CONTAINS[c] "          \
    "\"memorystatus\" OR eventMessage CONTAINS[c] \"signature\" OR eventMessage CONTAINS[c] \"exec\")' 2>&1 | "       \
    "tail -n 80"

/** A program a test started, as it ended: the state folder of its world is NULL for one of none. */
typedef struct ended_program {
    long pid;
    double started;
    const char *state;
    int status;
} ended_program;

/** Where it is told, NULL for the standard error output. */
static FILE *ended_told_to = NULL;

/** The signal a program or the one it ran ended by, 0 for none and for those tests end programs with. */
static inline int unasked_signal(int status) {
    int answer = WIFEXITED(status) ? WEXITSTATUS(status) - SIGNAL_ANSWER : 0;
    int number = WIFSIGNALED(status) ? WTERMSIG(status) : answer;
    return number > 0 && number <= LAST_ANSWERED_SIGNAL && number != SIGINT && number != SIGTERM ? number : 0;
}

static inline void tell_process(FILE *to, const char *what, const cJSON *pid) {
    if (cJSON_IsNumber(pid)) {
        fprintf(to, " %s %.0f %s", what, pid->valuedouble, runtime_process_is_alive(pid->valuedouble) ? "lives" : "is gone");
    }
}

static inline void tell_record(FILE *to, const char *folder, const char *name) {
    char path[4096];
    size_t length = 0;
    snprintf(path, sizeof path, "%s/%s", folder, name);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    cJSON *record = bytes == NULL ? NULL : cJSON_ParseWithLength((const char *)bytes, length);
    const cJSON *holder;
    fprintf(to, "  %s:", name);
    tell_process(to, "process", cJSON_GetObjectItemCaseSensitive(record, "pid"));
    cJSON_ArrayForEach(holder, cJSON_GetObjectItemCaseSensitive(record, "holders")) {
        tell_process(to, "holder", cJSON_IsObject(holder) ? cJSON_GetObjectItemCaseSensitive(holder, "pid") : holder);
    }
    fprintf(to, "\n");
    cJSON_Delete(record);
    spisor_memory_release(bytes);
}

static inline void tell_world(FILE *to, const char *state) {
    char folder[2048];
    runtime_directory_listing listing;
    snprintf(folder, sizeof folder, "%s/processes", state);
    if (runtime_list_directory(folder, &listing) != SPISOR_OK) {
        return;
    }
    for (size_t index = 0; index < listing.count; index++) {
        const char *ending = strrchr(listing.entries[index].name, '.');
        if (!listing.entries[index].is_directory && ending != NULL && strcmp(ending, ".json") == 0) {
            tell_record(to, folder, listing.entries[index].name);
        }
    }
    runtime_free_directory_listing(&listing);
}

/** The system's words since shortly before a program of that age started. */
static inline void tell_system_words(FILE *to, double age) {
#if defined(__APPLE__)
    char line[1024];
    char command[1024];
    double span = age / 1000 + SYSTEM_WORDS_MARGIN;
    int seconds = span < SYSTEM_WORDS_SPAN ? (int)span + 1 : SYSTEM_WORDS_SPAN;
    snprintf(command, sizeof command, SYSTEM_WORDS_COMMAND, seconds);
    fprintf(to, "  the system said in the last %d seconds:\n", seconds);
    fflush(to);
    FILE *words = popen(command, "r");
    while (words != NULL && fgets(line, sizeof line, words) != NULL) {
        fprintf(to, "    %s", line);
    }
    if (words != NULL) {
        pclose(words);
    }
#else
    (void)to;
    (void)age;
#endif
}

/** Says which program an unasked signal ended, and what else of its world lives; nothing for any other end. */
static inline void tell_ended_by_signal(const ended_program *ended) {
    FILE *to = ended_told_to == NULL ? stderr : ended_told_to;
    int number = unasked_signal(ended->status);
    if (number == 0) {
        return;
    }
    double age = runtime_now_milliseconds() - ended->started;
    fprintf(to, "program %ld, noticed %.0f ms after %ld started it, %s signal %d\n", ended->pid, age, (long)getpid(),
            WIFSIGNALED(ended->status) ? "was itself ended by" : "answered that what it ran was ended by", number);
    if (ended->state != NULL) {
        tell_world(to, ended->state);
    }
    tell_system_words(to, age);
    fflush(to);
}

#endif
