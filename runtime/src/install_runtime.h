#ifndef RUNTIME_INSTALL_RUNTIME_H
#define RUNTIME_INSTALL_RUNTIME_H

#include "cJSON.h"
#include "download/cancel.h"
#include "fetch_many.h"

/**
 * The JavaScript runtime for platform that the hosts of set, active_set.h's, pin, as install's runtime answers it,
 * without having any host run with it; NULL with *refusal set when no such host started on JavaScript carries a Node
 * pin, two pin different Nodes, or there is none to reuse and the pin cannot be acquired, and NULL alone when memory
 * ran out, then never acquiring one. environment is the PATH the runtime is looked for on. A stop, NULL for none, ends the
 * fetching and unpacking from any thread, refused, and leaves nothing of it. servers, or NULL, is what the call knows of the
 * servers of its files.
 */
cJSON *runtime_find_javascript(const cJSON *set, const char *cache, const char *platform, const cJSON *environment,
                               download_cancel *stop, runtime_failing_servers *servers, cJSON **refusal);

/**
 * Records found, runtime_find_javascript's, as the runtime every host started on JavaScript runs with, and removes
 * every other acquired version; 1, or 0 with *refusal set, or with it NULL when memory runs out.
 */
int runtime_use_javascript(const char *cache, const cJSON *found, cJSON **refusal);

/**
 * The executable of the JavaScript runtime <cache>/runtimes/javascript.json records, freed. When
 * no record names one that is still a file, as after the PATH's node was upgraded or removed, the runtime
 * is acquired again as install's runtime acquires it, on environment's PATH for this machine, and recorded.
 * NULL with *refusal set when none can be found or acquired, and NULL alone when memory ran out.
 */
char *runtime_javascript_executable(const char *cache, const cJSON *environment, cJSON **refusal);

/**
 * install's runtime: { cache, environment, platform? } answering { name, version, executable, fetched, source },
 * in that order, by the Node pin node {pinned, minimum, builds: {<platform>: {url, sha256}}} the host.json
 * carries of every item a hint in <cache>/hosts names whose host.json says runtime javascript and carries node, all of
 * which must pin the same Node: a node on the PATH of environment of the pin's
 * minimum or newer, run once with -p process.versions.node under a bounded wait (source "path"), else the
 * pinned build for platform (this machine's by default) at <cache>/runtimes/node/<pinned>/<platform>/ (source
 * "acquired"), fetched and verified against its pinned SHA-256 only when it is not there intact, and
 * unpacked by the OS's own tar (bsdtar on Windows, which reads zip). Only the executable is kept, beside a
 * .unpacked marker holding the archive's hash and the executable's, and every other version under
 * <cache>/runtimes/node is removed. The answer is recorded in <cache>/runtimes/javascript.json, the
 * runtime every host started on JavaScript runs with. Refused when no such item is hinted, two of them pin different
 * Nodes, naming both, or the pin is not of that shape.
 *
 * @implNote The pin is the items' catalog data, written into each host.json when its bundle is staged, so moving Node
 * needs new host items and no runtime release. POSIX takes tar.gz because every system tar reads gzip, while xz and unzip
 * are missing from a minimal Linux. The runtime is built in a staging folder of this process and renamed
 * into place, so two installs acquiring at once never unpack into one folder; a PATH node is only looked
 * for on this machine's own platform.
 */
cJSON *runtime_install_runtime(const char *cache, const char *platform, const cJSON *environment, cJSON **refusal);

#endif
