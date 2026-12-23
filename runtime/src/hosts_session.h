#ifndef RUNTIME_HOSTS_SESSION_H
#define RUNTIME_HOSTS_SESSION_H

#include "cJSON.h"
#include "hosts_crossings.h"
#include "session_wire.h"

/**
 * Adds to plan, the plan of a SERVE session start of session's language, `crossings`: {secret, exports: [{capabilities,
 * endpoint}], imports: [{endpoint, layer, identity, capabilities, required}], importers: [identity], required, session},
 * what the layer serves and where, where each layer it imports from listens and the identity that one publishes under,
 * the identities of the layers importing from it, whether a consumer has no other provider, and what the layer
 * publishes of itself (session_layers.h). Nothing is added for a layer that crosses into no other, but `replaceable` for
 * a front door started while a layer was away, which gives its place to the one that has it.
 *
 * The front door's start, front 1, first settles the session: a living layer listening where the record says, that runs
 * what this start plans for it, keeps its endpoint, so the front door joins it; every other is named a new one, but one
 * the session goes on without (session_repairs.h), which nothing is imported from. A later layer's start takes the record
 * as it is, imports from no layer it names no endpoint of, and is refused when others would import from it though the
 * record names it none either: the front door that runs was started without it and connects to no layer later.
 *
 * @return 1; 0 with *refusal set as runtime_plan_crossings or the session's wire record refuses, or for a layer that
 * came too late, then with `waits` true beside its message and fix, or with it NULL when memory runs out.
 */
int runtime_add_session_crossings(const runtime_session_place *place, const runtime_crossing_session *session, int front,
                                  cJSON *plan, cJSON **refusal);

#endif
