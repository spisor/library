#ifndef PROGRAM_PROGRAM_H
#define PROGRAM_PROGRAM_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "program/environment.h"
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

/** The version of the program that runs, the one its services are asked for; the program's own. */
const char *spisor_program_version(const spisor_program *program);

/**
 * The environment the program was started in, an object of strings. Where an install handed over its folders it names
 * those, so places' resolve answers the ones the program goes by; the program's own.
 */
const cJSON *spisor_program_environment(const spisor_program *program);

/** The folder of the installs' records, where `entries/<id>` is for what an entry keeps; the program's own. */
const char *spisor_program_state(const spisor_program *program);

/** The folder of the installed versions, whose files "program/cache_files.h" names; the program's own. */
const char *spisor_program_cache(const spisor_program *program);

/**
 * Writes text to standard error as a line, and fix, what the user can do about it, as another, NULL for nothing, with
 * whatever could command a terminal made visible, and keeps the two as one entry. An entry that equals the one before is
 * counted, and written with its count beside it each time that doubled, so who reads along sees that it grew and a warning
 * a second makes 17 lines a day. One that comes back after another is written as new. Any thread may call it.
 *
 * @implNote A program that runs for days keeps the last 64 entries, or it would grow for as long as something warns. One an
 * install has register itself keeps each, since the install reports them all.
 */
void spisor_program_say(spisor_program *program, const char *text, const char *fix);

/**
 * spisor_program_say of an entry that is over once it was read, as that a wait goes on: spisor_program_say_again leaves it
 * out. Any thread may call it.
 */
void spisor_program_say_passing(spisor_program *program, const char *text, const char *fix);

/**
 * Writes the entries said so far again, each once with how often it was said beside its text, for a program whose
 * application drew over them. Of more than 64 the last 64, after a line with how many are left out; a refusal is never one
 * of them, so none is lost by it.
 */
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
 *
 * A refusal an install gets says what became of the registration: the program's first is taken back, unless the program
 * also runs elsewhere, and any other stays.
 */
int spisor_program_register(spisor_program *program, const spisor_program_registration *registration, cJSON **answer,
                            cJSON **refusal);

/**
 * spisor_program_register when the last install did not come to it, and nothing otherwise. It says which command names
 * another program holds, and which files of the entry it left as the user had changed them. 1 also when it was refused
 * but this version is registered, which is said too, since the program can go on.
 */
int spisor_program_finish_registration(spisor_program *program, const spisor_program_registration *registration,
                                       cJSON **refusal);

/**
 * Answers the install that started the program with refusal, NULL for memory that ran out, so that the install tells
 * the user its message and fix; a fix naming spisor-host then names an installed one by its path. Nothing for another
 * start or once the install has its answer, as after a refusal of the frame. refusal stays the caller's to print.
 */
void spisor_program_refuse(spisor_program *program, cJSON *refusal);

/** spisor_program_home over the program's environment, with whose refusal an install is answered. */
char *spisor_program_find_home(spisor_program *program, const spisor_program_home_place *places, size_t count,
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
