#include "host_notes.h"

#include "allocation.h"
#include "cli/output.h"
#include "host_service.h"

/** @implNote A host of an application the catalog knows says without an entry only how to start it, which is no news. */
static int is_told(const cJSON *host, const cJSON *entry) {
    return host_text(entry, "message") != NULL &&
           (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "written")) || host_text(host, "application") == NULL);
}

/** @implNote A refusal without a fix would be given one, and what a program only said has none. */
static void say(const cJSON *entry) {
    char *line = host_text(entry, "fix") == NULL ? cli_printable(host_text(entry, "message")) : NULL;
    if (line == NULL) {
        cli_print_refusal_printably(entry);
        return;
    }
    cli_write(1, line);
    cli_write(1, "\n");
    spisor_memory_release(line);
}

void host_say_notes(const cJSON *hosts) {
    const cJSON *host;
    cJSON_ArrayForEach(host, hosts) {
        const cJSON *entry = cJSON_GetObjectItemCaseSensitive(host, "entry");
        if (is_told(host, entry)) {
            say(entry);
        }
    }
}
