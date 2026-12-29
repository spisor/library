#ifndef RUNTIME_OWN_SETTINGS_HOOKS_H
#define RUNTIME_OWN_SETTINGS_HOOKS_H

/**
 * Has the next enabling in a host's own settings call meanwhile once, holding its locks and having written nothing, so
 * a test can look at an install between the set it put in use and the plugins it enables; NULL calls nothing.
 *
 * @implNote Defined only when SPISOR_INSTALL_TEST_HOOKS is set, which only the test's own build of the install does; the
 * library carries no such symbol.
 */
void runtime_own_settings_before_enabling(void (*meanwhile)(void));

#endif
