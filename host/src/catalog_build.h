#ifndef HOST_CATALOG_BUILD_H
#define HOST_CATALOG_BUILD_H

#include <stddef.h>

#include "cJSON.h"

/** The package.json the catalog writes beside a .js entry, marking it as ESM. */
#define MODULE_MARKER_TEXT "{\"type\":\"module\"}\n"
/** The member of a files value that is an object rather than a path: the text the catalog writes as that file. */
#define HOST_GENERATED_TEXT "text"

/**
 * One built item for a local catalog, per platform when platform names one. files maps each file key to
 * the path it is copied from, or to {text} for a file the build writes itself.
 */
typedef struct catalog_input {
    const char *kind;
    char *id;
    char *version;
    char *platform;
    cJSON *files;
    cJSON *application;
    char *install_method;
    char *runtime;
    char *language;
    /** What a catalog's reader is told: a plugin's {displayName?, provides?, ready?}, a native host's {displayName}. */
    cJSON *about;
    /** Whether it states the form a library offers itself in (library_form.h), as a library and what loads one do. */
    int states_library_form;
} catalog_input;

/** The inputs a catalog build lists, in the order given. */
typedef struct catalog_inputs {
    catalog_input *items;
    size_t count;
    size_t capacity;
} catalog_inputs;

/*
 * A library, language host, interface or native host of another library form than this build's (library_form.h) is
 * left out, with a line on stderr naming it, since no program and library of two forms work together.
 */

/** Adds a directory spisor-host bundle wrote: its plugin.json, the entry it names and that entry's module marker. */
int host_read_plugin_directory(catalog_inputs *inputs, const char *directory, cJSON **refusal);

/**
 * Adds a host bundle directory, for platform when not NULL: every file in it with its id, version, runtime and kind
 * from host.json, `host` when it names none, a `language-host` also with its language and a native host (native_host.h)
 * with its label and its library form, or for a loader, whose host.json declares an application, that one data-only
 * file and the application.
 */
int host_read_host_directory(catalog_inputs *inputs, const char *directory, const char *platform, cJSON **refusal);

/** Adds a library directory for platform: every file in it, its version from library.json. */
int host_read_library_directory(catalog_inputs *inputs, const char *id, const char *directory, const char *platform,
                                cJSON **refusal);

void host_free_catalog_inputs(catalog_inputs *inputs);

/**
 * Copies each input under <out>/files/<id>/<version>/[<platform>/] and writes <out>/catalog.json listing
 * them by relative url, latest by semver, each item's runtime copied from its manifest; answers the index's
 * path, or NULL with *refusal set.
 *
 * @implNote Every input is checked before anything is copied, so a refusal leaves no catalog behind.
 */
char *host_build_local_catalog(const catalog_inputs *inputs, const char *out, cJSON **refusal);

#endif
