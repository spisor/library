#ifndef RUNTIME_PUBLIC_HOSTS_H
#define RUNTIME_PUBLIC_HOSTS_H

/**
 * @file
 * runtime's `hosts.2` service: what every start of a host does to register it and request its commands, the hosts
 * registered, a host's removal, the provenance an application's registration records, the whole start of a host
 * that runs its plugins in a language layer, and how to start each layer a loader's plugins run in. A size-prefixed
 * struct is read only up to its `size`. Text the caller hands in is NUL-terminated UTF-8 borrowed for the call; what an
 * answer or a refusal points at is the provider's until the release for its kind. A place is an absolute directory, as
 * places' `resolve` answers it, and a host id a plain file name.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/changes.h"
#include "runtime/definition.h"
#include "runtime/environment.h"
#include "runtime/install.h"
#include "runtime/item_version.h"
#include "runtime/places.h"
#include "runtime/registry.h"
#include "runtime/updates.h"
#include "spisor/status.h"
#include "spisor/value.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A command a host asks for: `name` the name it asks for, `target` the absolute path of the program its shim runs, and
 * `arguments` the `argument_count` arguments the shim always passes before the caller's. An element of an array, so it
 * has no size.
 */
typedef struct runtime_hosts_command {
    const char *name;
    const char *target;
    const char *const *arguments;
    size_t argument_count;
} runtime_hosts_command;

/**
 * The host `registration` names to register in the `state` place, its provenance the one its first start records, and
 * its `command_count` commands to request in the user's `environment`, whose HOME, or USERPROFILE on Windows, is
 * where the shims' PATH entry goes. `requires_command` of the registration decides whether a refused command refuses
 * the whole start. `portable` and `cache` are the other two folders of the install that asked a native host's program
 * to register itself, as it handed them over; both NULL for a host no install stored, which a program that lies in a
 * native host's bundle is not: it is refused without them. They are never looked for in the environment. First shape
 * ends at `cache`.
 */
typedef struct runtime_hosts_register_argument {
    uint32_t size;
    const char *state;
    const runtime_registration *registration;
    const runtime_hosts_command *commands;
    size_t command_count;
    const runtime_variable *environment;
    size_t environment_count;
    const char *portable;
    const char *cache;
} runtime_hosts_register_argument;

/**
 * How many changes the removal reversed, those of them that had drifted, and whether a registration was there to
 * forget. First shape ends at `storage`.
 */
typedef struct runtime_hosts_remove_answer {
    uint32_t size;
    uint64_t reversed;
    const runtime_change_drift *drifted;
    size_t drifted_count;
    uint32_t forgotten;
    void *storage;
} runtime_hosts_remove_answer;

/**
 * Where an application came from, the absolute `home` it was installed into, its `binary` as found on the PATH of
 * `environment`, and `now` in milliseconds since the epoch, 0 for the current time. First shape ends at `now`.
 */
typedef struct runtime_hosts_provenance_argument {
    uint32_t size;
    const runtime_install_origin *origin;
    const char *binary;
    const char *home;
    const runtime_variable *environment;
    size_t environment_count;
    double now;
} runtime_hosts_provenance_argument;

/** The provenance the application's registration records. First shape ends at `storage`. */
typedef struct runtime_hosts_provenance_answer {
    uint32_t size;
    const runtime_registry_provenance *provenance;
    void *storage;
} runtime_hosts_provenance_answer;

/**
 * The start of `host_id` in the user's `environment`, its language `layer`'s bundle and the `library_count`
 * `libraries` that layer loaded, and `session` 1 for the application's session host, else 0; the `layer_language`,
 * the language whose plugins the start plans, as the catalog names a plugin's; and `action_plugin`, the plugin an
 * ACTION start runs an action of, NULL for any other start. First shape ends at `session`.
 */
typedef struct runtime_hosts_start_argument {
    uint32_t size;
    const runtime_variable *environment;
    size_t environment_count;
    const char *host_id;
    const runtime_item_version *layer;
    const runtime_item_version *libraries;
    size_t library_count;
    uint32_t session;
    const char *layer_language;
    const char *action_plugin;
} runtime_hosts_start_argument;

/**
 * The timers of a session host, `update_check_milliseconds` 0 for a layer that does not hold the front door, so one
 * layer of a session checks for updates. Part of an answer, so it has no size.
 */
typedef struct runtime_hosts_timers {
    double record_run_milliseconds;
    uint32_t prune_failures_before_exit;
    double update_check_milliseconds;
} runtime_hosts_timers;

/**
 * A host's start: the places the environment resolves to; the `version` the plan runs the host at, else the one it is
 * registered at, its `home` and `requires_command` as its registration records them; the ecosystem `settings` of that home; the `plan` updates' apply answers, which carries no next or rollback for a
 * reused recorded run; `reused_recorded_run` 1 when a start that is not the session start reused the run a live run
 * record names; the `timers` of the session start, NULL for any other start; and `no_color` 1 when the environment
 * sets NO_COLOR to a value that is not empty, as no-color.org defines it. `places` and `plan` live in this answer's
 * storage, their own `storage` NULL. First shape ends at `storage`.
 */
typedef struct runtime_hosts_start_answer {
    uint32_t size;
    const runtime_places_answer *places;
    const char *version;
    const char *home;
    uint32_t requires_command;
    const spisor_value *settings;
    const runtime_updates_apply_answer *plan;
    uint32_t reused_recorded_run;
    const runtime_hosts_timers *timers;
    uint32_t no_color;
    void *storage;
} runtime_hosts_start_answer;

/** How a layer's start runs the loader's plugins: serving them, serving them in-process, or running one action. */
typedef enum runtime_hosts_layer_mode {
    RUNTIME_HOSTS_LAYER_SERVE = 1,
    RUNTIME_HOSTS_LAYER_IN_PROCESS = 2,
    RUNTIME_HOSTS_LAYER_ACTION = 3
} runtime_hosts_layer_mode;

/**
 * The starts of `loader_id`'s layers in the user's `environment`, whose places are the ones read, in `mode`, a
 * runtime_hosts_layer_mode; for an ACTION, the `plugin` whose `action` runs with `input`, a JSON object's text, all
 * three NULL for any other mode; and when its size reaches it the `result`, for an ACTION the path its run writes the
 * action's result to, NULL for none and for any other mode. First shape ends at `input`.
 */
typedef struct runtime_hosts_layer_start_argument {
    uint32_t size;
    const runtime_variable *environment;
    size_t environment_count;
    const char *loader_id;
    uint32_t mode;
    const char *plugin;
    const char *action;
    const char *input;
    const char *result;
} runtime_hosts_layer_start_argument;

/**
 * How to start one layer: its `language`; the `host_id` its run publishes its ready record and is held under, the
 * loader id for the layer holding the front door and `<loader id>.<language>` for any other; and the `executable` to
 * run with its `argument_count` `arguments` and its `environment`. An element of an array, so it has no size.
 */
typedef struct runtime_hosts_layer {
    const char *language;
    const char *host_id;
    const char *executable;
    const char *const *arguments;
    size_t argument_count;
    const runtime_variable *environment;
    size_t environment_count;
} runtime_hosts_layer;

/**
 * The `layer_count` `layers` to start, in the order to start them, the front door's first. First shape ends at
 * `storage`.
 */
typedef struct runtime_hosts_layer_start_answer {
    uint32_t size;
    const runtime_hosts_layer *layers;
    size_t layer_count;
    void *storage;
} runtime_hosts_layer_start_answer;

/**
 * The hosts service. Every operation answers MALFORMED for an argument short of its first shape, a place that is not
 * absolute, a host id that is not a plain file name, a required text that is NULL or empty, an array whose count has
 * no elements or holds a NULL or empty text or an id twice, or an environment as runtime/environment.h refuses one;
 * such a call has written nothing. The one array whose texts may be empty is a command's `arguments`, since a program
 * may take an empty argument; it still refuses NULL. Memory running out never reads as a host that is not registered,
 * a command that was refused or a file that could not be deleted, and never removes, registers or forgets anything a
 * clean run would not. The answer arguments are required and the refusal may be NULL for none. First shape ends at
 * `release_refusal`.
 *
 * @implNote `register_host` and not `register`, which is a C keyword.
 *
 * @revision 1
 */
typedef struct runtime_hosts_definition {
    uint32_t size;
    void *context;
    /**
     * Registers the host, keeping the provenance of its first start, then requests each command in order; the answer
     * names the commands the host holds and, for a host that does not require a command, the requests refused.
     *
     * With a `cache`, for the native host an install stored there, its host.json says the rest: the
     * call passes no commands, since those of the host.json are requested, each started through spisor-boot with the
     * host's id and `open`, and a name the user agreed to give up at the install is taken from what holds it. The
     * plugins the host.json names are kept from a sweep and enabled in `home`, unless the user turned one off. Such a
     * host is registered for good once changes' settle has written its entry, an empty one too.
     *
     * @return OK; MALFORMED, also for a registration as registry's register_host refuses one; REFUSED for a native host
     * the folders do not hold, at a version that is not the one in use, which says to start again and is asked again at
     * each write, or with commands of the call's own, when the
     * registration cannot be recorded, the environment has no user home while a command is asked for, which is
     * refused before anything is registered, or a command is refused for a host that requires one; OUT_OF_MEMORY. A
     * REFUSED or OUT_OF_MEMORY register may have recorded the registration and the commands requested before it
     * stopped, which a repeated register records alike.
     */
    spisor_status (*register_host)(void *context, const runtime_hosts_register_argument *argument,
                                   runtime_install_register_loader_answer *answer, spisor_refusal *refusal);
    /**
     * Every host registered, as registry's list answers it. It writes nothing.
     *
     * @return OK; MALFORMED; REFUSED when the hosts folder cannot be read; OUT_OF_MEMORY.
     */
    spisor_status (*list)(void *context, const runtime_registry_list_argument *argument,
                          runtime_registry_listing *answer, spisor_refusal *refusal);
    /**
     * Reverses every change the host recorded, then deletes its holders file, its references file and run records and
     * its boot hint, and forgets its registration last. The answer is built in full before the forget, which only sets
     * `forgotten`, so no answer but OK follows a forget.
     *
     * @return OK, also for a host that had no registration; MALFORMED; REFUSED when a reversal is refused, the registry
     * lock cannot be taken, or a file cannot be deleted, the registration then kept, and with it the record of what is
     * left to undo, for another attempt; OUT_OF_MEMORY, the registration kept. A REFUSED or OUT_OF_MEMORY removal may
     * have reversed changes and deleted files, which a repeated removal finds done.
     */
    spisor_status (*remove)(void *context, const runtime_registry_forget_argument *argument,
                            runtime_hosts_remove_answer *answer, spisor_refusal *refusal);
    /**
     * The provenance an application's registration records: the origin's method, package, options and version, the
     * binary on the environment's PATH, else home, as its location, this build's os and architecture as Node names
     * them, and `now` as its installed_at. It writes nothing.
     *
     * @return OK; MALFORMED, also for an origin with no method, options that are not a well-formed record, or a
     * time that is negative, not finite or past what a time can write; OUT_OF_MEMORY.
     */
    spisor_status (*provenance)(void *context, const runtime_hosts_provenance_argument *argument,
                                runtime_hosts_provenance_answer *answer, spisor_refusal *refusal);
    /**
     * The whole start of a host: resolves the places, reads the host's registration and its home's settings, then plans
     * what runs as updates' apply does, with the layer and each library at the version it runs; a start that is not the
     * session start of the layer holding the front door reuses instead the run a live run record of a layer of the host
     * names, a record of the host's own program or of an ACTION not counting, with a run record of its own naming that
     * run and what this start runs beside it, so one session applies updates once. Without such a record it plans as
     * that session start does, an ACTION recording nothing but its own run record. The plan holds only the enabled plugins the
     * catalog lists in `layer_language`, and for an ACTION start only `action_plugin` and every plugin of the layer
     * that provides, transitively, a capability it consumes. A refused session start publishes its refusal to the ready
     * record of the run's identity, the host id for the layer that holds the front door and `<host id>.<layer
     * language>` for any other, once its places resolved.
     *
     * @return OK; MALFORMED, also for a `layer_language` that is no language name: a lowercase letter, then lowercase
     * letters and digits in words joined by single hyphens, and never `spisor`; REFUSED when the host is not registered
     * or its registration carries no version or home, the settings cannot be read, the catalog lists no language-host
     * item `<layer language>-host`, a planned plugin consumes a capability only plugins of other layers provide and the
     * start runs one layer alone (an ACTION or non-session start, or an in-process one with no session formed) or no
     * library both layers load publishes its contract, the layer must import from a layer that must import from it, the
     * start plans a call into another layer a consumer cannot do without, which this answer does not carry, the
     * session's wire record cannot be made or read, an ACTION's plugin runs in another layer, the loader's front door
     * has no language, as hosts' layer_start refuses one, or as updates' apply refuses; OUT_OF_MEMORY, removing the run
     * record this start wrote, and publishing no refusal. A refused or OUT_OF_MEMORY start may have recorded the
     * references, which the next start would record alike.
     */
    spisor_status (*start)(void *context, const runtime_hosts_start_argument *argument,
                           runtime_hosts_start_answer *answer, spisor_refusal *refusal);
    void (*release_register_answer)(void *context, runtime_install_register_loader_answer *answer);
    void (*release_listing)(void *context, runtime_registry_listing *answer);
    void (*release_remove_answer)(void *context, runtime_hosts_remove_answer *answer);
    void (*release_provenance_answer)(void *context, runtime_hosts_provenance_answer *answer);
    void (*release_start_answer)(void *context, runtime_hosts_start_answer *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
    /**
     * How to start the layers a loader's plugins run in, so no caller decides a layer, an argument order or an
     * identity: a SERVE start answers one layer per language of the enabled plugins a start resolves, the front door's
     * first, then each further language in the order the plugins first name it, since only the front door's session
     * start applies updates and every other reuses the run it records; for a loader whose host.json says
     * `servesInside` the first is the front door's anchor, run by the host program of
     * another of its layers, a native one if there is any, and no layer at all when there is no other; an IN_PROCESS
     * start the front door's layer alone, the one a host inside another application's process runs; an ACTION one
     * layer, that of the plugin's catalog language. The front door's language is that of the first plugin the loader's
     * standard requires, else the one language its plugins are written in. A layer of language `L` runs the entry of
     * the bundle of the catalog's language-host item `L-host` as that item's runtime starts it: a `native` one runs the
     * entry itself with `<runtime binary> L <loader id>`, a `javascript` one runs the JavaScript runtime with the entry
     * and the same arguments, each at the version its boot hint names and its runtime binary the one that hint names
     * for `runtime`; `in-process`, `anchor` for an anchor, or `action <plugin> <action> <input>` followed by the result
     * path when one is given, follows for those. Each start's environment is the argument's. It writes nothing but the
     * JavaScript runtime's record when it acquires one.
     *
     * @return OK, with no layer for a loader whose settings enable no plugin it can run; MALFORMED, also for a mode
     * that is none of the three, or an ACTION without its plugin, action and input or another mode with any of them
     * or with a result, or a result that is empty;
     * REFUSED when the loader is not registered or its settings or catalog cannot be read, its first required plugin
     * is listed in no language, it requires none and its plugins are written in two languages or more, the catalog
     * lists no language-host item for a layer's language, an IN_PROCESS start finds no plugin holding the front door
     * or the front door's host item carries no `inProcessEntry` in its bundle's host.json, an ACTION's plugin is
     * listed in no language or its input is no JSON object or holds a secret, or an input the action does not declare
     * though it declares some, since any program of the user reads a command line, a layer's item has no hinted version or runtime binary or is not installed intact, its
     * bundle names no entry inside it or a native one cannot be made runnable, or no JavaScript runtime can be found or
     * acquired; OUT_OF_MEMORY.
     */
    spisor_status (*layer_start)(void *context, const runtime_hosts_layer_start_argument *argument,
                                 runtime_hosts_layer_start_answer *answer, spisor_refusal *refusal);
    void (*release_layer_start_answer)(void *context, runtime_hosts_layer_start_answer *answer);
} runtime_hosts_definition;

/** The static runtime_hosts_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_hosts_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
