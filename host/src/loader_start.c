#include "loader_start.h"
#include "allocation.h"

#include <string.h>

#include "host_definition.h"
#include "host_output.h"
#include "loader_versions.h"
#include "spisor/json_value.h"
#include "runtime/install.h"
#include "runtime/loader.h"

/**
 * Registers loader id at version again, requesting its commands, and says what it could not do.
 *
 * @implNote Never refuses the start (RULES section 2): the registration and its commands stand from the
 * last time they could be written, and a shim rewrite can fail, a running image above all.
 */
static void register_again(const host_context *context, const runtime_caller *caller, const char *id,
                           const char *version) {
    const runtime_install_definition *install = runtime_install_definition_of();
    runtime_install_register_loader_argument argument = SPISOR_INIT(runtime_install_register_loader_argument);
    runtime_install_register_loader_answer registered = SPISOR_INIT(runtime_install_register_loader_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    runtime_variable *environment = host_variables_of(context->environment, &argument.environment_count);
    argument.portable = context->portable;
    argument.state = context->state;
    argument.cache = context->cache;
    argument.environment = environment;
    argument.id = id;
    argument.version = version;
    spisor_status status = environment == NULL ? SPISOR_OUT_OF_MEMORY
                                               : install->register_loader(install->context, &argument, &registered,
                                                                          &declined);
    if (status != SPISOR_OK) {
        cJSON *refusal = host_refusal_json(&declined);
        const char *parts[3] = {"spisor could not register ", id, " again: "};
        runtime_say_refusal(context, caller, parts, 3, refusal);
        cJSON_Delete(refusal);
    }
    install->release_register_loader_answer(install->context, &registered);
    install->release_refusal(install->context, &declined);
    spisor_memory_release(environment);
}

/** The loader standard id's installed version carries, as JSON; NULL with *refusal set. */
static cJSON *installed_standard(const host_context *context, const char *id, const char *version, cJSON **refusal) {
    const runtime_loader_definition *loader = runtime_loader_definition_of();
    runtime_item_version installed_loader = {id, version};
    runtime_loader_installed_argument argument = SPISOR_INIT(runtime_loader_installed_argument);
    runtime_loader_installed_answer installed = SPISOR_INIT(runtime_loader_installed_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    cJSON *standard = NULL;
    argument.cache = context->cache;
    argument.loader = &installed_loader;
    spisor_status status = loader->installed(loader->context, &argument, &installed, &declined);
    if (status == SPISOR_OK) {
        status = spisor_json_of_value(installed.standard, &standard);
    }
    *refusal = status == SPISOR_OK ? NULL : host_refusal_json(&declined);
    loader->release_installed_answer(loader->context, &installed);
    loader->release_refusal(loader->context, &declined);
    return standard;
}

cJSON *host_registered_standard(const host_context *context, const char *id, cJSON **refusal) {
    cJSON *registration = host_registration(context, id, refusal);
    const char *version = host_text(registration, "version");
    cJSON *standard = version == NULL ? NULL : installed_standard(context, id, version, refusal);
    cJSON_Delete(registration);
    return standard;
}

int host_start_loader(const host_context *context, const runtime_caller *caller, const char *id, loader_start *start,
                      cJSON **refusal) {
    memset(start, 0, sizeof *start);
    start->registration = host_registration(context, id, refusal);
    if (start->registration == NULL ||
        !runtime_switch_loader_version(context, id, start->registration, &start->plugins, &start->version, refusal) ||
        start->version == NULL) {
        return 0;
    }
    register_again(context, caller, id, start->version);
    cJSON_Delete(start->registration);
    start->registration = host_registration(context, id, refusal);
    start->standard = start->registration == NULL ? NULL : installed_standard(context, id, start->version, refusal);
    return start->standard != NULL;
}

void host_finish_loader(loader_start *start) {
    spisor_memory_release(start->version);
    cJSON_Delete(start->standard);
    cJSON_Delete(start->plugins);
    cJSON_Delete(start->registration);
    memset(start, 0, sizeof *start);
}
