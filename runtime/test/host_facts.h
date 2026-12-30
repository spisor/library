#ifndef RUNTIME_TEST_HOST_FACTS_H
#define RUNTIME_TEST_HOST_FACTS_H

#include "cJSON.h"
#include "check.h"
#include "registry.h"

/**
 * Has the registration of host_id in the state at state_place say facts_json of its host.json, {label?, closing?,
 * frontDoor?, requires?, servesInside?}, and nothing it said before, as a register that reads another host.json does.
 */
static inline void register_facts_in(const char *state_place, const char *host_id, const char *facts_json) {
    cJSON *registration = NULL;
    cJSON *facts = cJSON_Parse(facts_json);
    CHECK(facts != NULL);
    CHECK(runtime_registry_load(state_place, host_id, &registration) == RUNTIME_REGISTRY_OK);
    CHECK(registration != NULL && runtime_registry_copy_host_facts(registration, facts) &&
          runtime_registry_store(state_place, registration) == RUNTIME_REGISTRY_OK);
    cJSON_Delete(facts);
    cJSON_Delete(registration);
}

#endif
