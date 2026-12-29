#ifndef RUNTIME_TEST_PROXY_ENVIRONMENT_H
#define RUNTIME_TEST_PROXY_ENVIRONMENT_H

#include <stddef.h>
#include <stdlib.h>

/** Takes a variable out of this process; a file using it asks for POSIX's unsetenv first. */
static inline void unset_variable(const char *name) {
#if defined(_WIN32)
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

/** Takes the tester's own proxy out of this process, so every request reaches the test's server. */
static inline void clear_proxy_environment(void) {
    static const char *const names[] = {"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "all_proxy",
                                        "ALL_PROXY",  "no_proxy",   "NO_PROXY"};
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++) {
        unset_variable(names[index]);
    }
}

#endif
