#ifndef PROGRAM_STATE_H
#define PROGRAM_STATE_H

#include <weivel/c/host.h>
#include <weivel/c/host/library.h>
#include <weivel/library.h>

#include "program/program.h"
#include "program/said_lines.h"
#include "runtime/places.h"
#include "run_stamper.h"
#include "terminal/pages.h"

/** The revision of runtime's `changes` the frame is built for. */
#define CHANGES_REVISION 2

/** Where the program lies: `<cache>/bundles/<id>/<version>/<platform>/`, the last being `folder`. */
typedef struct program_place {
    char *folder;
    char *cache;
    char *id;
    char *version;
} program_place;

/** The record that this process runs, which `stamper` keeps stamped; `run` is what it names, {<id>: <version>}. */
typedef struct program_run {
    char *record;
    cJSON *run;
    runtime_run_stamper stamper;
} program_run;

typedef struct program_library {
    char *id;
    weivel_standard_library declaration;
    weivel_c_library *loaded;
} program_library;

struct spisor_program {
    program_place place;
    cJSON *environment;
    runtime_places_answer places;
    const char *portable;
    const char *state;
    const char *cache;
    int is_registering;
    char *result;
    int is_answered;
    program_run run;
    cJSON *manifest;
    cJSON *libraries;
    weivel_c_host *host;
    program_library *opened;
    size_t opened_count;
    program_library pages;
    /** What draws and the terminal it opened, while pages are shown. */
    const terminal_pages *drawing;
    terminal_opened *terminal;
    program_said said;
};

#ifdef SPISOR_PROGRAM_TEST_HOOKS
/** Defined by the test's program, which may wait or end there: the frame has come to step. */
void program_reached(const char *step);
#else
#define program_reached(step) ((void)0)
#endif

/** Whether a library that draws is in use for this program, whether or not it can be loaded. */
int program_has_drawing(const spisor_program *program);

/** Has the fix of refusal name an installed spisor-host by its path, since none is on the user's PATH; NULL is let be. */
void program_name_fix(const spisor_program *program, cJSON *refusal);

#endif
