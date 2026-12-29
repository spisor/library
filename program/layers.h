#ifndef PROGRAM_LAYERS_H
#define PROGRAM_LAYERS_H

#include "program/program.h"
#include "runtime/layers.h"

/**
 * @file
 * The layers of one session, the processes the user's plugins run in, for the program of a loader, through runtime's
 * `layers.0`. One thread opens, looks and closes, and a process has one session at a time: a second is refused. A function
 * that answers 0 has set *refusal, a {message, fix} for the user, or left it NULL when memory ran out.
 */

/**
 * The start of an application by `loader`, the id the program is registered under, with `command`, what the user typed,
 * which a refusal names. `environment` is an object of strings, the program's own as it got it; `is_kept` is 1 for an
 * application the program did not start.
 */
typedef struct spisor_program_layers_launch {
    const char *loader;
    const char *command;
    const cJSON *environment;
    int is_kept;
} spisor_program_layers_launch;

typedef struct spisor_program_layers spisor_program_layers;

typedef enum spisor_program_layers_outcome {
    SPISOR_PROGRAM_LAYERS_FAILED,
    SPISOR_PROGRAM_LAYERS_FORMED,
    SPISOR_PROGRAM_LAYERS_STOPPED
} spisor_program_layers_outcome;

/**
 * Opens the session of launch, or joins the one of another window, and promises what the service's `open` does: its front
 * door serves or is known to be missing, and any other plugin may still come or go, which spisor_program_layers_look tells.
 * `caller` is copied, its `context` has to outlive the session. FORMED comes with *layers for
 * spisor_program_layers_close; with the other two this process holds none. FAILED leaves *refusal as a function that
 * answers 0 does, STOPPED, for `asks_to_stop`, leaves it NULL.
 */
spisor_program_layers_outcome spisor_program_layers_open(spisor_program *program,
                                                         const spisor_program_layers_launch *launch,
                                                         const runtime_layers_caller *caller,
                                                         spisor_program_layers **layers, cJSON **refusal);

/**
 * The front door as the session found it when it opened, borrowed from layers.
 *
 * For a loader whose front door runs inside its application, as its registration's `servesInside` says, `is_missing` is 1
 * whenever no plugin of another language runs, also when all is well: spisor_program_layers_look tells whether it is
 * enabled.
 */
const runtime_layers_front_door *spisor_program_layers_door(const spisor_program_layers *layers);

/**
 * Has the layers last as long as the process pid too, however this program ends. A refusal goes to `say`, on this thread, but
 * for a process that has ended by now, which needs none of them.
 */
void spisor_program_layers_hold_for(spisor_program_layers *layers, int64_t pid);

/**
 * How the session stands now, in *looked for spisor_program_layers_release_look whatever comes back. A refusal is not told,
 * since the next look may answer.
 */
int spisor_program_layers_look(spisor_program_layers *layers, runtime_layers_look_answer *looked);

void spisor_program_layers_release_look(spisor_program_layers *layers, runtime_layers_look_answer *looked);

/** Whether plugin offers capability, or may, since what it offers is not known. */
int spisor_program_layers_may_offer(const runtime_layers_plugin *plugin, const char *capability);

/**
 * Gives the layers back and waits for each that nobody else holds to leave, until the caller asks to stop: one that still
 * saves then ends in its own time. Frees layers; nothing for NULL.
 */
void spisor_program_layers_close(spisor_program_layers *layers);

/** An environment and the variables in it that a launch around this one left otherwise than the user had them. */
typedef struct spisor_program_users_environment {
    cJSON *variables;
    /** Their names, an array of texts: that launch noted nothing else of them, since they may hold a secret. */
    cJSON *kept;
    /** Whether that launch's note cannot be read, so that every variable is as it left it. The user is told once. */
    int is_note_unreadable;
} spisor_program_users_environment;

/**
 * Has *users hold the environment of launch as the user has it, for spisor_program_free_users_environment whatever comes
 * back: each variable the note of a launch around this one tells of (spisor_program_add_launch_note) that still holds what
 * that set is as it was before, or gone where the user had none. What spisor_program_add_launch_note needs of that note
 * stays in it.
 */
int spisor_program_find_users_environment(spisor_program *program, const spisor_program_layers_launch *launch,
                                          spisor_program_users_environment *users, cJSON **refusal);

void spisor_program_free_users_environment(spisor_program_users_environment *users);

/**
 * Adds to environment, which the application of launch gets, the note a launch inside it goes by: every variable that
 * differs in it from users, the user's own, with both values, but of one in secrets, an array of names, the name alone.
 * EVERY PROGRAM IN THE SESSION CAN READ THE NOTE.
 */
int spisor_program_add_launch_note(spisor_program *program, const spisor_program_layers_launch *launch, cJSON *environment,
                                   const cJSON *users, const cJSON *secrets, cJSON **refusal);

/** Whether the variable called name is that note. */
int spisor_program_is_launch_note(const char *name);

#endif
