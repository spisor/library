#ifndef RUNTIME_INSTALL_GATE_H
#define RUNTIME_INSTALL_GATE_H

#include "install_run.h"

/**
 * Whether the run may install from its catalog, asked before it stores anything: 0 with *refusal set when the catalog
 * lists a version that is installed with other files, or while something runs that boots another spisor-host or runtime
 * than values, the settings, have it install, or with it NULL when memory runs out.
 *
 * @implNote Processes of one state share its records, and no version reads what an older one wrote, so a set is only
 * replaced while nothing of it runs. A record a process stamps no more, or whose process is gone, holds nothing up.
 */
int runtime_may_install(const runtime_install_run *run, const cJSON *values, cJSON **refusal);

#endif
