#ifndef RUNTIME_SESSION_WIRE_H
#define RUNTIME_SESSION_WIRE_H

#include <stdint.h>

#include "cJSON.h"

/** How many bytes of the operating system's random source a session's secret holds, the least the wire takes. */
#define RUNTIME_SESSION_SECRET_BYTES 32

/**
 * Whose wire record: host_id's session under state, `<state>/wire/<host_id>.json`, front_door the language of its front
 * door, and environment, the variables a short socket folder is found by (runtime_new_endpoint).
 *
 * The record is {secret, endpoints: {<language>: <endpoint>}, repairs?}: the secret RUNTIME_SESSION_SECRET_BYTES bytes as
 * lowercase hexadecimal, one endpoint per exporting layer, named anew for every run of it, and what became of the layers
 * the session lost or never had (session_repairs.h). Only the user may read
 * it (runtime_make_users_folder).
 *
 * @implNote Written by one process at a time: a launch holds the loader's launch lock from its first look at the
 * session until its last layer has planned its run, and starts one layer once the one before has planned.
 */
typedef struct runtime_session_place {
    const char *state;
    const char *host_id;
    const char *front_door;
    const cJSON *environment;
} runtime_session_place;

/** The secret's bytes from its hexadecimal; 0 for one of another length or digit. */
int runtime_session_secret(const char *hex, uint8_t bytes[RUNTIME_SESSION_SECRET_BYTES]);

/** The session's wire record; NULL when there is none or it is not of that shape, or with *out_of_memory set. */
cJSON *runtime_session_wire(const runtime_session_place *place, int *out_of_memory);

/** Writes the session's wire record, or removes it once it names nothing; 0 with *refusal set or out of memory. */
int runtime_write_session_wire(const runtime_session_place *place, const cJSON *record, cJSON **refusal);

/**
 * Forgets the session, whose layers left nothing or are to be replaced, and removes what they left at its endpoints: its
 * record goes on, of a new secret, only with how often its layers ended lately; 0 as above.
 */
int runtime_forget_session_wire(const runtime_session_place *place, cJSON **refusal);

/** A record of a new secret naming nothing yet, not written; NULL with *refusal set or out of memory. */
cJSON *runtime_new_session_wire(cJSON **refusal);

/** An endpoint nothing listens at, freed; NULL with *refusal set as runtime_make_session_wire, or out of memory. */
char *runtime_name_endpoint(const runtime_session_place *place, cJSON **refusal);

/**
 * Takes from the session's wire record the endpoint of every layer that is not whole (runtime_is_layer_whole), then of
 * every one importing from such a layer, removing what a killed run left at each, and the record itself once it names
 * none, so the next session draws a new secret. What is left is a living session a launch joins. With needs, {language:
 * run}, a living layer whose `session.run` is another than needs names for it is not whole either; without, one that is
 * away or started again (session_repairs.h) is left as it is. 1; 0 with *refusal set when the record cannot be written, or with it NULL when memory runs out.
 */
int runtime_settle_session_wire(const runtime_session_place *place, const cJSON *needs, cJSON **refusal);

/**
 * The session's wire record naming an endpoint for each of languages, an array of texts, those it lacks named and the
 * record made when there is none; NULL with *refusal set when the wire folder is not the user's alone or cannot be
 * made, no endpoint fits the system, the random source gives nothing or the record cannot be written, or with it NULL
 * when memory runs out.
 */
cJSON *runtime_make_session_wire(const runtime_session_place *place, const cJSON *languages, cJSON **refusal);

#endif
