#ifndef RUNTIME_INSTALL_ITEMS_H
#define RUNTIME_INSTALL_ITEMS_H

#include <stddef.h>

#include "cJSON.h"
#include "install_run.h"

#define RUNTIME_FOREBAY_LIBRARY_ID "forebay-library"

/**
 * Stores each of ids, of kind, into run's draft at the version its settings pin, else the catalog's latest; 0 only when
 * memory runs out, what could not be stored being reported.
 */
int runtime_install_pinned(runtime_install_run *run, const char *const *ids, size_t count, const char *kind);

/** runtime_install_pinned of the one id. */
int runtime_install_pinned_one(runtime_install_run *run, const char *id, const char *kind);

/**
 * Stores language's host item `<language>-host`, which boots runtime and forebay-library, as runtime_install_pinned.
 */
int runtime_install_language_host(runtime_install_run *run, const char *language);

/**
 * Finds or acquires the JavaScript runtime the hosts of the draft pin, into the report's javascript, without having any
 * host run with it yet; 0 only when memory runs out, a refusal reported and the draft left incomplete.
 */
int runtime_install_acquire_javascript(runtime_install_run *run);

#endif
