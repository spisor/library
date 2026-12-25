#ifndef HOST_OFFERED_HOSTS_H
#define HOST_OFFERED_HOSTS_H

#include "application_choices.h"
#include "cJSON.h"

/**
 * Asks for each host of `offered`, an install report's [{id, label}] or NULL, whether it is to be installed, by its
 * label; the ids answered with yes, freed, none once ask can ask nothing. NULL when memory runs out.
 */
cJSON *host_choose_hosts(const cJSON *offered, host_question ask, void *context);

/** Says on standard error of each host of `offered` that it is not installed and which flag installs it. */
void host_report_hosts_left_out(const cJSON *offered);

#endif
