#ifndef RUNTIME_INSTALL_GATE_H
#define RUNTIME_INSTALL_GATE_H

#include "install_run.h"

/**
 * Whether the run may install from its catalog, asked before it stores anything: 0 with *refusal set when the catalog
 * lists a version that is installed with other files, or a spisor-host that cannot read what this one records, or a
 * library and a program loading it of two library forms (library_form.h) at the versions this run would use, or while
 * something runs that boots a host or library this run would replace, or with it NULL when memory runs out.
 *
 * @implNote Processes of one state share its records, and no version reads what an older one wrote, so a set is only
 * replaced while nothing of it runs. A record a process stamps no more, or whose process is gone, holds nothing up.
 */
int runtime_may_install(const runtime_install_run *run, cJSON **refusal);

/**
 * Whether run->draft may take the place of set, what is in use now or NULL, for nothing runs that boots a host or
 * library the draft holds at another version; as above. The caller holds the registry lock.
 *
 * @implNote Without a set nothing says what a window that is open runs, so any is in the way.
 */
int runtime_is_quiet_for(const runtime_install_run *run, const cJSON *set, cJSON **refusal);

#endif
