#ifndef RUNTIME_NATIVE_HOST_H
#define RUNTIME_NATIVE_HOST_H

#include "cJSON.h"

/**
 * @file
 * The manifest of a native host, a program of its own that an install stores and starts. Its author writes
 *
 *     {id, version, label, closing?, commands?: [<name>], frontDoor?: <plugin>, servesInside?: <bool>,
 *      requires?: [<plugin>], libraries?: [<library>], pages?: <library>}
 *
 * and `stage-bundle native-host` adds kind, libraryForm, runtime and entry. `label` is what the user knows the host by,
 * and `closing` what they have to do before an install may replace it, such as "close every Quill window". `frontDoor`
 * is the one plugin holding the front door, and `servesInside` says that it runs inside the application itself.
 * `requires` lists the other plugins the host cannot run without, `libraries` what is stored with it, and `pages` is
 * the library that draws, which a host also runs without.
 */

/** Whether manifest, a host.json, names what only a native host's does. */
int runtime_describes_native_host(const cJSON *manifest);

/**
 * Whether manifest, read from file, is a native host's as its author writes it or as it was staged; 0 with *refusal
 * naming the first member that is wrong, or with it NULL when memory runs out.
 */
int runtime_is_native_host(const char *file, const cJSON *manifest, cJSON **refusal);

/**
 * Whether the bundle id at version in cache is a native host's, by what its host.json names; 0 with *out_of_memory set
 * when memory runs out.
 */
int runtime_is_native_host_installed(const char *cache, const char *id, const char *version, int *out_of_memory);

/**
 * Whether a call for the host id may name no folders of an install: not from the program of that native host, which the
 * host.json of the bundle its executable lies in tells. 0 with *refusal set, or with it NULL when memory runs out.
 */
int runtime_may_name_no_folders(const char *id, cJSON **refusal);

/**
 * The host.json of the native host id installed at version in cache, checked; NULL with *refusal set, or with it NULL
 * when memory runs out.
 */
cJSON *runtime_native_host(const char *cache, const char *id, const char *version, cJSON **refusal);

#endif
