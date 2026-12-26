#include "runtime/install.h"

#include <stdio.h>
#include <string.h>

#include "answer_storage.h"
#include "catalog_listed_source.h"
#include "catalog_patterns.h"
#include "definition_support.h"
#include "install_definition.h"
#include "identity.h"
#include "install.h"
#include "install_by_id.h"
#include "install_ecosystem.h"
#include "install_entries.h"
#include "install_methods.h"
#include "install_plugins.h"
#include "install_run.h"
#include "install_runtime.h"
#include "install_warnings.h"
#include "paths.h"
#include "platform_key.h"
#include "spisor/path.h"
#include "json_members.h"

#define HEADER "install.h"
#define WARNINGS_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_warnings_argument, manifest)
#define WARNINGS_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_warnings_answer, storage)
#define PACKAGES_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_packages_argument, manifest_packages)
#define PACKAGES_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_packages_answer, storage)
#define PLAN_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_plan_argument, catalog)
#define PLAN_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_plan_answer, storage)
#define DETECT_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_detect_argument, manifest_packages)
#define DETECT_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_detect_answer, storage)
#define ENTRY_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_entry_argument, application)
#define ENTRY_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_entry_answer, storage)
#define RUNTIME_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_runtime_argument, environment_count)
#define RUNTIME_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_runtime_answer, storage)
#define APPLICATION_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_application_argument, operation)
#define APPLICATION_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_application_answer, storage)
#define REGISTER_LOADER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_register_loader_argument, version)
#define REGISTER_LOADER_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_register_loader_answer, storage)
#define BY_ID_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_by_id_argument, accept_number)
#define BY_ID_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_by_id_answer, storage)
#define ECOSYSTEM_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_ecosystem_argument, platform)
#define ECOSYSTEM_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_ecosystem_answer, storage)
#define PLUGINS_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_plugins_argument, plugin_count)
#define PLUGINS_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_install_plugins_answer, storage)

static const char *const WARNING_KINDS[] = {NULL, "named-dependency", "unbound-service"};
static const char *const SOURCES[] = {NULL, "path", "acquired"};
static const char *const OPERATIONS[] = {NULL, "update", "remove"};

/** The index of `name` in `names`, a NULL-led table of `count`, or 0. */
static uint32_t index_of(const char *const *names, uint32_t count, const char *name) {
    for (uint32_t index = 1; name != NULL && index < count; index++) {
        if (strcmp(name, names[index]) == 0) {
            return index;
        }
    }
    return 0;
}

static int add_texts(cJSON *object, const char *name, const char *const *texts, size_t count) {
    cJSON *array = cJSON_AddArrayToObject(object, name);
    for (size_t index = 0; array != NULL && index < count; index++) {
        cJSON *text = cJSON_CreateString(texts[index]);
        if (text == NULL || !cJSON_AddItemToArray(array, text)) {
            cJSON_Delete(text);
            return 0;
        }
    }
    return array != NULL;
}

/** A call carrying `places` of the named absolute places, a NULL place left out; NULL when memory runs out. */
static cJSON *places_call(const char *const *names, const char *const *places, size_t count) {
    cJSON *call = cJSON_CreateObject();
    cJSON *object = call == NULL ? NULL : cJSON_AddObjectToObject(call, "places");
    for (size_t index = 0; object != NULL && index < count; index++) {
        if (!runtime_json_add_text(object, names[index], places[index])) {
            object = NULL;
        }
    }
    if (object == NULL) {
        cJSON_Delete(call);
        return NULL;
    }
    return call;
}

/** Adds the item and its manifest packages, when there are any, to `call`, which it deletes on any failure. */
static spisor_status add_item(cJSON **call, const char *item, const spisor_value *manifest_packages) {
    spisor_status status =
        *call == NULL || !runtime_json_add_text(*call, "item", item) ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    if (status == SPISOR_OK && manifest_packages != NULL) {
        status = runtime_add_value_json(*call, "manifestPackages", manifest_packages, SPISOR_VALUE_RECORD);
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(*call);
        *call = NULL;
    }
    return status;
}

/** The item's call for packages, plan and detect, its places named as `names`; MALFORMED for packages no record. */
static spisor_status item_call(const char *const *names, const char *const *places, size_t count, const char *item,
                               const spisor_value *manifest_packages, cJSON **call) {
    *call = places_call(names, places, count);
    return add_item(call, item, manifest_packages);
}

/** The status a builder answered, refusing a MALFORMED one as the manifest packages. */
static spisor_status refuse_built(spisor_status status, spisor_refusal *refusal) {
    return status == SPISOR_MALFORMED ? runtime_refuse_member(refusal, "manifest packages", HEADER) : status;
}

/**
 * OK for a well-formed value of kind, or an absent one when it is optional; MALFORMED, refused as `what`, for any
 * other; OUT_OF_MEMORY when checking it cannot. Run before a call is built, so a malformed argument is refused as such
 * whatever memory the build would have needed.
 */
static spisor_status check_value(const spisor_value *value, spisor_value_kind kind, int optional, const char *what,
                                 spisor_refusal *refusal) {
    spisor_status status;
    if (value == NULL) {
        return optional ? SPISOR_OK : runtime_refuse_member(refusal, what, HEADER);
    }
    if (value->kind != (uint32_t)kind) {
        return runtime_refuse_member(refusal, what, HEADER);
    }
    status = spisor_value_check(value);
    return status == SPISOR_MALFORMED ? runtime_refuse_member(refusal, what, HEADER) : status;
}

static spisor_status check_manifest_packages(const spisor_value *manifest_packages, spisor_refusal *refusal) {
    return check_value(manifest_packages, SPISOR_VALUE_RECORD, 1, "manifest packages", refusal);
}

static spisor_status copy_text(void **storage, const char *text, const char **copy) {
    return runtime_storage_copy(storage, text, copy) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/** The package `mapping`, {name, options?}, through `method` in the storage. */
static spisor_status fill_package(void **storage, const char *method, const cJSON *mapping,
                                  runtime_install_package *package) {
    spisor_status status = copy_text(storage, method, &package->method);
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(mapping, "name"), &package->name);
    }
    if (status == SPISOR_OK) {
        status = runtime_storage_value(storage, cJSON_GetObjectItemCaseSensitive(mapping, "options"),
                                       &package->options);
    }
    return status;
}

static spisor_status fill_warnings(const cJSON *answered, void *filled) {
    runtime_install_warnings_answer *answer = filled;
    const cJSON *warnings = cJSON_GetObjectItemCaseSensitive(answered, "warnings");
    runtime_install_warning *array;
    const cJSON *entry;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status != SPISOR_OK || !runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(warnings),
                                                           sizeof *array, (void **)&array)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->warnings = array;
    cJSON_ArrayForEach(entry, warnings) {
        runtime_install_warning *warning = &array[answer->warning_count++];
        warning->kind = index_of(WARNING_KINDS, 3, runtime_json_text(entry, "kind"));
        status = copy_text(&answer->storage, runtime_json_text(entry, "subject"), &warning->subject);
        if (status == SPISOR_OK) {
            status = copy_text(&answer->storage, runtime_json_text(entry, "detail"), &warning->detail);
        }
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

/** Fills the answer from what a function answered over `call`'s members, deleting `call`. */
static spisor_status serve_over(cJSON *call, cJSON *answered, cJSON **operation_refusal, runtime_answer_filler fill,
                                void *answer, size_t answer_shape, spisor_refusal *refusal) {
    cJSON_Delete(call);
    return runtime_serve_answered(answered, *operation_refusal, fill, answer, answer_shape, refusal);
}

static const cJSON *member_of(const cJSON *call, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(call, name);
}

static spisor_status warnings(void *context, const runtime_install_warnings_argument *argument,
                              runtime_install_warnings_answer *answer, spisor_refusal *refusal) {
    cJSON *operation_refusal = NULL;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, WARNINGS_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, WARNINGS_ANSWER_SHAPE, answer->warning_count)) {
        return spisor_refuse_shape(refusal, "install's warnings");
    }
    status = check_value(argument->manifest, SPISOR_VALUE_RECORD, 0, "manifest", refusal);
    if (status != SPISOR_OK) {
        return status;
    }
    call = cJSON_CreateObject();
    status = call == NULL ? SPISOR_OUT_OF_MEMORY
                          : runtime_add_value_json(call, "manifest", argument->manifest, SPISOR_VALUE_RECORD);
    if (status != SPISOR_OK) {
        cJSON_Delete(call);
        return status == SPISOR_MALFORMED ? runtime_refuse_member(refusal, "manifest", HEADER) : status;
    }
    return serve_over(call, runtime_install_warnings(member_of(call, "manifest"), &operation_refusal),
                      &operation_refusal, fill_warnings, answer, WARNINGS_ANSWER_SHAPE, refusal);
}

static spisor_status fill_packages(const cJSON *answered, void *filled) {
    runtime_install_packages_answer *answer = filled;
    const cJSON *packages = cJSON_GetObjectItemCaseSensitive(answered, "packages");
    runtime_install_package *array;
    const cJSON *mapping;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status != SPISOR_OK || !runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(packages),
                                                           sizeof *array, (void **)&array)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->packages = array;
    cJSON_ArrayForEach(mapping, packages) {
        status = fill_package(&answer->storage, mapping->string, mapping, &array[answer->package_count++]);
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

/** MALFORMED, refused, for an item argument without its item or with a portable place that is not absolute. */
static spisor_status check_item(const char *portable, const char *item, spisor_refusal *refusal) {
    if (!runtime_is_usable_home(portable)) {
        return runtime_refuse_place(refusal, "portable");
    }
    return runtime_is_text(item) ? SPISOR_OK : runtime_refuse_member(refusal, "item", HEADER);
}

static spisor_status packages(void *context, const runtime_install_packages_argument *argument,
                              runtime_install_packages_answer *answer, spisor_refusal *refusal) {
    static const char *const names[1] = {"portable"};
    cJSON *operation_refusal = NULL;
    cJSON *answered;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, PACKAGES_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, PACKAGES_ANSWER_SHAPE, answer->package_count)) {
        return spisor_refuse_shape(refusal, "install's packages");
    }
    status = check_item(argument->portable, argument->item, refusal);
    if (status == SPISOR_OK) {
        status = check_manifest_packages(argument->manifest_packages, refusal);
    }
    if (status == SPISOR_OK) {
        status = refuse_built(
            item_call(names, &argument->portable, 1, argument->item, argument->manifest_packages, &call), refusal);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    runtime_install_packages_request request = {argument->portable, argument->item,
                                                cJSON_GetObjectItemCaseSensitive(call, "manifestPackages")};
    answered = runtime_install_packages(&request, &operation_refusal);
    cJSON_Delete(call);
    return runtime_serve_answered(answered, operation_refusal, fill_packages, answer, PACKAGES_ANSWER_SHAPE, refusal);
}

/** The step a plan answered, {"install-provider": entry} or {"install": {method, package?}}, in the storage. */
static spisor_status fill_step(void **storage, const cJSON *json, runtime_install_step *step) {
    const cJSON *provider = cJSON_GetObjectItemCaseSensitive(json, "install-provider");
    const cJSON *install = cJSON_GetObjectItemCaseSensitive(json, "install");
    if (provider != NULL) {
        step->kind = RUNTIME_INSTALL_PROVIDER_STEP;
        return runtime_storage_value(storage, provider, &step->provider);
    }
    step->kind = RUNTIME_INSTALL_PACKAGE_STEP;
    return fill_package(storage, runtime_json_text(install, "method"),
                        cJSON_GetObjectItemCaseSensitive(install, "package"), &step->package);
}

static spisor_status fill_plan(const cJSON *answered, void *filled) {
    runtime_install_plan_answer *answer = filled;
    const cJSON *steps = cJSON_GetObjectItemCaseSensitive(answered, "steps");
    runtime_install_step *array;
    const cJSON *step;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status != SPISOR_OK || !runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(steps),
                                                           sizeof *array, (void **)&array)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->steps = array;
    cJSON_ArrayForEach(step, steps) {
        status = fill_step(&answer->storage, step, &array[answer->step_count++]);
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

/** MALFORMED, refused, for a plan argument whose methods, providers or catalog are not as install.h describes. */
static spisor_status check_plan(const runtime_install_plan_argument *argument, spisor_refusal *refusal) {
    spisor_status status = check_item(argument->portable, argument->item, refusal);
    if (status != SPISOR_OK) {
        return status;
    }
    if (!runtime_is_text(argument->chosen)) {
        return runtime_refuse_member(refusal, "chosen method", HEADER);
    }
    if (!runtime_are_arguments(argument->methods, argument->method_count)) {
        return runtime_refuse_member(refusal, "methods", HEADER);
    }
    if (!runtime_are_arguments(argument->installed_providers, argument->installed_provider_count)) {
        return runtime_refuse_member(refusal, "installed providers", HEADER);
    }
    status = check_manifest_packages(argument->manifest_packages, refusal);
    return status == SPISOR_OK ? check_value(argument->catalog, SPISOR_VALUE_LIST, 1, "catalog", refusal) : status;
}

/** Adds the plan's methods, chosen method, installed providers and catalog to `call`, which it deletes on failure. */
static spisor_status add_plan(cJSON **call, const runtime_install_plan_argument *argument, spisor_refusal *refusal) {
    spisor_status status = add_texts(*call, "methods", argument->methods, argument->method_count) &&
                                   runtime_json_add_text(*call, "chosen", argument->chosen) &&
                                   add_texts(*call, "installedProviders", argument->installed_providers,
                                             argument->installed_provider_count)
                               ? SPISOR_OK
                               : SPISOR_OUT_OF_MEMORY;
    if (status == SPISOR_OK && argument->catalog != NULL) {
        status = runtime_add_value_json(*call, "catalog", argument->catalog, SPISOR_VALUE_LIST);
        if (status == SPISOR_MALFORMED) {
            status = runtime_refuse_member(refusal, "catalog", HEADER);
        }
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(*call);
        *call = NULL;
    }
    return status;
}

static spisor_status plan(void *context, const runtime_install_plan_argument *argument,
                          runtime_install_plan_answer *answer, spisor_refusal *refusal) {
    static const char *const names[1] = {"portable"};
    cJSON *operation_refusal = NULL;
    cJSON *answered;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, PLAN_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, PLAN_ANSWER_SHAPE, answer->step_count)) {
        return spisor_refuse_shape(refusal, "install's plan");
    }
    status = check_plan(argument, refusal);
    if (status == SPISOR_OK) {
        status = refuse_built(
            item_call(names, &argument->portable, 1, argument->item, argument->manifest_packages, &call), refusal);
    }
    if (status == SPISOR_OK) {
        status = add_plan(&call, argument, refusal);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    runtime_install_plan_request request = {
        {argument->portable, argument->item, cJSON_GetObjectItemCaseSensitive(call, "manifestPackages")},
        argument->chosen,
        cJSON_GetObjectItemCaseSensitive(call, "methods"),
        cJSON_GetObjectItemCaseSensitive(call, "installedProviders"),
        cJSON_GetObjectItemCaseSensitive(call, "catalog")};
    answered = runtime_install_plan(&request, &operation_refusal);
    cJSON_Delete(call);
    return runtime_serve_answered(answered, operation_refusal, fill_plan, answer, PLAN_ANSWER_SHAPE, refusal);
}

/** A detection, {method, item, package?, options?, answer?: {installed, version?}, refused?}, in the storage. */
static spisor_status fill_detection(void **storage, const cJSON *json, runtime_install_detection *detection) {
    const cJSON *found = cJSON_GetObjectItemCaseSensitive(json, "answer");
    spisor_status status = copy_text(storage, runtime_json_text(json, "item"), &detection->item);
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "method"), &detection->package.method);
    }
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "package"), &detection->package.name);
    }
    if (status == SPISOR_OK) {
        status = runtime_storage_value(storage, cJSON_GetObjectItemCaseSensitive(json, "options"),
                                       &detection->package.options);
    }
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(found, "version"), &detection->version);
    }
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "refused"), &detection->refused);
    }
    detection->installed = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(found, "installed")) ? 1u : 0u;
    return status;
}

static spisor_status fill_detect(const cJSON *answered, void *filled) {
    runtime_install_detect_answer *answer = filled;
    const cJSON *detections = cJSON_GetObjectItemCaseSensitive(answered, "detections");
    runtime_install_detection *array;
    const cJSON *detection;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status != SPISOR_OK || !runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(detections),
                                                           sizeof *array, (void **)&array)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->detections = array;
    cJSON_ArrayForEach(detection, detections) {
        status = fill_detection(&answer->storage, detection, &array[answer->detection_count++]);
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

static spisor_status detect(void *context, const runtime_install_detect_argument *argument,
                            runtime_install_detect_answer *answer, spisor_refusal *refusal) {
    static const char *const names[2] = {"portable", "cache"};
    const char *places[2];
    cJSON *operation_refusal = NULL;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, DETECT_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, DETECT_ANSWER_SHAPE, answer->detection_count)) {
        return spisor_refuse_shape(refusal, "install's detect");
    }
    status = check_item(argument->portable, argument->item, refusal);
    if (status == SPISOR_OK && !runtime_is_place(argument->cache)) {
        status = runtime_refuse_place(refusal, "cache");
    }
    if (status == SPISOR_OK) {
        status = check_manifest_packages(argument->manifest_packages, refusal);
    }
    places[0] = argument->portable;
    places[1] = argument->cache;
    if (status == SPISOR_OK) {
        status = refuse_built(item_call(names, places, 2, argument->item, argument->manifest_packages, &call), refusal);
    }
    return status != SPISOR_OK
               ? status
               : serve_over(call,
                            runtime_install_detect(member_of(call, "places"), argument->item,
                                                   member_of(call, "manifestPackages"), &operation_refusal),
                            &operation_refusal, fill_detect, answer, DETECT_ANSWER_SHAPE, refusal);
}

/** Adds `environment` to `call` as the JSON object runtime's path rules read, MALFORMED refused as such. */
static spisor_status add_environment(cJSON *call, const runtime_variable *environment, size_t count,
                                     spisor_refusal *refusal) {
    cJSON *json = NULL;
    spisor_status status = runtime_environment_json(environment, count, &json);
    if (status == SPISOR_MALFORMED) {
        return runtime_refuse_environment(refusal);
    }
    if (status == SPISOR_OK && !cJSON_AddItemToObject(call, "environment", json)) {
        cJSON_Delete(json);
        status = SPISOR_OUT_OF_MEMORY;
    }
    return status;
}

/** MALFORMED, refused, for a place of `names` that is not absolute; OK when every one is. */
static spisor_status check_places(const char *const *names, const char *const *places, size_t count,
                                  spisor_refusal *refusal) {
    for (size_t index = 0; index < count; index++) {
        if (!runtime_is_place(places[index])) {
            return runtime_refuse_place(refusal, names[index]);
        }
    }
    return SPISOR_OK;
}

/** check_value for an application, which must also carry a non-empty text id. */
static spisor_status check_application(const spisor_value *application, spisor_refusal *refusal) {
    const spisor_value *id;
    spisor_status status = check_value(application, SPISOR_VALUE_RECORD, 0, "application", refusal);
    if (status != SPISOR_OK) {
        return status;
    }
    id = spisor_value_member(application, "id", 2);
    return id != NULL && id->kind == SPISOR_VALUE_TEXT && id->length > 0
               ? SPISOR_OK
               : runtime_refuse_member(refusal, "application", HEADER);
}

static spisor_status fill_entry(const cJSON *answered, void *filled) {
    runtime_install_entry_answer *answer = filled;
    const cJSON *sequences = cJSON_GetObjectItemCaseSensitive(answered, "sequences");
    uint64_t *array;
    const cJSON *sequence;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status != SPISOR_OK || !runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(sequences),
                                                           sizeof *array, (void **)&array)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->written = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(answered, "written")) ? 1u : 0u;
    answer->runs_in_process = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(answered, "runsInProcess")) ? 1u : 0u;
    answer->sequences = array;
    cJSON_ArrayForEach(sequence, sequences) {
        array[answer->sequence_count++] = (uint64_t)sequence->valuedouble;
    }
    status = copy_text(&answer->storage, runtime_json_text(answered, "message"), &answer->detail);
    return status == SPISOR_OK ? copy_text(&answer->storage, runtime_json_text(answered, "fix"), &answer->fix) : status;
}

static const char *entry_language_of(const runtime_install_entry_argument *argument) {
    return spisor_has_shape(argument->size, SPISOR_SHAPE_THROUGH(runtime_install_entry_argument, language))
               ? argument->language
               : NULL;
}

/** The entry's call, {places: {state, cache}, loader: {id, application, home, language?}}. */
static spisor_status entry_call(const runtime_install_entry_argument *argument, cJSON **call) {
    static const char *const names[2] = {"state", "cache"};
    const char *places[2];
    cJSON *loader;
    spisor_status status;
    places[0] = argument->state;
    places[1] = argument->cache;
    *call = places_call(names, places, 2);
    loader = *call == NULL ? NULL : cJSON_AddObjectToObject(*call, "loader");
    status = loader != NULL && runtime_json_add_text(loader, "id", argument->loader) &&
                     runtime_json_add_text(loader, "home", argument->home) &&
                     runtime_json_add_text(loader, "language", entry_language_of(argument))
                 ? runtime_add_value_json(loader, "application", argument->application, SPISOR_VALUE_RECORD)
                 : SPISOR_OUT_OF_MEMORY;
    if (status != SPISOR_OK) {
        cJSON_Delete(*call);
        *call = NULL;
    }
    return status;
}

static spisor_status entry(void *context, const runtime_install_entry_argument *argument,
                           runtime_install_entry_answer *answer, spisor_refusal *refusal) {
    static const char *const names[3] = {"state", "cache", "loader home"};
    const char *places[3];
    cJSON *operation_refusal = NULL;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, ENTRY_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, ENTRY_ANSWER_SHAPE, answer->sequence_count)) {
        return spisor_refuse_shape(refusal, "install's entry");
    }
    places[0] = argument->state;
    places[1] = argument->cache;
    places[2] = argument->home;
    status = check_places(names, places, 3, refusal);
    if (status == SPISOR_OK && !runtime_is_text(argument->loader)) {
        status = runtime_refuse_member(refusal, "loader", HEADER);
    }
    if (status == SPISOR_OK && entry_language_of(argument) != NULL &&
        !runtime_catalog_is_language(entry_language_of(argument))) {
        status = runtime_refuse_member(refusal, "language", HEADER);
    }
    if (status == SPISOR_OK) {
        status = check_application(argument->application, refusal);
    }
    if (status == SPISOR_OK) {
        status = entry_call(argument, &call);
    }
    return status != SPISOR_OK ? status
                               : serve_over(call,
                                            runtime_install_entry(member_of(call, "places"), member_of(call, "loader"),
                                                                  &operation_refusal),
                                            &operation_refusal, fill_entry, answer, ENTRY_ANSWER_SHAPE, refusal);
}

/** A JavaScript runtime as install's runtime answers it, {name, version, executable, fetched, source}. */
static spisor_status fill_javascript(void **storage, const cJSON *json, runtime_install_javascript *javascript) {
    spisor_status status = copy_text(storage, runtime_json_text(json, "name"), &javascript->name);
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "version"), &javascript->version);
    }
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "executable"), &javascript->executable);
    }
    javascript->fetched = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "fetched")) ? 1u : 0u;
    javascript->source = index_of(SOURCES, 3, runtime_json_text(json, "source"));
    return status;
}

static spisor_status fill_runtime(const cJSON *answered, void *filled) {
    runtime_install_runtime_answer *answer = filled;
    spisor_status status = runtime_start_storage(&answer->storage);
    return status == SPISOR_OK ? fill_javascript(&answer->storage, answered, &answer->javascript) : status;
}

static spisor_status runtime_call(const runtime_install_runtime_argument *argument, cJSON **call,
                                  spisor_refusal *refusal) {
    spisor_status status;
    *call = cJSON_CreateObject();
    status = *call == NULL || !runtime_json_add_text(*call, "cache", argument->cache) ||
                     !runtime_json_add_text(*call, "platform", argument->platform)
                 ? SPISOR_OUT_OF_MEMORY
                 : add_environment(*call, argument->environment, argument->environment_count, refusal);
    if (status != SPISOR_OK) {
        cJSON_Delete(*call);
        *call = NULL;
    }
    return status;
}

static spisor_status runtime(void *context, const runtime_install_runtime_argument *argument,
                             runtime_install_runtime_answer *answer, spisor_refusal *refusal) {
    cJSON *operation_refusal = NULL;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, RUNTIME_SHAPE) ||
        !SPISOR_IS_EMPTY_ANSWER(answer, RUNTIME_ANSWER_SHAPE)) {
        return spisor_refuse_shape(refusal, "install's runtime");
    }
    if (!runtime_is_environment(argument->environment, argument->environment_count)) {
        return runtime_refuse_environment(refusal);
    }
    status = runtime_is_place(argument->cache) ? SPISOR_OK : runtime_refuse_place(refusal, "cache");
    if (status == SPISOR_OK && argument->platform != NULL && !runtime_is_platform_key(argument->platform)) {
        status = runtime_refuse_member(refusal, "platform", HEADER);
    }
    if (status == SPISOR_OK) {
        status = runtime_call(argument, &call, refusal);
    }
    return status != SPISOR_OK ? status
                               : serve_over(call,
                                            runtime_install_runtime(argument->cache, argument->platform,
                                                                    member_of(call, "environment"), &operation_refusal),
                                            &operation_refusal, fill_runtime, answer,
                                                         RUNTIME_ANSWER_SHAPE, refusal);
}

static spisor_status fill_application(const cJSON *answered, void *filled) {
    runtime_install_application_answer *answer = filled;
    const cJSON *unrecorded = cJSON_GetObjectItemCaseSensitive(answered, "unrecorded");
    spisor_status status = runtime_start_storage(&answer->storage);
    answer->operation = index_of(OPERATIONS, 3, runtime_json_text(answered, "operation"));
    if (status == SPISOR_OK) {
        status = copy_text(&answer->storage, runtime_json_text(answered, "version"), &answer->version);
    }
    if (status == SPISOR_OK) {
        status = copy_text(&answer->storage, runtime_json_text(unrecorded, "message"), &answer->unrecorded_detail);
    }
    return status == SPISOR_OK
               ? copy_text(&answer->storage, runtime_json_text(unrecorded, "fix"), &answer->unrecorded_fix)
               : status;
}

static spisor_status application(void *context, const runtime_install_application_argument *argument,
                                 runtime_install_application_answer *answer, spisor_refusal *refusal) {
    static const char *const names[3] = {"portable", "state", "cache"};
    const char *places[3];
    cJSON *operation_refusal = NULL;
    cJSON *call;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, APPLICATION_SHAPE) ||
        !SPISOR_IS_EMPTY_ANSWER(answer, APPLICATION_ANSWER_SHAPE)) {
        return spisor_refuse_shape(refusal, "install's application");
    }
    places[0] = argument->portable;
    places[1] = argument->state;
    places[2] = argument->cache;
    status = check_places(names, places, 3, refusal);
    if (status == SPISOR_OK && !runtime_is_text(argument->loader)) {
        status = runtime_refuse_member(refusal, "loader", HEADER);
    }
    if (status == SPISOR_OK && argument->operation != RUNTIME_INSTALL_UPDATE &&
        argument->operation != RUNTIME_INSTALL_REMOVE) {
        status = runtime_refuse_member(refusal, "operation", HEADER);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    call = places_call(names, places, 3);
    if (call != NULL && (!runtime_json_add_text(call, "loader", argument->loader) ||
                         !runtime_json_add_text(call, "operation", OPERATIONS[argument->operation]))) {
        cJSON_Delete(call);
        call = NULL;
    }
    if (call == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return serve_over(call,
                      runtime_install_operate_application(member_of(call, "places"), argument->loader,
                                                  OPERATIONS[argument->operation], &operation_refusal),
                      &operation_refusal, fill_application, answer, APPLICATION_ANSWER_SHAPE, refusal);
}

static spisor_status fill_refused_commands(void **storage, const cJSON *array,
                                           const runtime_install_refused_command **filled, size_t *count) {
    runtime_install_refused_command *commands;
    const cJSON *refused;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(array), sizeof *commands,
                                    (void **)&commands)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    *filled = commands;
    cJSON_ArrayForEach(refused, array) {
        runtime_install_refused_command *command = &commands[(*count)++];
        if (!runtime_storage_copy(storage, runtime_json_text(refused, "name"), &command->name) ||
            !runtime_storage_copy(storage, runtime_json_text(refused, "detail"), &command->detail) ||
            !runtime_storage_copy(storage, runtime_json_text(refused, "fix"), &command->fix)) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

spisor_status runtime_fill_register_answer(const cJSON *answered, void *filled) {
    runtime_install_register_loader_answer *answer = filled;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status == SPISOR_OK) {
        status = runtime_storage_provenance(&answer->storage, cJSON_GetObjectItemCaseSensitive(answered, "provenance"),
                                            &answer->provenance);
    }
    if (status == SPISOR_OK &&
        !runtime_storage_texts(&answer->storage, cJSON_GetObjectItemCaseSensitive(answered, "commands"),
                               &answer->commands, &answer->command_count)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    return status == SPISOR_OK ? fill_refused_commands(&answer->storage,
                                                       cJSON_GetObjectItemCaseSensitive(answered, "refusedCommands"),
                                                       &answer->refused_commands, &answer->refused_command_count)
                               : status;
}

static spisor_status register_loader_call(const runtime_install_register_loader_argument *argument,
                                          const char *const *names, const char *const *places, cJSON **call,
                                          spisor_refusal *refusal) {
    spisor_status status;
    *call = places_call(names, places, 3);
    status = *call == NULL || !runtime_json_add_text(*call, "id", argument->id) ||
                     !runtime_json_add_text(*call, "version", argument->version)
                 ? SPISOR_OUT_OF_MEMORY
                 : add_environment(*call, argument->environment, argument->environment_count, refusal);
    if (status != SPISOR_OK) {
        cJSON_Delete(*call);
        *call = NULL;
    }
    return status;
}

static spisor_status register_loader(void *context, const runtime_install_register_loader_argument *argument,
                                     runtime_install_register_loader_answer *answer, spisor_refusal *refusal) {
    static const char *const names[3] = {"portable", "state", "cache"};
    const char *places[3];
    cJSON *operation_refusal = NULL;
    cJSON *call = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, REGISTER_LOADER_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, REGISTER_LOADER_ANSWER_SHAPE,
                                         answer->command_count | answer->refused_command_count)) {
        return spisor_refuse_shape(refusal, "install's register_loader");
    }
    if (!runtime_is_environment(argument->environment, argument->environment_count)) {
        return runtime_refuse_environment(refusal);
    }
    places[0] = argument->portable;
    places[1] = argument->state;
    places[2] = argument->cache;
    status = check_places(names, places, 3, refusal);
    if (status == SPISOR_OK && (!runtime_is_text(argument->id) || !runtime_is_text(argument->version))) {
        status = runtime_refuse_member(refusal, runtime_is_text(argument->id) ? "version" : "loader id", HEADER);
    }
    if (status == SPISOR_OK) {
        status = register_loader_call(argument, names, places, &call, refusal);
    }
    return status != SPISOR_OK ? status
                               : serve_over(call,
                                            runtime_install_register_loader(member_of(call, "places"),
                                                                            member_of(call, "environment"),
                                                                            argument->id, argument->version,
                                                                            &operation_refusal),
                                            &operation_refusal,
                                                         runtime_fill_register_answer, answer,
                                                         REGISTER_LOADER_ANSWER_SHAPE, refusal);
}

static spisor_status copy_member(void **storage, const cJSON *answered, const char *name, const char **copy) {
    return copy_text(storage, runtime_json_text(answered, name), copy);
}

static uint32_t is_true(const cJSON *answered, const char *name) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(answered, name)) ? 1u : 0u;
}

#define BY_ID_TEXT_COUNT 12

static spisor_status fill_dispute(void **storage, const cJSON *json, void *row) {
    runtime_identity_dispute *dispute = row;
    spisor_status status = copy_member(storage, json, "account", &dispute->account);
    if (status == SPISOR_OK) {
        status = copy_member(storage, json, "recordedNumber", &dispute->recorded_number);
    }
    if (status == SPISOR_OK) {
        status = copy_member(storage, json, "offeredNumber", &dispute->offered_number);
    }
    return status == SPISOR_OK ? copy_member(storage, json, "accept", &dispute->accept) : status;
}

static spisor_status fill_rows(void **storage, const cJSON *array, size_t width,
                               spisor_status (*fill)(void **storage, const cJSON *json, void *row), void **rows,
                               size_t *count);

static spisor_status fill_verdict(void **storage, const cJSON *json, void *row) {
    runtime_identity_verdict *verdict = row;
    verdict->admitted = is_true(json, "admitted");
    spisor_status status = copy_member(storage, json, "home", &verdict->home);
    if (status == SPISOR_OK) {
        status = copy_member(storage, json, "code", &verdict->code);
    }
    return status == SPISOR_OK ? copy_member(storage, json, "detail", &verdict->detail) : status;
}

static spisor_status fill_by_id(const cJSON *answered, void *filled) {
    static const char *const names[BY_ID_TEXT_COUNT] = {"id",         "name",    "fullName",   "releaseHome",
                                                        "trueTip",    "recordedTip", "offeredTip", "version",
                                                        "commit",     "sha256",  "cacheProblem", "trustStart"};
    runtime_install_by_id_answer *answer = filled;
    const char **copies[BY_ID_TEXT_COUNT] = {&answer->id,          &answer->name,         &answer->full_name,
                                             &answer->release_home, &answer->true_tip,    &answer->recorded_tip,
                                             &answer->offered_tip, &answer->version,      &answer->commit,
                                             &answer->sha256,      &answer->cache_problem, &answer->trust_start};
    spisor_status status = runtime_start_storage(&answer->storage);
    for (size_t index = 0; status == SPISOR_OK && index < BY_ID_TEXT_COUNT; index++) {
        status = copy_member(&answer->storage, answered, names[index], copies[index]);
    }
    if (status == SPISOR_OK &&
        !runtime_storage_texts(&answer->storage, cJSON_GetObjectItemCaseSensitive(answered, "homes"), &answer->homes,
                               &answer->home_count)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    const cJSON *verdicts = cJSON_GetObjectItemCaseSensitive(answered, "verdicts");
    if (status == SPISOR_OK && verdicts != NULL) {
        status = fill_rows(&answer->storage, verdicts, sizeof(runtime_identity_verdict), fill_verdict,
                           (void **)&answer->verdicts, &answer->verdict_count);
    }
    const cJSON *disputes = cJSON_GetObjectItemCaseSensitive(answered, "disputes");
    if (status == SPISOR_OK && disputes != NULL) {
        status = fill_rows(&answer->storage, disputes, sizeof(runtime_identity_dispute), fill_dispute,
                           (void **)&answer->disputes, &answer->dispute_count);
    }
    answer->needs_rewrite_acceptance = is_true(answered, "needsRewriteAcceptance");
    answer->sole_offer = is_true(answered, "soleOffer");
    answer->unwitnessed = is_true(answered, "unwitnessed");
    answer->needs_number_acceptance = is_true(answered, "needsNumberAcceptance");
    return status;
}

/** OK for a git id, MALFORMED for no id or another text; a local id is the operation's to refuse. */
static spisor_status check_by_id_id(const char *id, spisor_refusal *refusal) {
    runtime_identity_kind kind = runtime_is_text(id) ? runtime_identity_kind_of(id) : RUNTIME_IDENTITY_NOT_AN_ID;
    if (kind == RUNTIME_IDENTITY_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return kind == RUNTIME_IDENTITY_NOT_AN_ID ? runtime_refuse_member(refusal, "id", HEADER) : SPISOR_OK;
}

/** Whether every optional text of the argument is NULL or not empty, and `at` holds texts. */
static int are_optional_texts(const runtime_install_by_id_argument *argument) {
    const char *const optional[3] = {argument->version, argument->accept_rewrite, argument->accept_number};
    for (size_t index = 0; index < 3; index++) {
        if (optional[index] != NULL && optional[index][0] == '\0') {
            return 0;
        }
    }
    return argument->at_count == 0 || runtime_are_texts(argument->at, argument->at_count, 0);
}

/** Serves byId, its answer filled before the answer is handed back whenever there is one to fill. */
static spisor_status serve_by_id(const runtime_install_by_id_argument *argument, runtime_install_by_id_answer *answer,
                                 spisor_refusal *refusal) {
    cJSON *operation_refusal = NULL;
    runtime_install_by_id_request request = {argument->id,     argument->at,          argument->at_count,
                                             argument->cache,  argument->plugin_directory, argument->version,
                                             argument->accept_rewrite, argument->accept_number};
    cJSON *answered = runtime_install_by_id(&request, fill_by_id, answer, &operation_refusal);
    spisor_status status = SPISOR_OK;
    if (answered == NULL) {
        runtime_release_stored_answer(answer, BY_ID_ANSWER_SHAPE);
        status = runtime_refuse_json(refusal, operation_refusal);
    } else if (answer->storage == NULL) {
        status = fill_by_id(answered, answer);
        if (status != SPISOR_OK) {
            runtime_release_stored_answer(answer, BY_ID_ANSWER_SHAPE);
        }
    }
    cJSON_Delete(answered);
    return status;
}

static spisor_status by_id(void *context, const runtime_install_by_id_argument *argument,
                           runtime_install_by_id_answer *answer, spisor_refusal *refusal) {
    static const char *const names[2] = {"cache", "plugin directory"};
    const char *places[2];
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, BY_ID_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, BY_ID_ANSWER_SHAPE,
                                        answer->home_count | answer->verdict_count | answer->dispute_count)) {
        return spisor_refuse_shape(refusal, "install's by_id");
    }
    places[0] = argument->cache;
    places[1] = argument->plugin_directory;
    status = check_places(names, places, 2, refusal);
    if (status == SPISOR_OK) {
        status = check_by_id_id(argument->id, refusal);
    }
    if (status == SPISOR_OK && (!are_optional_texts(argument) || (argument->at_count > 0 && argument->at == NULL))) {
        status = runtime_refuse_member(refusal, "at, version, accepted rewrite or accepted number", HEADER);
    }
    return status != SPISOR_OK ? status : serve_by_id(argument, answer, refusal);
}

typedef spisor_status (*row_filler)(void **storage, const cJSON *json, void *row);

/** Each element of `array` as a zeroed row of `width` bytes in the storage, filled by `fill`. */
static spisor_status fill_rows(void **storage, const cJSON *array, size_t width, row_filler fill, void **rows,
                               size_t *count) {
    char *taken;
    const cJSON *json;
    spisor_status status = SPISOR_OK;
    *count = 0;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(array), width, (void **)&taken)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    *rows = taken;
    cJSON_ArrayForEach(json, array) {
        if (status == SPISOR_OK) {
            char *row = taken + width * (*count)++;
            memset(row, 0, width);
            status = fill(storage, json, row);
        }
    }
    return status;
}

static spisor_status copy_texts(void **storage, const cJSON *array, const char *const **texts, size_t *count) {
    return runtime_storage_texts(storage, array, texts, count) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

static spisor_status fill_unavailable_under(void **storage, const cJSON *json, runtime_install_unavailable *row,
                                            const char *id_name) {
    spisor_status status = copy_text(storage, runtime_json_text(json, id_name), &row->id);
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "message"), &row->detail);
    }
    return status == SPISOR_OK ? copy_text(storage, runtime_json_text(json, "fix"), &row->fix) : status;
}

static spisor_status fill_unavailable(void **storage, const cJSON *json, void *row) {
    return fill_unavailable_under(storage, json, row, "id");
}

static spisor_status fill_method_unavailable(void **storage, const cJSON *json, void *row) {
    return fill_unavailable_under(storage, json, row, "method");
}

static spisor_status fill_fetched(void **storage, const cJSON *json, void *row) {
    runtime_item_version *fetched = row;
    spisor_status status = copy_text(storage, runtime_json_text(json, "id"), &fetched->id);
    return status == SPISOR_OK ? copy_text(storage, runtime_json_text(json, "version"), &fetched->version) : status;
}

static spisor_status fill_origin(void **storage, const cJSON *json, runtime_install_origin *origin) {
    spisor_status status = copy_text(storage, runtime_json_text(json, "method"), &origin->package.method);
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "package"), &origin->package.name);
    }
    if (status == SPISOR_OK) {
        status = runtime_storage_value(storage, cJSON_GetObjectItemCaseSensitive(json, "options"),
                                       &origin->package.options);
    }
    return status == SPISOR_OK ? copy_text(storage, runtime_json_text(json, "version"), &origin->version) : status;
}

static spisor_status fill_settled_application(void **storage, const cJSON *json, void *row) {
    static const char *const states[] = {NULL, "installed", "detected", "missing", "skipped", "failed", "unavailable"};
    runtime_install_application *application = row;
    void *unavailable = NULL;
    spisor_status status = copy_text(storage, runtime_json_text(json, "id"), &application->id);
    application->state = index_of(states, 7, runtime_json_text(json, "state"));
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "installedThrough"), &application->installed_through);
    }
    if (status == SPISOR_OK) {
        status = fill_origin(storage, cJSON_GetObjectItemCaseSensitive(json, "origin"), &application->origin);
    }
    if (status == SPISOR_OK) {
        status = copy_texts(storage, cJSON_GetObjectItemCaseSensitive(json, "offered"), &application->offered,
                            &application->offered_count);
    }
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "flag"), &application->flag);
    }
    if (status == SPISOR_OK) {
        status = fill_rows(storage, cJSON_GetObjectItemCaseSensitive(json, "unavailable"),
                           sizeof(runtime_install_unavailable), fill_method_unavailable, &unavailable,
                           &application->unavailable_count);
        application->unavailable = unavailable;
    }
    return status;
}

static spisor_status fill_loader_entry(void **storage, const cJSON *entry, runtime_install_loader *loader) {
    spisor_status status = copy_text(storage, runtime_json_text(entry, "message"), &loader->entry_detail);
    loader->entry_written = is_true(entry, "written");
    loader->entry_runs_in_process = is_true(entry, "runsInProcess");
    return status == SPISOR_OK ? copy_text(storage, runtime_json_text(entry, "fix"), &loader->entry_fix) : status;
}

static spisor_status fill_loader(void **storage, const cJSON *json, void *row) {
    runtime_install_loader *loader = row;
    spisor_status status = copy_text(storage, runtime_json_text(json, "id"), &loader->id);
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "application"), &loader->application);
    }
    if (status == SPISOR_OK) {
        status = copy_text(storage, runtime_json_text(json, "home"), &loader->home);
    }
    if (status == SPISOR_OK) {
        status = copy_texts(storage, cJSON_GetObjectItemCaseSensitive(json, "commands"), &loader->commands,
                            &loader->command_count);
    }
    if (status == SPISOR_OK) {
        status = fill_refused_commands(storage, cJSON_GetObjectItemCaseSensitive(json, "refusedCommands"),
                                       &loader->refused_commands, &loader->refused_command_count);
    }
    return status == SPISOR_OK ? fill_loader_entry(storage, cJSON_GetObjectItemCaseSensitive(json, "entry"), loader)
                               : status;
}

static spisor_status fill_missing(void **storage, const cJSON *json, void *row) {
    runtime_install_missing *missing = row;
    spisor_status status = copy_text(storage, runtime_json_text(json, "application"), &missing->application);
    return status == SPISOR_OK ? copy_texts(storage, cJSON_GetObjectItemCaseSensitive(json, "methods"),
                                            &missing->methods, &missing->method_count)
                               : status;
}

/** The report member `name`'s rows, each of `width` bytes filled by `fill`, into `*rows` and `*count`. */
static spisor_status fill_report_rows(runtime_install_ecosystem_answer *answer, const cJSON *report, const char *name,
                                      size_t width, row_filler fill, const void **rows, size_t *count) {
    void *filled = NULL;
    spisor_status status = fill_rows(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, name), width, fill,
                                     &filled, count);
    *rows = filled;
    return status;
}

static spisor_status fill_ecosystem_rows(runtime_install_ecosystem_answer *answer, const cJSON *report) {
    const void *rows[5] = {NULL, NULL, NULL, NULL, NULL};
    spisor_status status = fill_report_rows(answer, report, "installed", sizeof(runtime_item_version),
                                            fill_fetched, &rows[0], &answer->installed_count);
    if (status == SPISOR_OK) {
        status = fill_report_rows(answer, report, "unavailable", sizeof(runtime_install_unavailable),
                                  fill_unavailable, &rows[1], &answer->unavailable_count);
    }
    if (status == SPISOR_OK) {
        status = fill_report_rows(answer, report, "applications", sizeof(runtime_install_application),
                                  fill_settled_application, &rows[2], &answer->application_count);
    }
    if (status == SPISOR_OK) {
        status = fill_report_rows(answer, report, "loaders", sizeof(runtime_install_loader), fill_loader, &rows[3],
                                  &answer->loader_count);
    }
    if (status == SPISOR_OK) {
        status = fill_report_rows(answer, report, "missing", sizeof(runtime_install_missing), fill_missing,
                                  &rows[4], &answer->missing_count);
    }
    answer->installed = rows[0];
    answer->unavailable = rows[1];
    answer->applications = rows[2];
    answer->loaders = rows[3];
    answer->missing = rows[4];
    return status;
}

static spisor_status fill_acquired(void **storage, const cJSON *javascript, const runtime_install_javascript **filled) {
    runtime_install_javascript *acquired;
    if (javascript == NULL) {
        return SPISOR_OK;
    }
    acquired = runtime_storage_take(storage, sizeof *acquired);
    if (acquired == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    memset(acquired, 0, sizeof *acquired);
    *filled = acquired;
    return fill_javascript(storage, javascript, acquired);
}

static spisor_status fill_offered_host(void **storage, const cJSON *json, void *row) {
    runtime_install_offered_host *offered = row;
    spisor_status status = copy_text(storage, runtime_json_text(json, "id"), &offered->id);
    return status == SPISOR_OK ? copy_text(storage, runtime_json_text(json, "label"), &offered->label) : status;
}

/** What an ecosystem install fills: its answer, and the offered hosts, which that answer's storage holds. */
typedef struct ecosystem_filling {
    runtime_install_ecosystem_answer *answer;
    runtime_install_host_choice *hosts;
} ecosystem_filling;

static void release_filled(ecosystem_filling *filling) {
    runtime_release_stored_answer(filling->answer, ECOSYSTEM_ANSWER_SHAPE);
    filling->hosts->offered = NULL;
    filling->hosts->offered_count = 0;
}

/** Fills the answer from the report, replacing what an earlier take of the same install filled. */
static spisor_status fill_ecosystem(const cJSON *report, void *filled) {
    ecosystem_filling *filling = filled;
    runtime_install_ecosystem_answer *answer = filling->answer;
    spisor_status status;
    const void *offered = NULL;
    release_filled(filling);
    status = runtime_start_storage(&answer->storage);
    if (status == SPISOR_OK) {
        status = fill_ecosystem_rows(answer, report);
    }
    if (status == SPISOR_OK) {
        status = fill_report_rows(answer, report, "offeredHosts", sizeof(runtime_install_offered_host),
                                  fill_offered_host, &offered, &filling->hosts->offered_count);
        filling->hosts->offered = offered;
    }
    if (status == SPISOR_OK) {
        status = copy_texts(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "cached"), &answer->cached,
                            &answer->cached_count);
    }
    if (status == SPISOR_OK) {
        status = copy_texts(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "enabled"), &answer->enabled,
                            &answer->enabled_count);
    }
    return status == SPISOR_OK ? fill_acquired(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "javascript"),
                                               &answer->javascript)
                               : status;
}

static int are_choices(const runtime_install_choice *choices, size_t count) {
    if (count > 0 && choices == NULL) {
        return 0;
    }
    for (size_t index = 0; index < count; index++) {
        if (!runtime_is_text(choices[index].application) || !runtime_is_text(choices[index].method)) {
            return 0;
        }
    }
    return 1;
}

static int has_approved_commands(const runtime_install_ecosystem_argument *argument) {
    return spisor_has_shape(argument->size,
                            SPISOR_SHAPE_THROUGH(runtime_install_ecosystem_argument, approved_command_count));
}

static int are_sources_recorded(const runtime_install_ecosystem_argument *argument) {
    return spisor_has_shape(argument->size,
                            SPISOR_SHAPE_THROUGH(runtime_install_ecosystem_argument, are_sources_recorded)) &&
           argument->are_sources_recorded != 0;
}

static spisor_status check_ecosystem(const runtime_install_ecosystem_argument *argument, const char *const *names,
                                     const char *const *places, spisor_refusal *refusal) {
    spisor_status status = check_places(names, places, 3, refusal);
    if (status == SPISOR_OK && !runtime_catalog_are_sources(argument->sources, argument->source_count)) {
        status = runtime_refuse_member(refusal, "sources", HEADER);
    }
    if (status == SPISOR_OK && !are_choices(argument->choices, argument->choice_count)) {
        status = runtime_refuse_member(refusal, "choices", HEADER);
    }
    if (status == SPISOR_OK && (!runtime_are_arguments(argument->defaults, argument->default_count) ||
                                !runtime_are_arguments(argument->requested, argument->requested_count))) {
        status = runtime_refuse_member(refusal, "default or requested plugins", HEADER);
    }
    if (status == SPISOR_OK && has_approved_commands(argument) &&
        !runtime_are_arguments(argument->approved_commands, argument->approved_command_count)) {
        status = runtime_refuse_member(refusal, "approved commands", HEADER);
    }
    if (status == SPISOR_OK && argument->platform != NULL && !runtime_is_platform_key(argument->platform)) {
        status = runtime_refuse_member(refusal, "platform", HEADER);
    }
    return status;
}

static int add_choices(cJSON *call, const runtime_install_choice *choices, size_t count) {
    cJSON *object = cJSON_AddObjectToObject(call, "choices");
    for (size_t index = 0; object != NULL && index < count; index++) {
        if (!runtime_json_add_text(object, choices[index].application, choices[index].method)) {
            return 0;
        }
    }
    return object != NULL;
}

static int add_ecosystem_members(cJSON *call, const runtime_install_ecosystem_argument *argument) {
    return runtime_catalog_add_sources(call, argument->sources, argument->source_count) == SPISOR_OK &&
           add_choices(call, argument->choices, argument->choice_count) &&
           add_texts(call, "defaults", argument->defaults, argument->default_count) &&
           add_texts(call, "requested", argument->requested, argument->requested_count) &&
           (!has_approved_commands(argument) ||
            add_texts(call, "approvedCommands", argument->approved_commands, argument->approved_command_count)) &&
           cJSON_AddBoolToObject(call, "areSourcesRecorded", are_sources_recorded(argument)) != NULL;
}

/** The ecosystem's call, its environment read first so a malformed one is refused before the call is built. */
static spisor_status ecosystem_call(const runtime_install_ecosystem_argument *argument, const char *const *names,
                                    const char *const *places, cJSON **call, spisor_refusal *refusal) {
    cJSON *environment = NULL;
    spisor_status status = runtime_environment_json(argument->environment, argument->environment_count, &environment);
    if (status == SPISOR_MALFORMED) {
        return runtime_refuse_environment(refusal);
    }
    *call = status == SPISOR_OK ? places_call(names, places, 3) : NULL;
    if (*call == NULL || !cJSON_AddItemToObject(*call, "environment", environment)) {
        cJSON_Delete(environment);
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (status == SPISOR_OK && !add_ecosystem_members(*call, argument)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(*call);
        *call = NULL;
    }
    return status;
}

/** Serves ecosystem, its answer filled before the running versions are recorded, the install's last write. */
static spisor_status serve_ecosystem(cJSON *call, const char *platform, ecosystem_filling *filling,
                                     spisor_refusal *refusal) {
    cJSON *operation_refusal = NULL;
    runtime_install_ecosystem_request request = {cJSON_GetObjectItemCaseSensitive(call, "sources"),
                                                 cJSON_GetObjectItemCaseSensitive(call, "places"),
                                                 cJSON_GetObjectItemCaseSensitive(call, "environment"),
                                                 cJSON_GetObjectItemCaseSensitive(call, "choices"),
                                                 cJSON_GetObjectItemCaseSensitive(call, "defaults"),
                                                 cJSON_GetObjectItemCaseSensitive(call, "requested"),
                                                 platform,
                                                 cJSON_GetObjectItemCaseSensitive(call, "approvedCommands"),
                                                 cJSON_GetObjectItemCaseSensitive(call, "hosts"),
                                                 cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(call,
                                                                                              "areSourcesRecorded"))};
    cJSON *answered = runtime_install_ecosystem(&request, fill_ecosystem, filling, &operation_refusal);
    spisor_status status = SPISOR_OK;
    cJSON_Delete(call);
    if (answered == NULL) {
        release_filled(filling);
        status = runtime_refuse_json(refusal, operation_refusal);
    } else if (filling->answer->storage == NULL) {
        status = fill_ecosystem(answered, filling);
        if (status != SPISOR_OK) {
            release_filled(filling);
        }
    }
    cJSON_Delete(answered);
    return status;
}

spisor_status runtime_install_ecosystem_with_hosts(const runtime_install_ecosystem_argument *argument,
                                                   runtime_install_host_choice *hosts,
                                                   runtime_install_ecosystem_answer *answer, spisor_refusal *refusal) {
    ecosystem_filling filling = {answer, hosts};
    static const char *const names[3] = {"portable", "state", "cache"};
    const char *places[3];
    cJSON *call = NULL;
    spisor_status status;
    if (argument == NULL || !spisor_has_shape(argument->size, ECOSYSTEM_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, ECOSYSTEM_ANSWER_SHAPE,
                                         answer->installed_count | answer->cached_count | answer->unavailable_count |
                                         answer->enabled_count | answer->application_count | answer->loader_count |
                                         answer->missing_count)) {
        return spisor_refuse_shape(refusal, "install's ecosystem");
    }
    if (!runtime_is_environment(argument->environment, argument->environment_count)) {
        return runtime_refuse_environment(refusal);
    }
    places[0] = argument->portable;
    places[1] = argument->state;
    places[2] = argument->cache;
    status = check_ecosystem(argument, names, places, refusal);
    if (status == SPISOR_OK && !runtime_are_arguments(hosts->chosen, hosts->chosen_count)) {
        status = runtime_refuse_member(refusal, "chosen hosts", HEADER);
    }
    if (status == SPISOR_OK) {
        status = ecosystem_call(argument, names, places, &call, refusal);
    }
    if (status == SPISOR_OK && !add_texts(call, "hosts", hosts->chosen, hosts->chosen_count)) {
        cJSON_Delete(call);
        status = SPISOR_OUT_OF_MEMORY;
    }
    return status != SPISOR_OK ? status : serve_ecosystem(call, argument->platform, &filling, refusal);
}

static spisor_status ecosystem(void *context, const runtime_install_ecosystem_argument *argument,
                               runtime_install_ecosystem_answer *answer, spisor_refusal *refusal) {
    runtime_install_host_choice hosts = {NULL, 0, NULL, 0};
    (void)context;
    return runtime_install_ecosystem_with_hosts(argument, &hosts, answer, refusal);
}

static spisor_status fill_plugins(const cJSON *report, void *filled) {
    runtime_install_plugins_answer *answer = filled;
    void *installed = NULL;
    void *unavailable = NULL;
    spisor_status status = runtime_start_storage(&answer->storage);
    if (status == SPISOR_OK) {
        status = fill_rows(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "installed"),
                           sizeof(runtime_item_version), fill_fetched, &installed, &answer->installed_count);
        answer->installed = installed;
    }
    if (status == SPISOR_OK) {
        status = fill_rows(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "unavailable"),
                           sizeof(runtime_install_unavailable), fill_unavailable, &unavailable,
                           &answer->unavailable_count);
        answer->unavailable = unavailable;
    }
    if (status == SPISOR_OK) {
        status = copy_texts(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "cached"), &answer->cached,
                            &answer->cached_count);
    }
    if (status == SPISOR_OK) {
        status = copy_texts(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "enabled"), &answer->enabled,
                            &answer->enabled_count);
    }
    return status == SPISOR_OK ? fill_acquired(&answer->storage, cJSON_GetObjectItemCaseSensitive(report, "javascript"),
                                               &answer->javascript)
                               : status;
}

static int are_plugin_ids(const char *const *plugins, size_t count) {
    for (size_t index = 0; plugins != NULL && index < count; index++) {
        if (!runtime_is_text(plugins[index])) {
            return 0;
        }
    }
    return plugins != NULL && count > 0;
}

static spisor_status check_plugins(const runtime_install_plugins_argument *argument, const char *const *names,
                                   const char *const *places, spisor_refusal *refusal) {
    spisor_status status = check_places(names, places, 3, refusal);
    if (status == SPISOR_OK && argument->host != NULL) {
        status = runtime_check_host_id(refusal, argument->host, HEADER);
    }
    if (status == SPISOR_OK && !are_plugin_ids(argument->plugins, argument->plugin_count)) {
        status = runtime_refuse_member(refusal, "plugins", HEADER);
    }
    return status;
}

/** The plugins' call {places, environment, plugins}, its environment already checked; NULL when memory runs out. */
static cJSON *plugins_call(const runtime_install_plugins_argument *argument, const char *const *names,
                           const char *const *places, spisor_refusal *refusal) {
    cJSON *call = places_call(names, places, 3);
    if (call == NULL || add_environment(call, argument->environment, argument->environment_count, refusal) != SPISOR_OK ||
        !add_texts(call, "plugins", argument->plugins, argument->plugin_count)) {
        cJSON_Delete(call);
        return NULL;
    }
    return call;
}

static spisor_status plugins(void *context, const runtime_install_plugins_argument *argument,
                             runtime_install_plugins_answer *answer, spisor_refusal *refusal) {
    static const char *const names[3] = {"portable", "state", "cache"};
    const char *places[3];
    cJSON *operation_refusal = NULL;
    cJSON *call;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, PLUGINS_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, PLUGINS_ANSWER_SHAPE,
                                         answer->installed_count | answer->cached_count | answer->unavailable_count |
                                         answer->enabled_count)) {
        return spisor_refuse_shape(refusal, "install's plugins");
    }
    if (!runtime_is_environment(argument->environment, argument->environment_count)) {
        return runtime_refuse_environment(refusal);
    }
    places[0] = argument->portable;
    places[1] = argument->state;
    places[2] = argument->cache;
    status = check_plugins(argument, names, places, refusal);
    if (status != SPISOR_OK) {
        return status;
    }
    call = plugins_call(argument, names, places, refusal);
    if (call == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    runtime_install_plugins_request request = {member_of(call, "places"), member_of(call, "environment"),
                                               argument->host == NULL ? RUNTIME_ECOSYSTEM_HOST_ID : argument->host,
                                               member_of(call, "plugins"), NULL, NULL};
    cJSON *answered = runtime_install_plugins(&request, &operation_refusal);
    return serve_over(call, answered, &operation_refusal, fill_plugins, answer, PLUGINS_ANSWER_SHAPE, refusal);
}

static void release_warnings_answer(void *context, runtime_install_warnings_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, WARNINGS_ANSWER_SHAPE);
}

static void release_packages_answer(void *context, runtime_install_packages_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, PACKAGES_ANSWER_SHAPE);
}

static void release_plan_answer(void *context, runtime_install_plan_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, PLAN_ANSWER_SHAPE);
}

static void release_detect_answer(void *context, runtime_install_detect_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, DETECT_ANSWER_SHAPE);
}

static void release_entry_answer(void *context, runtime_install_entry_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, ENTRY_ANSWER_SHAPE);
}

static void release_runtime_answer(void *context, runtime_install_runtime_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, RUNTIME_ANSWER_SHAPE);
}

static void release_application_answer(void *context, runtime_install_application_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, APPLICATION_ANSWER_SHAPE);
}

static void release_register_loader_answer(void *context, runtime_install_register_loader_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, REGISTER_LOADER_ANSWER_SHAPE);
}

static void release_by_id_answer(void *context, runtime_install_by_id_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, BY_ID_ANSWER_SHAPE);
}

static void release_ecosystem_answer(void *context, runtime_install_ecosystem_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, ECOSYSTEM_ANSWER_SHAPE);
}

static void release_plugins_answer(void *context, runtime_install_plugins_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, PLUGINS_ANSWER_SHAPE);
}

static const runtime_install_definition definition = {
    sizeof(runtime_install_definition),
    NULL,
    warnings,
    packages,
    plan,
    detect,
    entry,
    runtime,
    application,
    register_loader,
    by_id,
    ecosystem,
    release_warnings_answer,
    release_packages_answer,
    release_plan_answer,
    release_detect_answer,
    release_entry_answer,
    release_runtime_answer,
    release_application_answer,
    release_register_loader_answer,
    release_by_id_answer,
    release_ecosystem_answer,
    spisor_release_refusal,
    plugins,
    release_plugins_answer,
};

RUNTIME_DEFINITION_API const void *runtime_install_definition_of(void) {
    return &definition;
}
