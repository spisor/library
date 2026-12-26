#ifndef SPISOR_PROCESS_ENVIRONMENT_H
#define SPISOR_PROCESS_ENVIRONMENT_H

#include "cJSON.h"

/** This process's environment as an object of strings, every name once; NULL when memory runs out. */
cJSON *spisor_process_environment(void);

#endif
