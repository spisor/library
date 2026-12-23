#ifndef RUNTIME_BOOT_HINT_H
#define RUNTIME_BOOT_HINT_H

#include "cJSON.h"
#include "spisor/status.h"

/** The declaration a library folder carries beside its binary. */
#define RUNTIME_LIBRARY_DECLARATION "library.json"

/** Whether host_id may be recorded; 0 with *problem set (freed) when it is no plain file name, NULL out of memory. */
int runtime_is_hintable(const char *cache, const char *host_id, char **problem);

/**
 * What active_set.h records for one host read as a hint, {libraries: {<id>: {version, directory, binary?}}, host?}:
 * its host only when that is a string. NULL when recorded is no object, its libraries are no object, or any
 * library entry has another shape, and NULL with *out_of_memory set to 1 when memory runs out. The one reader of the
 * format, which the sweep and boot.read share.
 */
cJSON *runtime_boot_hint_of(const cJSON *recorded, int *out_of_memory);

/**
 * The hint host_id last recorded, as runtime_boot_hint_of reads it. NULL when there is none, it is not a
 * readable hint, or host_id is no plain file name, and NULL with *out_of_memory set to 1 when memory runs out.
 */
cJSON *runtime_read_boot_hint(const char *cache, const char *host_id, int *out_of_memory);

/**
 * The hint's libraries for versions, an object of library id to version string, on platform: each
 * {version, directory}, directory being the absolute cache/libraries/<id>/<version>/<platform>, and a
 * binary when that folder holds a library.json declaration: the one file directly inside it, a link never counting,
 * named with the platform's suffix, .dll in any case on win32-*, .dylib on darwin-*, .so otherwise. NULL with
 * *problem set (freed) naming the folder when a declared one holds no such file or several or cannot be
 * listed, or naming the id and version when they name no folder inside cache/libraries; with *problem NULL
 * when memory runs out. Every path is absolute, so a cache moved elsewhere needs its hosts installed again.
 *
 * @implNote A folder with no declaration is located by its directory alone: whatever native file it holds is no
 * library C opens, so naming it would put a rule about it in C.
 */
cJSON *runtime_boot_hint_libraries(const char *cache, const cJSON *versions, const char *platform, char **problem);

/**
 * Records in the active set, for the next start of host_id, the libraries to load, as runtime_boot_hint_libraries
 * answers them, and the host bundle version to run; a NULL host keeps the one already recorded.
 * 1 on success; 0 with *problem set as runtime_is_hintable sets it, or naming the file that could not
 * be written, and 0 with *problem NULL when memory runs out.
 */
int runtime_write_boot_hint(const char *cache, const char *host_id, const cJSON *libraries, const char *host,
                            char **problem);

/** Puts {libraries, host?} for host_id into set, a record not yet written; 0 when memory runs out. */
int runtime_set_boot_hint(cJSON *set, const char *host_id, const cJSON *libraries, const char *host);

/** Takes host_id's hint and item out of the active set; 0 with *problem as runtime_write_boot_hint sets it. */
int runtime_forget_boot_hint(const char *cache, const char *host_id, char **problem);

/**
 * Makes version the host bundle the next start of host_id runs, keeping the libraries its hint names. OK when that
 * is recorded, and when host_id has no readable hint, which is left as it is; REFUSED when it cannot be written;
 * OUT_OF_MEMORY.
 *
 * @implNote Any readable hint is switched, whatever libraries it names: a native host boots through a
 * hint whose libraries may be empty. A host with no hint at all has never been
 * installed to boot through one, and none is invented for it.
 */
spisor_status runtime_hint_host_version(const char *cache, const char *host_id, const char *version);

#endif
