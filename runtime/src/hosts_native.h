#ifndef RUNTIME_HOSTS_NATIVE_H
#define RUNTIME_HOSTS_NATIVE_H

#include "hosts.h"

/**
 * hosts' register of the native host whose program an install in the folders portable, cache and the request's state
 * asked to register itself, as runtime_hosts_register, but that what its host.json says stands in the place of what the
 * call would. Its label, its closing words, its front door and the plugins it requires go into the record, those
 * plugins are referenced and, once it is registered, enabled in its home, and its commands are requested, each of the
 * names the user agreed to give up taken over. Refused where those folders hold no such host, and with "start it again"
 * once an install replaced its version, which is asked at every write. Its row of an unfinished install, put there when
 * no install did, stays until changes' settle wrote its entry.
 */
cJSON *runtime_hosts_register_native(const runtime_hosts_registration_request *request, const char *portable,
                                     const char *cache, cJSON **refusal);

#endif
