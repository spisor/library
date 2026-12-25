#include "install_ecosystem.h"

#include <string.h>

#include "install_run.h"
#include "install_support.h"
#include "json_service.h"

#define REGISTER_LOADER_FIX                                                                                  \
    "pass the places {\"portable\", \"state\", \"cache\"} as absolute directories, the environment as "      \
    "{<name>: <value>}, and the loader's id and installed version"

cJSON *runtime_install_register_loader(const cJSON *places, const cJSON *environment, const char *id,
                                       const char *version, cJSON **refusal) {
    runtime_install_run run;
    memset(&run, 0, sizeof run);
    run.places = places;
    run.portable = runtime_install_place(places, "portable");
    run.state = runtime_install_place(places, "state");
    run.cache = runtime_install_place(places, "cache");
    run.environment = environment;
    *refusal = NULL;
    if (run.portable == NULL || run.state == NULL || run.cache == NULL || !cJSON_IsObject(environment) || id == NULL ||
        id[0] == 0 || version == NULL || version[0] == 0) {
        *refusal = runtime_refusal("the call carries no usable places, environment, loader id or version",
                                   REGISTER_LOADER_FIX);
        return NULL;
    }
    run.report = cJSON_Parse("{\"applications\": []}");
    cJSON *registered = run.report == NULL ? NULL : runtime_install_register_installed_loader(&run, id, version, refusal);
    cJSON_Delete(run.report);
    return registered;
}
