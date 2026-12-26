#ifndef SPISOR_WINDOWS_PROCESS_H
#define SPISOR_WINDOWS_PROCESS_H

#include <wchar.h>
#include <windows.h>

#include "cJSON.h"

/** text, UTF-8, as UTF-16, freed; NULL when it is not valid UTF-8 or memory runs out. */
wchar_t *spisor_windows_text(const char *text);

/** "executable" and each of arguments, an array of strings or NULL, quoted as CommandLineToArgvW reads them back. */
wchar_t *spisor_windows_command_line(const char *executable, const cJSON *arguments);

/**
 * environment, an object of strings, as CreateProcessW takes it with CREATE_UNICODE_ENVIRONMENT: each
 * NAME=VALUE ended by NUL, sorted by name ignoring case, and one more NUL, so an empty one is two NULs.
 */
wchar_t *spisor_windows_environment_block(const cJSON *environment);

/**
 * CreateProcessW with these of its arguments, the rest unset, which answers an error where Windows would show one.
 *
 * @implNote By default a program that is no valid image has Windows show a dialog and the call wait for someone to close
 * it. Only this thread's error mode is changed, and for the call alone, so the program is not started with another.
 */
int spisor_windows_create_process(const wchar_t *application, wchar_t *line, BOOL inherits, DWORD flags,
                                   wchar_t *environment, const wchar_t *directory, STARTUPINFOW *startup,
                                   PROCESS_INFORMATION *information);

/** The null device, opened for reading and writing as an inheritable handle. */
HANDLE spisor_windows_null_device(void);

/**
 * An attribute list handing a child exactly the count inheritable handles, so it inherits no other handle
 * of the caller's; freed with spisor_windows_free_handle_list. It points at handles, which stay where they are until the child
 * was created. NULL when it cannot be made.
 */
LPPROC_THREAD_ATTRIBUTE_LIST spisor_windows_handle_list(HANDLE *handles, DWORD count);

void spisor_windows_free_handle_list(LPPROC_THREAD_ATTRIBUTE_LIST attributes);

#endif
