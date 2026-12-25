#ifndef RUNTIME_NATIVE_HOST_H
#define RUNTIME_NATIVE_HOST_H

#include "cJSON.h"

/**
 * @file
 * The manifest of a native host, a program of its own that an install stores and starts. Its author writes
 *
 *     {id, version, label, commands?: [<name>], frontDoor?: <plugin>, requires?: [<plugin>], libraries?: [<library>],
 *      pages?: <library>}
 *
 * and `stage-bundle native-host` adds kind, libraryForm, runtime and entry. `label` is what the user knows the host by.
 * `frontDoor` is the one plugin holding the front door, `requires` the others the host cannot run without, `libraries`
 * what is stored with it, and `pages` the library that draws, which a host also runs without.
 */

/** Whether manifest, a host.json, names what only a native host's does. */
int runtime_describes_native_host(const cJSON *manifest);

/**
 * Whether manifest, read from file, is a native host's as its author writes it or as it was staged; 0 with *refusal
 * naming the first member that is wrong, or with it NULL when memory runs out.
 */
int runtime_is_native_host(const char *file, const cJSON *manifest, cJSON **refusal);

/**
 * The host.json of the native host id installed at version in cache, checked; NULL with *refusal set, or with it NULL
 * when memory runs out.
 */
cJSON *runtime_native_host(const char *cache, const char *id, const char *version, cJSON **refusal);

#endif
