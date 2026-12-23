#ifndef RUNTIME_ACTIVE_SET_H
#define RUNTIME_ACTIVE_SET_H

#include "cJSON.h"

/**
 * @file
 * The one record of what is in use, cache/hosts/spisor-host.json: every host, library and plugin that runs, by version
 * and content. Everything that starts reads its versions here, so replacing this file is what switches an install.
 *
 *     {libraries, host,                     what spisor-host boots, as runtime_boot_hint_of reads it
 *      hosts: {<host id>: {libraries, host}},                          the same of every other host
 *      items: {<item id>: {version, content}},                         every item of the set
 *      previous: {<item id>: {version, content}},                      the set before it, kept for the way back
 *      unfinished: {...}}                                              what the install that wrote it has still to do
 *
 * @implNote It stands where spisor-boot looks for spisor-host's version, and one that is placed is never replaced, so
 * the first two members keep their shape.
 */

/** The record; NULL when there is none that is an object, and NULL with *out_of_memory set when memory runs out. */
cJSON *runtime_read_active_set(const char *cache, int *out_of_memory);

/**
 * Replaces the record at once, so a reader sees the set before or this one: 1; 0 with *problem naming the file that
 * could not be written, freed, or NULL when memory runs out. A caller changing what it read holds the registry lock.
 */
int runtime_replace_active_set(const char *cache, const cJSON *set, char **problem);

/** cache/hosts/spisor-host.json, freed; NULL when memory runs out. */
char *runtime_active_set_path(const char *cache);

/** The version of the item id in the set, borrowed from it; NULL for one it does not hold. */
const char *runtime_active_version(const cJSON *set, const char *id);

/**
 * What tells the files installed in directory from any other, a text freed: the hash of every name and hash its marker
 * names. NULL when nothing is installed there, and NULL with *out_of_memory set when memory runs out.
 */
char *runtime_content_of(const char *directory, int *out_of_memory);

/** Whether the version of the plugin or host id that the set names is installed with the content it names. */
int runtime_holds_active_bundle(const char *cache, const cJSON *set, const char *id, int *out_of_memory);

#endif
