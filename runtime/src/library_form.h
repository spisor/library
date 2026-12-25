#ifndef RUNTIME_LIBRARY_FORM_H
#define RUNTIME_LIBRARY_FORM_H

#include "cJSON.h"
#include "install_run.h"

/**
 * How a library offers itself to the programs that load it, a number that rises when the two sides have to change
 * together: 1 is a library carrying the text of its contracts. A `library.json`, and the `host.json` of a language
 * host, of an interface and of a native host, state it as `libraryForm`, and a catalog lists it at each version.
 */
#define RUNTIME_LIBRARY_FORM 1
#define RUNTIME_LIBRARY_FORM_MEMBER "libraryForm"

/**
 * Whether every program of set that would be started states the form of each library set has it boot: a native host, a
 * language host a plugin of set is written for, and the interface the settings choose. 0 with *refusal naming two that
 * do not fit, and with it NULL when memory runs out. A version the catalog does not list is read from the disk, and one
 * that states no form is older than the number.
 */
int runtime_forms_fit(const runtime_install_run *run, const cJSON *set, cJSON **refusal);

#endif
