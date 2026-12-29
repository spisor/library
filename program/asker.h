#ifndef PROGRAM_ASKER_H
#define PROGRAM_ASKER_H

#include <stdint.h>

#include "cJSON.h"
#include "cli/quiet_run.h"

/**
 * @file
 * How a page asks an application something: a command of its own, run on a thread while the page stands, and its answer
 * with the time it came. One spisor_program_asker is one place of a page and asks one thing at a time.
 */

/**
 * Where every command runs: the application's absolute path, its environment, an object of strings, and its folder,
 * each of the last two NULL for this process's own. `changed`
 * is told, with `context` and always on another thread than the one that asks, that an asker has something new; it must not
 * wait for that thread, and may be told until the asker is closed.
 */
typedef struct spisor_program_asked_place {
    const char *binary;
    const cJSON *environment;
    const char *directory;
    void *context;
    void (*changed)(void *context);
} spisor_program_asked_place;

/**
 * What a page asks: the words after the application's name, how long they may take, and what of the answer the page needs.
 * `read` answers it as plain JSON, freed by the asker, or NULL with *refusal set, NULL when memory ran out. It runs on
 * the asker's thread.
 */
typedef struct spisor_program_question {
    const char *const *words;
    unsigned timeout_milliseconds;
    cJSON *(*read)(const spisor_program_asked_place *place, const cli_quiet_answer *said, cJSON **refusal);
    /** Whether it changes something, so that one cut short may be done, not done or done in part. */
    int is_change;
    /**
     * Whether its command goes on by itself where it would be ended for being left, stopped or closed, since it may be
     * starting something other programs use by then. Its answer is dropped. One that takes too long while it is waited
     * for is ended still; one that hangs once it was let go is ended by nobody but the user. It holds no file, terminal
     * or lock of this program, and can go on writing, which nobody reads. Each that is let go runs beside the next, so
     * whoever asks the same again and again leaves it running instead. Not for a command whose service writes to the
     * streams it was given, as cli_quiet_run says of `may_be_left`.
     */
    int goes_on;
} spisor_program_question;

/** The way out where nobody knows what came of a change. */
#define SPISOR_PROGRAM_LOOK_AGAIN "look at the list again to see how it is now"

typedef enum spisor_program_answer_state {
    SPISOR_PROGRAM_NOT_ASKED,
    SPISOR_PROGRAM_ASKING,
    SPISOR_PROGRAM_ANSWERED,
    SPISOR_PROGRAM_ASKING_FAILED
} spisor_program_answer_state;

/**
 * What is known now. `value` is there only when it is the answer to the last question, with the time it came,
 * `answered_at`; `refusal`, a {message, fix}, only when that failed, and NULL too when memory ran out. While it is asked
 * again and after a failure the last value there was stands in `earlier`, for a page that shows it as what it is, with
 * its time; of a change nothing does, since the next may be of something else. Times are milliseconds since 1970, 0 for none.
 */
typedef struct spisor_program_answer {
    spisor_program_answer_state state;
    int64_t asked_at;
    cJSON *value;
    int64_t answered_at;
    cJSON *refusal;
    cJSON *earlier;
    int64_t earlier_at;
} spisor_program_answer;

typedef struct spisor_program_asker spisor_program_asker;

/** An asker of question, both borrowed until it is closed; NULL when memory runs out. */
spisor_program_asker *spisor_program_open_asker(const spisor_program_asked_place *place,
                                                const spisor_program_question *question);

/**
 * Asks, with `more`, an array of strings or NULL, after the question's words: 1 when it is asked now, or has failed at once,
 * which the state then tells and `changed` does not; 0 when it is still being asked and nothing changed. Asking, waiting,
 * leaving, stopping and closing are one thread's.
 */
int spisor_program_ask(spisor_program_asker *asker, const cJSON *more);

/** Copies what is known now, from any thread, for spisor_program_free_answer; 0 with nothing to free without memory. */
int spisor_program_look_at_answer(spisor_program_asker *asker, spisor_program_answer *answer);

void spisor_program_free_answer(spisor_program_answer *answer);

/**
 * For a page that is left: ends the command of a question, with all it started, before this returns, or lets one go that
 * goes on; then it is as if it had not been asked. A change is still waited for beside it.
 */
void spisor_program_leave_asker(spisor_program_asker *asker);

/**
 * Waits up to `milliseconds` for a command that runs: 1 once none does. For a program that is closed while a change runs,
 * which waits a while, says what still runs and then stops it.
 */
int spisor_program_wait_for_asker(spisor_program_asker *asker, unsigned milliseconds);

/**
 * spisor_program_leave_asker, that also ends a change; one that had not said what came of it has then failed with
 * SPISOR_PROGRAM_LOOK_AGAIN.
 */
void spisor_program_stop_asker(spisor_program_asker *asker);

/** spisor_program_stop_asker, and frees the asker; nothing for NULL. */
void spisor_program_close_asker(spisor_program_asker *asker);

#endif
