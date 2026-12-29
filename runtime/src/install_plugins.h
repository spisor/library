#ifndef RUNTIME_INSTALL_PLUGINS_H
#define RUNTIME_INSTALL_PLUGINS_H

#include "cJSON.h"
#include "download/cancel.h"

/**
 * What install's plugins installs: places, {portable, state, cache}; environment, an object of variable names to
 * values; host_id, the host whose settings enable the plugins; plugins, a non-empty array of catalog plugin ids. `agreed`,
 * NULL for none, is an object of plugin id to {version, content}, what the user was asked about: that version is installed,
 * with the content runtime_content_of tells, or none. `stop`, NULL for none, may be stopped from any thread.
 */
typedef struct runtime_install_plugins_request {
    const cJSON *places;
    const cJSON *environment;
    const char *host_id;
    const cJSON *plugins;
    const cJSON *agreed;
    download_cancel *stop;
} runtime_install_plugins_request;

/**
 * install's plugins: installs the plugins for one host and answers the report {installed, cached, unavailable,
 * enabled, javascript?}, as runtime_install_definition's plugins describes it. NULL with *refusal set to {message,
 * fix}, having written nothing, for a host whose layers cannot be read and a plugin the catalog lists as no plugin, not
 * at all, or in a language it lists no host for; NULL with none when memory runs out. Refused too, with nothing enabled,
 * when an agreed plugin could not be installed as it was agreed to or another version of it would run, when it was
 * stopped before it began to put what it stored in use, from where on it is finished, and when another program did not let go
 * of the registry or the settings within the time lock_wait.h gives.
 */
cJSON *runtime_install_plugins(const runtime_install_plugins_request *request, cJSON **refusal);

#endif
