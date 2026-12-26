#ifndef RUNTIME_OPEN_SCOPES_H
#define RUNTIME_OPEN_SCOPES_H

#include "plugin_scope.h"

/**
 * @file
 * The scopes a host program has open, in the order it opened them, which is that of its plan. It releases its plugins
 * the last first and each one's scope once that plugin has ended, so the last scope still open tells which plugin has
 * not.
 */

/** Notes that the program opened scope, from any thread. */
void runtime_note_open_scope(runtime_plugin_scope *scope);

/** Forgets a noted scope, before it is released. */
void runtime_forget_open_scope(runtime_plugin_scope *scope);

/**
 * The id of the plugin whose scope was opened last of those still open, freed; NULL for none, or when memory runs out.
 */
char *runtime_last_open_plugin(void);

#endif
