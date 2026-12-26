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
 * The pages about plugins. A page that is drawn starts no program and fetches nothing: only what the user chose does, on a
 * thread of the service. A plugin is switched on or installed only after the user saw what it wants to access. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct runtime_pages_definition {
    uint32_t size;
    void *context;
    /**
     * Makes the pages. `writer` has to work until `close` returned, and everything else is copied.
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
     * up, and an action it stopped as long for what that has to take back. Called before the terminal is closed, and on no
     * thread that is inside a call of `program`.
     */
    void (*close)(void *context, runtime_pages_handle *pages);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_pages_definition;

/** The static runtime_pages_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_pages_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
