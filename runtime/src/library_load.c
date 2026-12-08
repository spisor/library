#include "spisor/json_allocation.h"

#if defined(RUNTIME_LOAD_ALLOWS_PLAIN_HTTP)
#include "hooks.h"
#endif

/**
 * @file
 * Installs cJSON's hooks once when the runtime library loads, before any thread of the host can reach its cJSON, since
 * cJSON_InitHooks first resets them to malloc and free: installing them later could let one allocation and its free
 * use different allocators. A binary that links runtime's objects statically installs them on the first line of its
 * main instead. A test build defining RUNTIME_LOAD_ALLOWS_PLAIN_HTTP also lets intisy/download's test hooks take plain
 * http from then on.
 */

static void prepare_library(void) {
    spisor_json_use_library_allocator();
#if defined(RUNTIME_LOAD_ALLOWS_PLAIN_HTTP)
    download_allow_plain_http(1);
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
