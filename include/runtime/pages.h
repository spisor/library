#ifndef RUNTIME_PAGES_H
#define RUNTIME_PAGES_H

/**
 * @file
 * The pages about plugins that a program shows in its terminal: which plugins are there, and what one of them can be set
 * to and asked to do. They are made with a `terminal_writer` the program hands in, and the program passes on to them what
 * the terminal tells it of their pages.
 *
 * Every page's name begins with the program's `prefix`. Behind it stands `plugins` for the page of all plugins, or
 * `plugin/<id>` for one of them; the program may open either, and every other name is the service's own. A page is passed
 * on by its whole name, so a program's own table hands each call on unchanged when the name begins with the prefix.
 *
 * A program that asks a yes or no question on a page of its own has it told here too, so that every one looks alike:
 * `ask`, then whatever else the page is to say, then `offer_answers`, and in `chosen` `read_answer`. These three need no
 * `open`.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/definition.h"
#include "runtime/environment.h"
#include "spisor/status.h"
#include "terminal/pages.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The pages one `open` made, until `close`. */
typedef struct runtime_pages_handle runtime_pages_handle;

/**
 * Where the pages are drawn and whose plugins they show: `writer` the terminal's own, `prefix` what the pages' names begin
 * with, the empty text for nothing, `environment` the program's whole environment, which names the places and is what an
 * action runs with, and `host_id` the registered host whose plugins these are. First shape ends at `host_id`.
 */
typedef struct runtime_pages_open_argument {
    uint32_t size;
    const terminal_writer *writer;
    const char *prefix;
    const runtime_variable *environment;
    size_t environment_count;
    const char *host_id;
} runtime_pages_open_argument;

/**
 * A paragraph below a question, `role` a terminal_role. An element of an array whose elements all have the same `size`, that
 * of the caller's own runtime_pages_note, by which the next one is found. First shape ends at `role`.
 */
typedef struct runtime_pages_note {
    uint32_t size;
    const char *text;
    uint32_t role;
} runtime_pages_note;

/**
 * What a page asks: `title` its title, NULL for "Are you sure?", `question` what a yes would do, `role` the
 * terminal_role it is said in, and `notes` what else to know before the answer. First shape ends at `note_count`.
 */
typedef struct runtime_pages_question {
    uint32_t size;
    const char *title;
    const char *question;
    uint32_t role;
    const runtime_pages_note *notes;
    size_t note_count;
} runtime_pages_question;

/** What a key pressed on a page that asks stands for. */
typedef enum runtime_pages_answer {
    RUNTIME_PAGES_ANSWER_NONE = 0,
    RUNTIME_PAGES_ANSWER_NO = 1,
    RUNTIME_PAGES_ANSWER_YES = 2
} runtime_pages_answer;

/**
 * The pages about plugins, and the parts of a page that asks yes or no. A page that is drawn starts no program and fetches nothing: only what the user chose does, on a
 * thread of the service. A plugin is switched on or installed only after the user saw what it wants to access. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct runtime_pages_definition {
    uint32_t size;
    void *context;
    /**
     * Makes the pages. `writer` has to work until `close` returned, and everything else is copied. The first page told also
     * says what earlier pages of the host had left to tell when they were closed.
     *
     * @param pages what close is given.
     * @param program the table the program passes its calls on to, which lives until `close`.
     * @return OK; MALFORMED for an argument without a whole writer, a prefix, a usable environment or a usable host id;
     * REFUSED when the environment names no places; OUT_OF_MEMORY. A host that is not registered is said on the pages.
     */
    spisor_status (*open)(void *context, const runtime_pages_open_argument *argument, runtime_pages_handle **pages,
                          const terminal_program **program, spisor_refusal *refusal);
    /**
     * Stops every action still running, with all it started, and every plugin still loading, of which nothing is left. Waits
     * until each ended, and until an install that has begun to put a plugin in use is through, and frees the pages. For what
     * another program holds locked it waits five seconds at most in all, a save or a switch that needs longer being given
     * up, and an action it stopped as long for what that has to take back. What went wrong and no page told yet, such a
     * save or switch and what an action could not take back among it, is kept in the host's own folder of the state for
     * the pages opened next, and lost when that folder cannot be written. Called before the terminal is closed, and on no
     * thread that is inside a call of `program`.
     */
    void (*close)(void *context, runtime_pages_handle *pages);
    /**
     * Tells the title, the question and its notes. Called while the page is told, as `writer` demands.
     *
     * @return OK, or MALFORMED for no writer or for a question or a note without a text or short of its shape, with
     * nothing told.
     */
    spisor_status (*ask)(void *context, const terminal_writer *writer, const runtime_pages_question *question,
                         spisor_refusal *refusal);
    /**
     * Tells the two rows that answer, the harmless one first, so that Enter pressed too early does nothing: "No, " with
     * `no` and "Yes, " with `yes` behind it, each what is done then, such as "leave it" and "install it". Their ids are
     * `no` and `yes`, which no other row of the page may have. Called while the page is told, after `ask`.
     *
     * @return OK, MALFORMED for a text or a writer that is missing, or OUT_OF_MEMORY, both with nothing told.
     */
    spisor_status (*offer_answers)(void *context, const terminal_writer *writer, const char *no, const char *yes,
                                   spisor_refusal *refusal);
    /**
     * What `chosen` was told on a page that asks. Leaving the page is the caller's, with `back`, and Esc is no answer.
     *
     * @param answer a runtime_pages_answer: NONE for any other row or key.
     * @return OK, or MALFORMED for a text or an answer that is missing.
     */
    spisor_status (*read_answer)(void *context, const char *row, const char *key, uint32_t *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_pages_definition;

/** The static runtime_pages_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_pages_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
