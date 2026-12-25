#include "host_output.h"

#include "allocation.h"
#include "cli/output.h"
#include "host_advice.h"
#include "text_builder.h"

static char *(*program_to_name)(void) = NULL;

void host_name_program_by(char *(*executable)(void)) {
    static const cli_program spisor_host = {"spisor-host", HOST_REINSTALL_FIX, host_shown_fix};
    program_to_name = executable;
    cli_speak_for(&spisor_host);
}

/** value with every fix in it as host_name_program_by says; NULL when memory runs out. */
static cJSON *named_fixes(const cJSON *value) {
    char *program = program_to_name == NULL ? NULL : program_to_name();
    cJSON *named = cJSON_Duplicate(value, 1);
    if (named != NULL && program != NULL && !runtime_name_every_fix(named, program)) {
        cJSON_Delete(named);
        named = NULL;
    }
    spisor_memory_release(program);
    return named;
}

char *host_shown_fix(const char *fix) {
    if (program_to_name == NULL || !runtime_names_host(fix)) {
        return spisor_copy_text(fix);
    }
    char *program = program_to_name();
    char *named = program == NULL ? spisor_copy_text(RUNTIME_RELEASE_FIX) : runtime_named_fix(fix, program);
    spisor_memory_release(program);
    return named;
}

char *host_shown_text(const char *text) {
    char *program = program_to_name == NULL ? NULL : program_to_name();
    char *shown = program == NULL ? spisor_copy_text(text) : runtime_named_fix(text, program);
    spisor_memory_release(program);
    return shown;
}

void host_print_json(const cJSON *value) {
    cJSON *named = named_fixes(value);
    cli_print_json(named);
    cJSON_Delete(named);
}
