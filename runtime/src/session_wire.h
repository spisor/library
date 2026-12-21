#ifndef RUNTIME_SESSION_WIRE_H
#define RUNTIME_SESSION_WIRE_H

#include "cJSON.h"

/** How many bytes of the operating system's random source a session's secret holds, the least the wire takes. */
#define RUNTIME_SESSION_SECRET_BYTES 32

/**
 * Makes the wire record of host_id's session: one endpoint per language `exporting` names, an array of language
 * texts, and one secret, written to state/wire/<host_id>.json, which only the user may read, beside run_record, the
 * run record of the front door's session start that made it. The record is
 * {runRecord, madeAt, secret, endpoints: {<language>: <endpoint>}}: madeAt the time it was made in milliseconds, the
 * secret RUNTIME_SESSION_SECRET_BYTES bytes as lowercase hexadecimal, an endpoint `\\.\pipe\spisor-<random>` on Windows
 * and a socket path `<state>/wire/<random>.sock` elsewhere, each random per session. The endpoints of the record it
 * replaces are removed when that record's run record is gone.
 *
 * @return the record; NULL with *refusal set when the wire folder is not the user's alone or cannot be made, a socket
 * path is longer than the platform's socket address holds, the random source gives nothing or the record cannot be
 * written, or with it NULL when memory runs out.
 *
 * @implNote POSIX: the folder is made 0700, and one that is a link, another user's, or open to anyone else is
 * refused, as the wire's endpoint requires of a socket's folder (weivel/wire_endpoint.h).
 */
cJSON *runtime_make_session_wire(const char *state, const char *host_id, const char *run_record,
                                 const cJSON *exporting, cJSON **refusal);

/**
 * The wire record of host_id's session as runtime_make_session_wire made it; NULL with *refusal set when there is none,
 * it is not of that shape, or the run record that made it is gone, or with it NULL when memory runs out.
 */
cJSON *runtime_read_session_wire(const char *state, const char *host_id, cJSON **refusal);

#endif
