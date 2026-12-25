#ifndef RUNTIME_INSTALL_LOADERS_H
#define RUNTIME_INSTALL_LOADERS_H

#include "cJSON.h"
#include "install_run.h"

/**
 * Stores the loader of every application the report calls installed or detected, and every one in use, each with the
 * plugins its standard requires and the background hosts it names, and notes in unfinished's loaders and background
 * what runtime_install_finish_loader and runtime_install_finish_background have to do once the draft is in use. A
 * loader whose required plugin no catalog lists is refused. 0 only when memory runs out; what could not be stored is
 * reported.
 */
int runtime_install_store_loaders(runtime_install_run *run, cJSON *unfinished);

/**
 * Registers the loader row names, {id, application}, at the version run->draft, the set now in use, holds: as a host of
 * its own with the commands its host.json asks for and the entry its application starts it through, the plugins its
 * standard requires enabled in its home. *done is 0 when that was refused, which is reported; 0 when memory runs out.
 */
int runtime_install_finish_loader(runtime_install_run *run, const cJSON *row, int *done);

/** Registers the background host row names, {id, start?}, as above. */
int runtime_install_finish_background(runtime_install_run *run, const cJSON *row, int *done);

#endif
