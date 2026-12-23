#ifndef RUNTIME_FRONT_DOOR_WINDOW_H
#define RUNTIME_FRONT_DOOR_WINDOW_H

#include "cJSON.h"

/** The mapped model with the smallest window: its id, borrowed from the mapped ones, its window and its output limit, 0 for none. */
typedef struct runtime_smallest_model {
    const char *id;
    double window;
    double output;
} runtime_smallest_model;

/**
 * The sizes of a session's models: the `listing` the front door answered, NULL for none, and `known`, {id: {window,
 * output}} of the models of an earlier start, which counts only for a model the listing does not hold and where both are
 * whole numbers a model can have, since the file it is kept in may be damaged.
 */
typedef struct runtime_model_sizes {
    const cJSON *listing;
    const cJSON *known;
} runtime_model_sizes;

/** The size model `id` is listed with, else, when it is not listed, the one known of it; 0 for each nobody told. */
runtime_smallest_model runtime_told_size(const runtime_model_sizes *sizes, const cJSON *declared, const char *id);

/**
 * Sets *smallest to the model with the smallest context window, in tokens, among the ids of `mapped`, empty only when
 * none is mapped. `declared` is the standard's `application.proxy.modelVariables.window`, whose `member` names the
 * window of each listed model and `output.member` its output limit. A model listed with no window, or 0, counts with the
 * declared `assumed` one, and so does one neither listed nor known. Each such model, and each that counts with a known
 * size, adds one line to `warnings`, which says why, unless there is no listing at all, whose caller says so; 0 when memory runs out.
 */
int runtime_smallest_window(const runtime_model_sizes *sizes, const cJSON *declared, const cJSON *mapped,
                            runtime_smallest_model *smallest, cJSON *warnings);

/**
 * Sets in `known` the {window, output} of each model of `mapped` the listing holds a window for, and forgets the one of
 * each it holds none for. *is_changed is whether that changed anything, *is_whole whether it holds every one of them;
 * 0 when memory runs out.
 */
int runtime_note_sizes(const cJSON *listing, const cJSON *declared, const cJSON *mapped, cJSON *known, int *is_changed,
                       int *is_whole);

/** Adds to `ids` each model a size is known of that the listing does not hold; how many, or -1 when memory runs out. */
int runtime_add_unlisted_known(const runtime_model_sizes *sizes, cJSON *ids);

/** Forgets the size of every model not among ids; whether there was any. */
int runtime_forget_other_sizes(cJSON *known, const cJSON *ids);

#endif
