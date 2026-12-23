#ifndef RUNTIME_ACTIVE_SET_H
#define RUNTIME_ACTIVE_SET_H

#include "cJSON.h"
#include "spisor/status.h"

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

/** Has set hold the bundle id at version with the content installed; 0 when it is not installed or out of memory. */
int runtime_put_active_bundle(cJSON *set, const char *cache, const char *id, const char *version, int *out_of_memory);

/** runtime_put_active_bundle of an item that may also be a library, installed for platform. */
int runtime_put_active_item(cJSON *set, const char *cache, const char *id, const char *version, const char *platform,
                            int *out_of_memory);

/** Whether the version of the item id that set names is installed, for platform, with the content it names. */
int runtime_holds_active_item(const char *cache, const cJSON *set, const char *id, const char *platform,
                              int *out_of_memory);

/**
 * Has the record hold the bundle id at version from now on. OK also where there is no record, which is then left so;
 * REFUSED when it cannot be written, or version is not installed; OUT_OF_MEMORY. The caller holds the registry lock.
 */
spisor_status runtime_activate_bundle(const char *cache, const char *id, const char *version);

/** Whether the version of the plugin or host id that the set names is installed with the content it names. */
int runtime_holds_active_bundle(const char *cache, const cJSON *set, const char *id, int *out_of_memory);

#endif
