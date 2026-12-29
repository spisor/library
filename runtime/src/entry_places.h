#ifndef RUNTIME_ENTRY_PLACES_H
#define RUNTIME_ENTRY_PLACES_H

#include "cJSON.h"

/** What becomes of a place, a file, a folder or a member of a file, between one entry of a host and the next. */
typedef enum runtime_entry_step {
    /** The record stays, and the new entry's change, if it has one, is applied beside it. */
    RUNTIME_ENTRY_STANDS,
    /** Nothing the host left is there any more: the record goes, and a new change is applied as a first one. */
    RUNTIME_ENTRY_FORGOTTEN,
    /** The member the user took out is set again as the record says, which stays with what it is to give back. */
    RUNTIME_ENTRY_SET_AGAIN,
    /** As forgotten, and the file the host made for it goes too, since nothing is left in it. */
    RUNTIME_ENTRY_EMPTIED,
    /** The new content is written, and what the user made of the file is kept beside it first. */
    RUNTIME_ENTRY_SET_ASIDE,
    /** The new entry wants nothing there, so the change is reversed. */
    RUNTIME_ENTRY_TAKEN_BACK,
    /** The new entry wants nothing there, but the user made it theirs, so it stays and is named. */
    RUNTIME_ENTRY_LEFT,
    /** The new entry asks for something else in the file, but a link of the user's is in its place: named, no more. */
    RUNTIME_ENTRY_LINKED,
    /** The new entry wants another kind of thing there than the host has there, which nothing ever changes. */
    RUNTIME_ENTRY_REFUSED
} runtime_entry_step;

/** Whether path is root or lies beneath it; 0 with *out_of_memory set when memory runs out. */
int runtime_is_within(const char *root, const char *path, int *out_of_memory);

/**
 * Decides what becomes of record, one of records, a host's, when changes are its next entry and root, NULL for none,
 * the folder that is the entry's alone: the one place where that is decided, by the table in CONTENT.md, "An entry from
 * one version to the next". 0 when memory runs out.
 *
 * @implNote What changes do not want outside root stands whatever became of it, since the host's plugins record under
 * the same id, and what is out of sight, as on a drive that is not connected, comes back.
 */
int runtime_entry_step_of(const cJSON *records, const cJSON *record, const cJSON *changes, const char *root,
                          runtime_entry_step *step);

/** The file or folder a record or a change is about: what it makes, or the file it puts a member or a line into. */
const char *runtime_entry_place(const cJSON *change);

/** runtime_remove_abandoned_writes for the file each of changes, or of a host's records of them, is about. */
int runtime_remove_abandoned_writes_of(const cJSON *changes);

#define RUNTIME_ENTRY_CONFLICT_FIX                                                                                   \
    "have the entry want one thing at each path: write a file whole with everything in it, or only set members in it"

/** Why changes are no entry, two of them claiming one place in ways that exclude each other; NULL when they are one. */
const char *runtime_entry_conflict(const cJSON *changes);

#endif
