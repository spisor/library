#ifndef RUNTIME_ENTRY_PLACES_H
#define RUNTIME_ENTRY_PLACES_H

#include "cJSON.h"

/** What becomes of a place, a file, a folder or a member of a file, between one entry of a host and the next. */
typedef enum runtime_entry_step {
    /** The record stays, and the new entry's change, if it has one, is applied beside it. */
    RUNTIME_ENTRY_STANDS,
    /** Nothing the host left is there any more: the record goes, and a new change is applied as a first one. */
    RUNTIME_ENTRY_FORGOTTEN,
    /** As forgotten, and the file the host made for it goes too, since nothing is left in it. */
    RUNTIME_ENTRY_EMPTIED,
    /** The new content is written, and what the user made of the file is kept beside it first. */
    RUNTIME_ENTRY_SET_ASIDE,
    /** The new entry wants nothing there, so the change is reversed. */
    RUNTIME_ENTRY_TAKEN_BACK,
    /** The new entry wants nothing there, but the user made it theirs, so it stays and is named. */
    RUNTIME_ENTRY_LEFT,
    /** The new entry wants another kind of thing there than the host has there, which nothing ever changes. */
    RUNTIME_ENTRY_REFUSED
} runtime_entry_step;

/**
 * Decides what becomes of record, one of records, a host's, when changes are its next entry: the one place where that
 * is decided, by the table in CONTENT.md, "An entry from one version to the next". 0 when memory runs out.
 */
int runtime_entry_step_of(const cJSON *records, const cJSON *record, const cJSON *changes, runtime_entry_step *step);

/** The file or folder a record or a change is about: what it makes, or the file it puts a member or a line into. */
const char *runtime_entry_place(const cJSON *change);

#define RUNTIME_ENTRY_CONFLICT_FIX                                                                                   \
    "have the entry want one thing at each path: write a file whole with everything in it, or only set members in it"

/** Why changes are no entry, two of them claiming one place in ways that exclude each other; NULL when they are one. */
const char *runtime_entry_conflict(const cJSON *changes);

#endif
