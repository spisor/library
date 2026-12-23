#include "spisor/json_allocation.h"

#if defined(RUNTIME_LOAD_ALLOWS_PLAIN_HTTP)
#include "hooks.h"
#endif
#if defined(RUNTIME_LOAD_HURRIES_TURNS)
#include <stdlib.h>

#include "hosts_start.h"
#include "run_records.h"
#endif

/**
 * @file
 * Installs cJSON's hooks once when the runtime library loads, before any thread of the host can reach its cJSON, since
 * cJSON_InitHooks first resets them to malloc and free: installing them later could let one allocation and its free
 * use different allocators. A binary that links runtime's objects statically installs them on the first line of its
 * main instead. A test build defining RUNTIME_LOAD_ALLOWS_PLAIN_HTTP also lets intisy/download's test hooks take plain
 * http from then on, and one defining RUNTIME_LOAD_HURRIES_TURNS divides the time between a layer's turns by
 * SPISOR_TEST_HURRY of the environment, when that is above 1.
 */

static void prepare_library(void) {
    spisor_json_use_library_allocator();
#if defined(RUNTIME_LOAD_ALLOWS_PLAIN_HTTP)
    download_allow_plain_http(1);
#endif
#if defined(RUNTIME_LOAD_HURRIES_TURNS)
    const char *hurry = getenv("SPISOR_TEST_HURRY");
    double divisor = hurry == NULL ? 0 : strtod(hurry, NULL);
    if (divisor > 1) {
        runtime_hurry_turns(RUNTIME_DEFAULT_CHECK_MILLISECONDS / divisor);
    }
#endif
}

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        prepare_library();
    }
    return TRUE;
}

#else

__attribute__((constructor, used)) static void prepare_on_load(void) {
    prepare_library();
}

#endif
