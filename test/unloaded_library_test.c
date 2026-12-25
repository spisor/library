/**
 * @file
 * What the address sanitizer keeps of a library that was closed. Poison left where its globals stood would have the
 * next library loaded there reported for reading its own.
 */

#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include <dlfcn.h>
#include <sanitizer/asan_interface.h>

#include "check.h"

/** The global of unloaded_library.c and what the sanitizer lays behind one of its size. */
#define GLOBAL_WITH_REDZONE 64

int main(void) {
    void *library = dlopen(UNLOADED_LIBRARY_PATH, RTLD_NOW | RTLD_LOCAL);
    void *global = library == NULL ? NULL : dlsym(library, "unloaded_library_global");
    CHECK(global != NULL);
    if (global != NULL) {
        CHECK(dlclose(library) == 0);
        CHECK(dlopen(UNLOADED_LIBRARY_PATH, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD) == NULL);
        CHECK(__asan_region_is_poisoned(global, GLOBAL_WITH_REDZONE) == NULL);
    }
    return check_summary("unloaded_library_test");
}
