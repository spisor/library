#include <string.h>

#include "weivel/description.h"

const weivel_standard_description *compare_http_description(void);
const weivel_standard_description *compare_routes_description(void);
const weivel_standard_description *compare_session_description(void);

const weivel_standard_description *compare_unexported(const char *id);

/** The three definitions a scope hands over beside their descriptions, compiled here from the same headers. */
const weivel_standard_description *compare_unexported(const char *id) {
    if (strcmp(id, "spisor.http") == 0) {
        return compare_http_description();
    }
    if (strcmp(id, "spisor.routes") == 0) {
        return compare_routes_description();
    }
    return strcmp(id, "spisor.session") == 0 ? compare_session_description() : NULL;
}
