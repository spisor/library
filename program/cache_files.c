#include "program/cache_files.h"

#include "active_set.h"
#include "boot_stub.h"
#include "host_advice.h"

char *spisor_program_starter(const char *cache) {
    return runtime_boot_stub_path(cache);
}

char *spisor_program_set_file(const char *cache) {
    return runtime_active_set_path(cache);
}

char *spisor_program_mend_fix(const char *cache) {
    return runtime_runnable_mend_fix(cache);
}
