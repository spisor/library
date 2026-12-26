#ifndef RUNTIME_INSTALL_FINISH_H
#define RUNTIME_INSTALL_FINISH_H

#include "cJSON.h"
#include "install_run.h"

/**
 * @file
 * What an install does once its set is in use, from what the set itself keeps as unfinished.h says, so that whatever
 * starts next finishes an install that was stopped there. Every step is one a repeat finds done. The commands and
 * entries of the set before keep working until theirs is replaced.
 */

/**
 * Who finishes. A native host's own registration is its program's, which a command of spisor-host starts; a layer
 * starts beside or below such a program, so it never does.
 */
typedef enum runtime_finish_scope {
    /** Everything: what a command of spisor-host and an install do. */
    RUNTIME_FINISH_EVERYTHING,
    /** Everything but the native hosts: what a starting layer does. */
    RUNTIME_FINISH_SHARED_STEPS
} runtime_finish_scope;

/** The hosts' rows one finish did, as runtime_take_out_done takes them, and whether anything in scope was refused. */
typedef struct runtime_finished {
    cJSON *done;
    int is_refused;
} runtime_finished;

/**
 * Does what of unfinished lies in scope for run->draft, the set in use, reporting what was refused. The parts that
 * are no host's are done under the registry lock, from what the set in use keeps by then, and taken out of it at
 * once. 0 when memory runs out, *finished then holding nothing; its `done` is freed otherwise by the caller.
 */
int runtime_finish_steps(runtime_install_run *run, const cJSON *unfinished, runtime_finish_scope scope,
                         runtime_finished *finished);

/**
 * Takes done, which was done for run->draft, out of what the set in use keeps by now, as runtime_take_out_done says; 0
 * with *refusal set, or with it NULL when memory runs out.
 */
int runtime_settle_done(const runtime_install_run *run, const cJSON *done, cJSON **refusal);

/**
 * Puts a missing starter back and finishes in scope the install the set in use keeps unfinished, asked by everything
 * that starts: 1 when nothing in scope was refused; 0 with *refusal the first thing refused, which the next start tries
 * again, or with it NULL when memory runs out. *hosts, unless NULL, is the report's rows of the hosts it registered,
 * freed by the caller, or NULL for none.
 */
int runtime_finish_install(const cJSON *places, const cJSON *environment, runtime_finish_scope scope,
                           cJSON **hosts, cJSON **refusal);

#endif
