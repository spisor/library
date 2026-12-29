#ifndef RUNTIME_INSTALL_DEFINITION_H
#define RUNTIME_INSTALL_DEFINITION_H

#include "cJSON.h"
#include "runtime/install.h"
#include "spisor/status.h"

/** Fills a runtime_install_register_loader_answer from what hosts' register answered, as a runtime_answer_filler. */
spisor_status runtime_fill_register_answer(const cJSON *answered, void *filled);

/** A native host (native_host.h) nobody chose: its id and what the user knows it by. */
typedef struct runtime_install_offered_host {
    const char *id;
    const char *label;
} runtime_install_offered_host;

/** The ids of the native hosts `chosen` and, filled in, the others `offered`, which the answer's storage holds. */
typedef struct runtime_install_host_choice {
    const char *const *chosen;
    size_t chosen_count;
    const runtime_install_offered_host *offered;
    size_t offered_count;
} runtime_install_host_choice;

/**
 * The id of a local catalog source that is gone while the cache keeps what it listed last, which the install went by:
 * nothing is wrong with what is installed.
 */
#define RUNTIME_INSTALL_GONE_CATALOG "gone-catalog"

/**
 * install's ecosystem with the native hosts the user chose, answering beside it which there are to choose. A chosen one
 * the catalog does not list is refused before anything is installed. `are_sources_recorded` is 1 when the sources are
 * those an earlier install recorded: a local one that cannot be used then counts by what it listed last, and one the
 * user names only as it stands.
 *
 * @implNote Not in the public header, where a member needs a second repo that installs hosts for its user.
 */
spisor_status runtime_install_ecosystem_with_hosts(const runtime_install_ecosystem_argument *argument,
                                                   runtime_install_host_choice *hosts, int are_sources_recorded,
                                                   runtime_install_ecosystem_answer *answer, spisor_refusal *refusal);

#endif
