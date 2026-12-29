#include "program/portable.h"

#include "program/environment.h"
#include "program/service_refusal.h"
#include "runtime/places.h"
#include "spisor/allocation.h"

#define PLACES_REVISION 1

int spisor_program_find_portable(spisor_program *program, const char *command, char **portable, cJSON **refusal) {
    *portable = NULL;
    *refusal = NULL;
    const runtime_places_definition *places = spisor_program_service(program, "places", PLACES_REVISION, refusal);
    if (places == NULL) {
        return 0;
    }
    runtime_places_resolve_argument argument = SPISOR_INIT(runtime_places_resolve_argument);
    runtime_places_answer answer = SPISOR_INIT(runtime_places_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable *variables = spisor_program_variables(spisor_program_environment(program), &argument.environment_count);
    argument.environment = variables;
    spisor_status status = variables == NULL ? SPISOR_OUT_OF_MEMORY
                                             : places->resolve(places->context, &argument, &answer, &why);
    *portable = status == SPISOR_OK ? spisor_memory_duplicate_text(answer.portable) : NULL;
    *refusal = status == SPISOR_OK ? NULL : spisor_program_service_refusal(command, status, &why);
    places->release_answer(places->context, &answer);
    places->release_refusal(places->context, &why);
    spisor_memory_release(variables);
    return *portable != NULL;
}
