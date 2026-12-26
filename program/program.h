#ifndef PROGRAM_PROGRAM_H
#define PROGRAM_PROGRAM_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "runtime/changes.h"

/**
 * @file
 * The frame of a native host, a program an install stores in `<cache>/bundles/<id>/<version>/<platform>/` and starts
 * (CONTENT.md, "A native host"). It keeps a sweep and an install away from what the program runs, opens the libraries
 * its host.json names, and registers it. A refusal is a {message, fix} for the user, freed by the caller, and NULL when
 * memory ran out.
 */

/** A program that is open. Its calls come from one thread, but for spisor_program_say. */
typedef struct spisor_program spisor_program;

/**
 * What the program registers: its `home`, the absolute folder of its settings; whether it is of no use without its
 * commands; and its whole entry in the application, as changes' settle takes it: `root`, the absolute folder that
 * belongs to the entry alone, NULL for none, and its `change_count` `changes`.
 */
typedef struct spisor_program_registration {
    const char *home;
    int requires_command;
    const char *root;
    const runtime_settled_change *changes;
    size_t change_count;
} spisor_program_registration;

/**
 * Opens the program that runs, given what followed its name on the command line: 1, *program then closed with
 * spisor_program_close; 0 with *refusal set.
 *
 * It is recorded as running before it reads what is in use, and its libraries before the first of them is loaded, so
 * nothing removes a file it runs from. One that an update overtook meanwhile is refused with "start it again".
 *
 * With `register` as the first argument it is an install that starts it, which hands over `--result <file>`,
 * `--portable <folder>`, `--state <folder>` and `--cache <folder>`. The program then goes by these folders alone, and
 * without one of them it is refused: the folders of the machine may be another installation. A refusal is written to
 * the result too.
 */
int spisor_program_open(spisor_program **program, int count, char **arguments, cJSON **refusal);

/** Whether an install started the program to register itself, so that it does that and nothing else. */
int spisor_program_is_registering(const spisor_program *program);

/** The host.json of the program, checked; the program's own. */
const cJSON *spisor_program_manifest(const spisor_program *program);

/** The folder the program lies in, beside the files staged with it; the program's own. */
const char *spisor_program_folder(const spisor_program *program);

/**
 * The environment the program was started in, an object of strings. Where an install handed over its folders it names
 * those, so places' resolve answers the ones the program goes by; the program's own.
 */
const cJSON *spisor_program_environment(const spisor_program *program);

/**
 * Writes text as a line to standard error, with whatever could command a terminal made visible, and keeps it. Any
 * thread may call it.
 */
void spisor_program_say(spisor_program *program, const char *text);

/** Writes every line said so far again, for a program whose application drew over them. */
void spisor_program_say_again(spisor_program *program);

/**
 * The table of the service id at revision, from the libraries the host.json lists; it lives until the program is closed.
 * NULL with *refusal set when none of them offers it.
 */
const void *spisor_program_service(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal);

/**
 * The table of the service id at revision from the library that draws, which is loaded at the first call: the one the
 * host.json names as `pages`, or the one the user chose in its place. NULL without a refusal when they chose none.
 */
const void *spisor_program_pages(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal);

/**
 * Registers the program and its commands and makes its entry what the registration says: 1 with *answer, freed by the
 * caller, set to {home, commands, refusedCommands, entry: {written, left: [{path, reason, fix}]}}; 0 with *refusal set.
 * Either is written to the result when an install asked for it. NULL for answer drops it.
 */
int spisor_program_register(spisor_program *program, const spisor_program_registration *registration, cJSON **answer,
                            cJSON **refusal);

/**
 * spisor_program_register when the last install did not come to it, and nothing otherwise; 1 also when that was refused
 * but this version is registered, which is said, since the program can go on.
 */
int spisor_program_finish_registration(spisor_program *program, const spisor_program_registration *registration,
                                       cJSON **refusal);

/**
 * Answers the install that the application is not there, which counts as done until the next install; 0 with *refusal
 * set when that could not be written.
 */
int spisor_program_report_missing(spisor_program *program, const char *message, const char *fix, cJSON **refusal);

/**
 * Runs an action of one of the program's plugins in this terminal, given what stands after the word for it on the
 * command line, `<plugin> <action> [--input name=value]... [--allow <change>]`; the exit code. It asks for each secret
 * the action takes, which is never shown, and before a plugin may reach something new. The result goes to standard
 * output, and why it failed to standard error.
 */
int spisor_program_action(spisor_program *program, int count, char **arguments);

/** Unloads the libraries and takes the record of the run away; NULL does nothing. */
void spisor_program_close(spisor_program *program);

#endif
