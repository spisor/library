#ifndef RUNTIME_UI_SESSION_H
#define RUNTIME_UI_SESSION_H

#include "cJSON.h"

/**
 * The session of host_id under places, {state, cache, portable, ...}, as ui's session answers it: {host, home, places,
 * plugins: [{id, version}], descriptions, ui, installed, detected, available, problems, sources, loader?: {application,
 * providerCapability?, ownLogin?, frontDoor?, modelMap?, slots?}}, places as given, writing nothing. NULL with *refusal set to {message, fix} only when the host's layers cannot be read, or with it NULL
 * when memory runs out.
 */
cJSON *runtime_ui_session(const cJSON *places, const char *host_id, cJSON **refusal);

/** Whether problem, one of a session's, is that of the catalog, which is no plugin's, though a plugin may have its id. */
int runtime_ui_is_catalog_problem(const cJSON *problem);

/** Whether problem, one of a session's, is that its plugin serves another application, which is no fault of it. */
int runtime_ui_is_left_out_problem(const cJSON *problem);

/** Whether problem, one of a session's, is that its plugin is enabled and not installed. */
int runtime_ui_is_uninstalled_problem(const cJSON *problem);

#endif
