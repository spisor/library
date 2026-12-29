#ifndef RUNTIME_ACCESS_SETTING_H
#define RUNTIME_ACCESS_SETTING_H

#include <stddef.h>

#include "plugin_scope.h"
#include "spisor/status.h"

/**
 * A `setting:<key>` target of a `network` access entry. `key` holds the url as a text or as a list of texts, or, when
 * the entry names a `member`, as that member of each record in a list. `fault_of` says what a text that can be no
 * target of the entry is, as in "is <fault>", NULL for one that can. `is_reached` is set when the url is one a request
 * goes to, not a proxy it goes through.
 */
typedef struct runtime_access_setting {
    const char *key;
    const char *member;
    const char *(*fault_of)(const char *url);
    int is_reached;
} runtime_access_setting;

/**
 * Whether the setting, as the plugin's config reads it now, names `url`'s origin, into `*allowed`. An item that holds
 * no usable url names none, and a setting that is missing, unreadable or of another form names none at all. A `url`
 * that is reached and travels in clear is named by what the user set alone, never by the manifest's default.
 *
 * @return OK; OUT_OF_MEMORY.
 */
spisor_status runtime_access_setting_allows(const runtime_plugin_scope *scope, const runtime_access_setting *setting,
                                            const char *url, int *allowed);

/**
 * What of the settings a plugin's access names could not be read as a target, told by place and never by value;
 * `has_host_past_ascii` is set when one of them is a url left out for its host's letters.
 */
typedef struct runtime_left_out {
    char text[1024];
    size_t length;
    size_t unnamed;
    int has_host_past_ascii;
} runtime_left_out;

void runtime_left_out_start(runtime_left_out *left_out);

/** Adds what of `setting`, read now, names no usable url. @return OK; OUT_OF_MEMORY. */
spisor_status runtime_left_out_add(runtime_left_out *left_out, const runtime_plugin_scope *scope,
                                   const runtime_access_setting *setting);

/** The end of a refusal, `; left out: ...`, counting the places it has no room to name; empty when nothing is left out. */
const char *runtime_left_out_text(runtime_left_out *left_out);

#endif
