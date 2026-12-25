#include "offered_hosts.h"

#include "allocation.h"
#include "cli/output.h"
#include "json_members.h"
#include "refusal_json.h"

/** label as it may stand on a terminal, asked about; freed, NULL when memory runs out. */
static char *question_about(const char *label) {
    char *shown = cli_printable(label);
    const char *parts[2] = {shown, ": install it? [y/N] "};
    char *question = shown == NULL ? NULL : spisor_joined_text(parts, 2);
    spisor_memory_release(shown);
    return question;
}

cJSON *host_choose_hosts(const cJSON *offered, host_question ask, void *context) {
    cJSON *chosen = cJSON_CreateArray();
    int can_ask = 1;
    const cJSON *host;
    cJSON_ArrayForEach(host, offered) {
        char *question = can_ask ? question_about(runtime_json_text(host, "label")) : NULL;
        char *answer = question == NULL ? NULL : ask(question, context);
        cJSON *id = answer != NULL && host_is_yes(answer) ? cJSON_CreateString(runtime_json_text(host, "id")) : NULL;
        can_ask = answer != NULL;
        if (id != NULL && !cJSON_AddItemToArray(chosen, id)) {
            cJSON_Delete(id);
        }
        spisor_memory_release(answer);
        spisor_memory_release(question);
    }
    return chosen;
}

void host_report_hosts_left_out(const cJSON *offered) {
    const cJSON *host;
    cJSON_ArrayForEach(host, offered) {
        char *label = cli_printable(runtime_json_text(host, "label"));
        const char *parts[4] = {label, " is not installed\nfix: install again with --host ",
                                runtime_json_text(host, "id"), " to install it\n"};
        char *said = label == NULL ? NULL : spisor_joined_text(parts, 4);
        cli_write(1, said == NULL ? "" : said);
        spisor_memory_release(said);
        spisor_memory_release(label);
    }
}
