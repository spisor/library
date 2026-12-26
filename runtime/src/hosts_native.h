#ifndef RUNTIME_HOSTS_NATIVE_H
#define RUNTIME_HOSTS_NATIVE_H

#include "hosts.h"

/**
 * hosts' register for whoever calls it from outside, as runtime_hosts_register but for the native host the set in use
 * holds: what its host.json says stands in the place of what the call would. Its label, its closing words, its front
 * door and the plugins it requires go into the record, those plugins are referenced and enabled in its home, and its
 * commands are requested, each of the names the user agreed to give up taken over. A version that is not the one in
 * use is refused with "start it again". Its row of an unfinished install stays until changes' settle wrote its entry.
 */
cJSON *runtime_hosts_register_in_use(const runtime_hosts_registration_request *request, cJSON **refusal);

#endif
