#ifndef RUNTIME_PUBLIC_INSTALL_H
#define RUNTIME_PUBLIC_INSTALL_H

/**
 * @file
 * runtime's `install` service: what a plugin's manifest depends on by name, the packages an item's install methods
 * name, the steps that install it through one method, what each built-in method finds already installed, a loader's
 * application entry, the JavaScript runtime, an installed application's update or removal, a loader's registration, a
 * plugin's install by its repo id, the whole ecosystem's install, and one host's plugins' install. A manifest, its
 * `packages` record, a loader's application and a method's options cross as spisor_value, their shapes being their
 * authors'. A size-prefixed struct is read only up to its `size`. Text the caller hands in is NUL-terminated UTF-8
 * borrowed for the call; what an answer or a refusal points at is the provider's until the release for its kind.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/catalog.h"
#include "runtime/definition.h"
#include "runtime/item_version.h"
#include "runtime/environment.h"
#include "runtime/identity.h"
#include "runtime/registry.h"
#include "spisor/status.h"
#include "spisor/value.h"

#ifdef __cplusplus
extern "C" {
#endif

/** A plugin's manifest, the plugin.json record. First shape ends at `manifest`. */
typedef struct runtime_install_warnings_argument {
    uint32_t size;
    const spisor_value *manifest;
} runtime_install_warnings_argument;

/** What a warning is about. Append-only: a published value keeps its number. */
typedef enum runtime_install_warning_kind {
    RUNTIME_INSTALL_NAMED_DEPENDENCY = 1,
    RUNTIME_INSTALL_UNBOUND_SERVICE = 2
} runtime_install_warning_kind;

/**
 * A runtime_install_warning_kind, its subject (the dependency's name, or the service's id) and one sentence saying
 * why it is a risk. An element of an array, so it has no size.
 */
typedef struct runtime_install_warning {
    uint32_t kind;
    const char *subject;
    const char *detail;
} runtime_install_warning;

/** The warnings in the manifest's order. First shape ends at `storage`. */
typedef struct runtime_install_warnings_answer {
    uint32_t size;
    const runtime_install_warning *warnings;
    size_t warning_count;
    void *storage;
} runtime_install_warnings_answer;

/**
 * An item's id and the absolute `portable` place whose packages.json the user maps packages in, and
 * `manifest_packages`, the item's own record of a package per method (a package name, or a record of `name` and
 * `options`), or NULL for none. First shape ends at `manifest_packages`.
 */
typedef struct runtime_install_packages_argument {
    uint32_t size;
    const char *portable;
    const char *item;
    const spisor_value *manifest_packages;
} runtime_install_packages_argument;

/**
 * A package an install method installs: the method, the package's name, and its `options`, data whose shape belongs
 * to that method, or NULL. An element of an array, so it has no size.
 */
typedef struct runtime_install_package {
    const char *method;
    const char *name;
    const spisor_value *options;
} runtime_install_package;

/** One package per method, the manifest's methods first. First shape ends at `storage`. */
typedef struct runtime_install_packages_answer {
    uint32_t size;
    const runtime_install_package *packages;
    size_t package_count;
    void *storage;
} runtime_install_packages_answer;

/**
 * The item as for packages, the `methods` it lists, the method `chosen`, the methods whose providers are installed,
 * and `catalog`, a list of the catalog entries that may provide a method, earlier ones winning, or NULL for none.
 * First shape ends at `catalog`.
 */
typedef struct runtime_install_plan_argument {
    uint32_t size;
    const char *portable;
    const char *item;
    const spisor_value *manifest_packages;
    const char *const *methods;
    size_t method_count;
    const char *chosen;
    const char *const *installed_providers;
    size_t installed_provider_count;
    const spisor_value *catalog;
} runtime_install_plan_argument;

/** What a step does. Append-only: a published value keeps its number. */
typedef enum runtime_install_step_kind {
    RUNTIME_INSTALL_PROVIDER_STEP = 1,
    RUNTIME_INSTALL_PACKAGE_STEP = 2
} runtime_install_step_kind;

/**
 * One step, by its kind: a provider step installs the catalog entry `provider`; a package step installs `package`
 * through its method, its name NULL for the marketplace method, which needs none. An element of an array, so it has
 * no size.
 */
typedef struct runtime_install_step {
    /** A runtime_install_step_kind. */
    uint32_t kind;
    const spisor_value *provider;
    runtime_install_package package;
} runtime_install_step;

/** The steps in the order a host carries them out. First shape ends at `storage`. */
typedef struct runtime_install_plan_answer {
    uint32_t size;
    const runtime_install_step *steps;
    size_t step_count;
    void *storage;
} runtime_install_plan_answer;

/**
 * The item as for packages, and the absolute `cache` place a method keeps what it reads under. First shape ends at
 * `manifest_packages`.
 */
typedef struct runtime_install_detect_argument {
    uint32_t size;
    const char *portable;
    const char *cache;
    const char *item;
    const spisor_value *manifest_packages;
} runtime_install_detect_argument;

/**
 * What one method found of the item: the package it looked for and whether it is installed, at which `version` or
 * NULL when the method cannot say; or, when the method refused to look, `refused` saying why and the package naming
 * only its method.
 * An element of an array, so it has no size.
 */
typedef struct runtime_install_detection {
    const char *item;
    runtime_install_package package;
    uint32_t installed;
    const char *version;
    const char *refused;
} runtime_install_detection;

/** A detection per built-in method the item's packages name, in the methods' order. First shape ends at `storage`. */
typedef struct runtime_install_detect_answer {
    uint32_t size;
    const runtime_install_detection *detections;
    size_t detection_count;
    void *storage;
} runtime_install_detect_answer;

/**
 * A loader `loader`, installed at the absolute `home`, and `application`, the record its host.json describes (an
 * `id`, a `label` and the `entry` to write), whose changes are recorded under the absolute `state` place, the
 * absolute `cache` place being where an entry finds what it runs; and when its size reaches it the `language` of the
 * loader's front door, whose language-host item `<language>-host` an entry's {{hint}} and {{bundles}} stand for, NULL
 * for a loader that holds none. First shape ends at `application`.
 */
typedef struct runtime_install_entry_argument {
    uint32_t size;
    const char *state;
    const char *cache;
    const char *loader;
    const char *home;
    const spisor_value *application;
    const char *language;
} runtime_install_entry_argument;

/**
 * Whether the entry was written, whether it runs its host inside the application's process, and the sequence of each
 * change recorded now; for an application that declares no entry, `detail` and `fix` say how to start it instead.
 * First shape ends at `storage`.
 */
typedef struct runtime_install_entry_answer {
    uint32_t size;
    uint32_t written;
    uint32_t runs_in_process;
    const uint64_t *sequences;
    size_t sequence_count;
    const char *detail;
    const char *fix;
    void *storage;
} runtime_install_entry_answer;

/**
 * The absolute `cache` place, the platform as os-arch such as linux-x64, or NULL for this machine's, and the
 * environment whose PATH a JavaScript runtime is looked for on. First shape ends at `environment_count`.
 */
typedef struct runtime_install_runtime_argument {
    uint32_t size;
    const char *cache;
    const char *platform;
    const runtime_variable *environment;
    size_t environment_count;
} runtime_install_runtime_argument;

/** Where a JavaScript runtime came from. Append-only: a published value keeps its number. */
typedef enum runtime_install_javascript_source {
    RUNTIME_INSTALL_FROM_PATH = 1,
    RUNTIME_INSTALL_ACQUIRED = 2
} runtime_install_javascript_source;

/**
 * A JavaScript runtime: its name and version, its executable's path, whether it was fetched now, and where it came
 * from. Part of an answer, so it has no size.
 */
typedef struct runtime_install_javascript {
    const char *name;
    const char *version;
    const char *executable;
    uint32_t fetched;
    /** A runtime_install_javascript_source. */
    uint32_t source;
} runtime_install_javascript;

/** The JavaScript runtime every host started on JavaScript runs with. First shape ends at `storage`. */
typedef struct runtime_install_runtime_answer {
    uint32_t size;
    runtime_install_javascript javascript;
    void *storage;
} runtime_install_runtime_answer;

/** What to do to an installed application. Append-only: a published value keeps its number. */
typedef enum runtime_install_application_action {
    RUNTIME_INSTALL_UPDATE = 1,
    RUNTIME_INSTALL_REMOVE = 2
} runtime_install_application_action;

/**
 * The absolute places, the loader whose registered application to change, and a
 * runtime_install_application_action. First shape ends at `operation`.
 */
typedef struct runtime_install_application_argument {
    uint32_t size;
    const char *portable;
    const char *state;
    const char *cache;
    const char *loader;
    uint32_t operation;
} runtime_install_application_argument;

/**
 * The operation carried out, the version an update reports, or NULL; and when that version could not be recorded in
 * the loader's registration, why and how to record it, else NULL. First shape ends at `storage`.
 */
typedef struct runtime_install_application_answer {
    uint32_t size;
    uint32_t operation;
    const char *version;
    const char *unrecorded_detail;
    const char *unrecorded_fix;
    void *storage;
} runtime_install_application_answer;

/**
 * The absolute places, the environment the loader's commands are requested in, and the loader `id` at its installed
 * `version`. First shape ends at `version`.
 */
typedef struct runtime_install_register_loader_argument {
    uint32_t size;
    const char *portable;
    const char *state;
    const char *cache;
    const runtime_variable *environment;
    size_t environment_count;
    const char *id;
    const char *version;
} runtime_install_register_loader_argument;

/** A command request refused, its name, why and how to fix it. An element of an array, so it has no size. */
typedef struct runtime_install_refused_command {
    const char *name;
    const char *detail;
    const char *fix;
} runtime_install_refused_command;

/**
 * The provenance a host's registration keeps, the commands it holds, and the command requests refused, as install's
 * register_loader and hosts' register_host answer them. First shape ends at `storage`.
 */
typedef struct runtime_install_register_loader_answer {
    uint32_t size;
    const runtime_registry_provenance *provenance;
    const char *const *commands;
    size_t command_count;
    const runtime_install_refused_command *refused_commands;
    size_t refused_command_count;
    void *storage;
} runtime_install_register_loader_answer;

/**
 * The plugin to install by its repo `id`, such as git:dd92836cca7c292258635112ecfe1acb7b4f6ecd or that id followed by
 * /kernel, the `at` places the consumer recorded for its repo, at least one, the absolute `cache` place it is
 * installed into, where naula also keeps the repo's true tip, and the absolute `plugin_directory` it is deployed
 * into. `version` is the one to install, or NULL for the release index's latest; `accept_rewrite` the whole commit the
 * user accepted as the true tip of a rewritten history, or NULL; `accept_number` the disputed numbers the user
 * accepted, each a dispute's `accept` text joined by commas, or NULL. First shape ends at `accept_number`.
 */
typedef struct runtime_install_by_id_argument {
    uint32_t size;
    const char *id;
    const char *const *at;
    size_t at_count;
    const char *cache;
    const char *plugin_directory;
    const char *version;
    const char *accept_rewrite;
    const char *accept_number;
} runtime_install_by_id_argument;

/**
 * What was installed: the `id` asked for, the `name` the repo.json at the repo's true tip states, the `homes` admitted
 * at `true_tip` as places, `verdicts`, naula's verdict on every home it weighed as runtime_identity_resolution carries
 * them, `release_home`, the admitted home the release was read from, and `full_name`, its owner/name as its provider
 * answered; then `version`, `commit` (the whole commit the release is bound to), `sha256`, the release index's digest,
 * `cache_problem`, why naula could not keep the true tip in the cache, or NULL, `sole_offer`, 1 when two or more homes
 * serving the true tip publish a release index and only one offers the version installed, `unwitnessed`, 1 when no
 * other home serving the true tip could witness that it holds the release's commit, so only the offering home said so,
 * and `trust_start`, naula's word for where its trust in the repo started: `record` (its record of these `at`
 * places), `lineage` (the newest true tip naula recorded for another list of the repo's places that includes one of
 * these) or `first-contact` (the tip served by the first of these places, in their order, that answered and serves
 * the repo). When the repo's history was rewritten (see
 * runtime_identity_resolution) and the user has not accepted it, `needs_rewrite_acceptance` is set, `recorded_tip`
 * names the true tip kept before and `offered_tip` the one the homes serve now; when records of the repo disagree on an
 * account's number and the user has not accepted it, `needs_number_acceptance` is set and `disputes` lists each such
 * account once. Either way nothing was installed. First shape ends at `storage`.
 */
typedef struct runtime_install_by_id_answer {
    uint32_t size;
    const char *id;
    const char *name;
    const char *full_name;
    const char *const *homes;
    size_t home_count;
    const runtime_identity_verdict *verdicts;
    size_t verdict_count;
    const char *release_home;
    const char *true_tip;
    uint32_t needs_rewrite_acceptance;
    const char *recorded_tip;
    const char *offered_tip;
    uint32_t needs_number_acceptance;
    const runtime_identity_dispute *disputes;
    size_t dispute_count;
    const char *version;
    const char *commit;
    const char *sha256;
    const char *cache_problem;
    uint32_t sole_offer;
    uint32_t unwitnessed;
    const char *trust_start;
    void *storage;
} runtime_install_by_id_answer;

/** A method chosen for an application, or skip to leave it uninstalled. An element of an array, so it has no size. */
typedef struct runtime_install_choice {
    const char *application;
    const char *method;
} runtime_install_choice;

/**
 * The catalog `sources`, the absolute places, the environment loaders' commands are requested in, the method chosen per
 * application, the plugins installed and enabled when the settings name none, the plugins asked for, and the platform
 * as os-arch such as linux-x64, or NULL for this machine's; and, when its size reaches them, the `approved_commands`, the
 * command names the user approved taking from the program that holds each, and `are_sources_recorded`, 1 when the sources
 * are those an earlier install recorded and 0, also without it, when the user names them: a recorded local one that cannot
 * be used counts by what it listed last, a named one only as it stands. First shape ends at `platform`.
 */
typedef struct runtime_install_ecosystem_argument {
    uint32_t size;
    const runtime_catalog_source *sources;
    size_t source_count;
    const char *portable;
    const char *state;
    const char *cache;
    const runtime_variable *environment;
    size_t environment_count;
    const runtime_install_choice *choices;
    size_t choice_count;
    const char *const *defaults;
    size_t default_count;
    const char *const *requested;
    size_t requested_count;
    const char *platform;
    const char *const *approved_commands;
    size_t approved_command_count;
    uint32_t are_sources_recorded;
} runtime_install_ecosystem_argument;

/**
 * The id of a local catalog source that is gone while the cache keeps what it listed last, which the install went by:
 * nothing is wrong with what is installed.
 */
#define RUNTIME_INSTALL_GONE_CATALOG "gone-catalog"

/**
 * What could not be done, under the id of the item, method or catalog it concerns, why and how to fix it. An element
 * of an array, so it has no size.
 */
typedef struct runtime_install_unavailable {
    const char *id;
    const char *detail;
    const char *fix;
} runtime_install_unavailable;

/**
 * Where an application came from: the package its method installed or found, its method alone for one found on the
 * PATH, and the version the method reports, or NULL. Part of an answer, so it has no size.
 */
typedef struct runtime_install_origin {
    runtime_install_package package;
    const char *version;
} runtime_install_origin;

/** How an application stands after the install. Append-only: a published value keeps its number. */
typedef enum runtime_install_application_state {
    RUNTIME_INSTALL_APPLICATION_INSTALLED = 1,
    RUNTIME_INSTALL_APPLICATION_DETECTED = 2,
    RUNTIME_INSTALL_APPLICATION_MISSING = 3,
    RUNTIME_INSTALL_APPLICATION_SKIPPED = 4,
    RUNTIME_INSTALL_APPLICATION_FAILED = 5,
    RUNTIME_INSTALL_APPLICATION_UNAVAILABLE = 6
} runtime_install_application_state;

/**
 * A catalog application: its id and runtime_install_application_state; the method it was installed through, or NULL;
 * where an installed or detected one came from, `origin`, whose package's method is NULL for any other; the methods a
 * missing one is offered and the --application flag that chooses the first; and the methods that could not serve it,
 * each under its method's name. An element of an array, so it has no size.
 */
typedef struct runtime_install_application {
    const char *id;
    uint32_t state;
    const char *installed_through;
    runtime_install_origin origin;
    const char *const *offered;
    size_t offered_count;
    const char *flag;
    const runtime_install_unavailable *unavailable;
    size_t unavailable_count;
} runtime_install_application;

/** An application to ask about and the methods offered for it. An element of an array, so it has no size. */
typedef struct runtime_install_missing {
    const char *application;
    const char *const *methods;
    size_t method_count;
} runtime_install_missing;

/**
 * A loader installed and registered: its id, its application's id, its home, the commands it holds and the command
 * requests refused, and its application entry as install's entry answers it, `detail` and `fix` saying why an entry
 * was not written, or which files of a version before it lie beside a written one. An element of an array, so it has no
 * size.
 */
typedef struct runtime_install_loader {
    const char *id;
    const char *application;
    const char *home;
    const char *const *commands;
    size_t command_count;
    const runtime_install_refused_command *refused_commands;
    size_t refused_command_count;
    uint32_t entry_written;
    uint32_t entry_runs_in_process;
    const char *entry_detail;
    const char *entry_fix;
} runtime_install_loader;

/**
 * What the install did: the items it fetched, those already cached as id@version, what was unavailable, the plugins it
 * enabled, every catalog application, the loaders, the applications to ask about, and the JavaScript runtime acquired,
 * or NULL when nothing this install would start runs on one. First shape ends at `storage`.
 */
typedef struct runtime_install_ecosystem_answer {
    uint32_t size;
    const runtime_item_version *installed;
    size_t installed_count;
    const char *const *cached;
    size_t cached_count;
    const runtime_install_unavailable *unavailable;
    size_t unavailable_count;
    const char *const *enabled;
    size_t enabled_count;
    const runtime_install_application *applications;
    size_t application_count;
    const runtime_install_loader *loaders;
    size_t loader_count;
    const runtime_install_missing *missing;
    size_t missing_count;
    const runtime_install_javascript *javascript;
    void *storage;
} runtime_install_ecosystem_answer;

/**
 * The absolute places, the environment a JavaScript runtime is looked for on, the `host` whose settings the plugins are
 * enabled in, a host id, or NULL for spisor-host, and the `plugins` to install, by the ids the catalog lists them
 * under. First shape ends at `plugin_count`.
 */
typedef struct runtime_install_plugins_argument {
    uint32_t size;
    const char *portable;
    const char *state;
    const char *cache;
    const runtime_variable *environment;
    size_t environment_count;
    const char *host;
    const char *const *plugins;
    size_t plugin_count;
} runtime_install_plugins_argument;

/**
 * What the install did: the items it fetched, those already cached as id@version, what was unavailable, the plugins it
 * enabled in the host's settings, and the JavaScript runtime acquired, or NULL when no language host it installed runs
 * on one. First shape ends at `storage`.
 */
typedef struct runtime_install_plugins_answer {
    uint32_t size;
    const runtime_item_version *installed;
    size_t installed_count;
    const char *const *cached;
    size_t cached_count;
    const runtime_install_unavailable *unavailable;
    size_t unavailable_count;
    const char *const *enabled;
    size_t enabled_count;
    const runtime_install_javascript *javascript;
    void *storage;
} runtime_install_plugins_answer;

/**
 * The install service. Every operation answers MALFORMED for an argument or answer short of its first shape, a
 * required member that is NULL or empty, a place that is not absolute, a count without its array, a text in an array
 * that is NULL, a variable without a name or a value, or a value that is not a well-formed tree of the kind named;
 * and OUT_OF_MEMORY. Only entry, runtime, application, register_loader, by_id, ecosystem and plugins write, as each
 * says. The answer arguments are required and the refusal may be NULL for none. First shape ends at
 * `release_refusal`.
 *
 * @revision 2
 */
typedef struct runtime_install_definition {
    uint32_t size;
    void *context;
    /**
     * The manifest's dependencies by a name instead of an id, and the services it consumes by a namespaced id that
     * names no provider: what a rename can break, or whoever takes that name can replace.
     *
     * @return OK; MALFORMED, also for a manifest that is not a record; OUT_OF_MEMORY.
     */
    spisor_status (*warnings)(void *context, const runtime_install_warnings_argument *argument,
                              runtime_install_warnings_answer *answer, spisor_refusal *refusal);
    /**
     * The manifest's packages, then the item's entry in packages.json, whose package for a method replaces the
     * manifest's for that method only. An absent file adds nothing.
     *
     * @return OK; MALFORMED, also for manifest packages that are not a record; REFUSED for a package of another
     * shape, or a packages.json that is unreadable, not JSON or not shaped by item and method, the refusal naming
     * it; OUT_OF_MEMORY.
     */
    spisor_status (*packages)(void *context, const runtime_install_packages_argument *argument,
                              runtime_install_packages_answer *answer, spisor_refusal *refusal);
    /**
     * The steps that install the item through the chosen method. The marketplace method is built into every host
     * and always plans one package step with no package. Any other method must be listed, needs a package as
     * packages merges them, and a provider: when it is not installed, the first catalog entry whose installMethod
     * is the method is installed first.
     *
     * @return OK; MALFORMED, also for manifest packages that are not a record or a catalog that is not a list;
     * REFUSED for a method the item does not list, one with no package, or one no catalog entry provides, and as
     * packages refuses; OUT_OF_MEMORY.
     */
    spisor_status (*plan)(void *context, const runtime_install_plan_argument *argument,
                          runtime_install_plan_answer *answer, spisor_refusal *refusal);
    /**
     * What each built-in method the item's merged packages name finds installed, read from the method's own records:
     * it never launches a program or reaches the network.
     *
     * @return OK; MALFORMED, also for manifest packages that are not a record; REFUSED as packages refuses;
     * OUT_OF_MEMORY.
     */
    spisor_status (*detect)(void *context, const runtime_install_detect_argument *argument,
                            runtime_install_detect_answer *answer, spisor_refusal *refusal);
    /**
     * Writes the entry the application declares, every directory, file and settings member a change recorded under
     * the loader's id, so removing the loader reverses all of it. A change already on disk is not recorded again, so
     * writing an entry twice changes nothing. A refused call takes its changes back as far as the disk lets it,
     * exactly the ones it recorded, leaving a change another call recorded for the loader meanwhile. Memory running
     * out, also while taking them back, answers OUT_OF_MEMORY, and what it leaves stays recorded for the loader's
     * removal to reverse.
     *
     * @return OK; MALFORMED, also for an application that is not a record with an id, or a `language` that is no
     * language name; REFUSED for application facts the loader gets wrong, an entry that runs in process or names
     * {{hint}} or {{bundles}} for a loader naming no `language`, or a change the disk refuses; OUT_OF_MEMORY.
     */
    spisor_status (*entry)(void *context, const runtime_install_entry_argument *argument,
                           runtime_install_entry_answer *answer, spisor_refusal *refusal);
    /**
     * A node on the environment's PATH of the minimum the Node pin of the installed items started on JavaScript names
     * or newer, else the build that pin names for the platform, fetched into the cache and verified against its pinned
     * SHA-256 only when it is not there intact, and recorded as the runtime every host started on JavaScript runs
     * with. The pin is read from the host.json of every item a boot hint names whose host.json says `runtime`
     * `javascript` and carries `node`. What it stored in the cache stays there for the next call, whatever this one
     * answers.
     *
     * @return OK; MALFORMED, also for a platform that is not os-arch; REFUSED when no such item pins Node, two pin
     * different Nodes, naming both, or there is none to reuse and the pin cannot be acquired; OUT_OF_MEMORY.
     */
    spisor_status (*runtime)(void *context, const runtime_install_runtime_argument *argument,
                             runtime_install_runtime_answer *answer, spisor_refusal *refusal);
    /**
     * Updates or removes the application the loader is registered for, through the method its registration
     * recorded, and after an update records the version the method reports. The loader stays registered either way.
     * An OUT_OF_MEMORY answer may follow an operation the method carried out.
     *
     * @return OK; MALFORMED, also for an operation of no known kind; REFUSED for an application found on the PATH or
     * one whose install is not recorded, naming where it came from, and as the method refuses; OUT_OF_MEMORY.
     */
    spisor_status (*application)(void *context, const runtime_install_application_argument *argument,
                                 runtime_install_application_answer *answer, spisor_refusal *refusal);
    /**
     * Registers the installed loader as an install registers it, its application read from that version's host.json,
     * and requests its commands again: what every start of a loader does, with no catalog read. It writes what hosts'
     * register writes, and a refusal or OUT_OF_MEMORY leaves what that leaves.
     *
     * @return OK; MALFORMED; REFUSED for a loader whose installed version cannot be read, and as hosts' register
     * refuses; OUT_OF_MEMORY.
     */
    spisor_status (*register_loader)(void *context, const runtime_install_register_loader_argument *argument,
                                     runtime_install_register_loader_answer *answer, spisor_refusal *refusal);
    /**
     * Installs the plugin the repo id names into the cache from a release the homes serving the repo's true tip offer,
     * which naula decides from the repo's history starting at the `at` places, checking every file against the release
     * index's digest, and deploys it into the plugin directory under the name the true tip states. A release is
     * installed only when the version chosen states a whole commit the true tip holds; it comes only from a home
     * serving the true tip, never a copy, a fork, a stale home or a name. The version is `version`, else the highest
     * `latest` those homes' indexes state, and only the homes offering it take part. A release is bound to a commit and
     * not to the build made from it, so a home serving the true tip can still publish a malicious build of a version's
     * commit; a binding is about the commit, not the bytes, so a release only one home publishes for a commit is that
     * home's build. Only signed or reproducible builds close that. naula keeps the true tip under the cache's
     * identities when it resolves, before any release is read. A rewritten history installs nothing until
     * `accept_rewrite` names the tip it offers, and an account's number other than the one recorded before nothing
     * until `accept_number` names it. A REFUSED or OUT_OF_MEMORY answer may leave the version in the cache, where a
     * later install finds it; the answer is taken before the plugin is deployed, the last write, so OUT_OF_MEMORY never
     * follows a deploy. Each release index is read through its home's provider, by number.
     *
     * @return OK; MALFORMED, also for an id that is not an id at all; REFUSED for a local id, which has no home to
     * install from, a repo whose history admits no home, no home at the true tip whose provider reads a release, a
     * release without an index, a version no such home offers, an index whose version states no whole commit or one the
     * true tip does not hold, releases of the version that disagree (releases-disagree), a file failing its digest, or
     * a deploy the disk refuses; OUT_OF_MEMORY.
     */
    spisor_status (*by_id)(void *context, const runtime_install_by_id_argument *argument,
                           runtime_install_by_id_answer *answer, spisor_refusal *refusal);
    /**
     * Installs the ecosystem the catalog sources describe, as one set. Every source is checked now. Each catalog
     * application is found installed or detected, installed through the method its choice names, skipped, missing with
     * the methods offered for it, or unavailable when no built-in method serves it.
     *
     * First every item is stored beside the installed ones, each at its pin or the catalog's latest: spisor-host and
     * the runtime library; the plugins the ecosystem settings enable, or `defaults` when they name none, plus each of
     * `requested`; the loader of every installed or detected application, the plugins its standard requires and the
     * background hosts it names; every other item in use; the language-host item `<language>-host` of each language
     * those plugins are written in, beside forebay-library; and the interface, the item spisor-host's `interface`
     * setting names, none for `none`, else the catalog's one item of kind `interface`, reported unavailable naming each
     * when it lists two or more and none is chosen. The pinned Node is acquired only when something of the set starts
     * on JavaScript. Nothing that runs reads any of it yet.
     *
     * Then, under the registry lock, once nothing runs that boots a host or library the new set replaces and every item
     * is found whole, the one record of the set in use is replaced: from then on everything that starts runs the new
     * set. When an item could not be stored or a window opened meanwhile, the set in use stays as it is, which
     * `unavailable` says; a first install, with no set to keep, goes on with what it stored. The set before stays on
     * disk until another one takes the place of this one, and installing from its catalog again is the way back.
     *
     * Last, what is left is done from what the record keeps of it: each source put first in catalog.sources, each
     * default or requested plugin the settings never mention enabled, spisor-host, the loaders with their commands and
     * entries and the background hosts registered. An install stopped there is finished by whatever starts next,
     * without the network.
     *
     * A refusal comes before anything is stored, so a REFUSED answer has installed nothing. An OUT_OF_MEMORY answer may
     * leave items stored that nothing names, or the new set in use with its last steps left, and calling again
     * completes it. The answer is taken before the record forgets what was left, so OUT_OF_MEMORY never follows that
     * last write.
     *
     * @return OK; MALFORMED, also for a source of no known kind, a choice without an application or a method, or a
     * platform that is not os-arch; REFUSED for a catalog none of the sources yields, its detail joining what each
     * source's check found, an application whose packages cannot be read, or a choice naming an application the
     * catalog does not list or a method not offered for it; OUT_OF_MEMORY.
     */
    spisor_status (*ecosystem)(void *context, const runtime_install_ecosystem_argument *argument,
                               runtime_install_ecosystem_answer *answer, spisor_refusal *refusal);
    void (*release_warnings_answer)(void *context, runtime_install_warnings_answer *answer);
    void (*release_packages_answer)(void *context, runtime_install_packages_answer *answer);
    void (*release_plan_answer)(void *context, runtime_install_plan_answer *answer);
    void (*release_detect_answer)(void *context, runtime_install_detect_answer *answer);
    void (*release_entry_answer)(void *context, runtime_install_entry_answer *answer);
    void (*release_runtime_answer)(void *context, runtime_install_runtime_answer *answer);
    void (*release_application_answer)(void *context, runtime_install_application_answer *answer);
    void (*release_register_loader_answer)(void *context, runtime_install_register_loader_answer *answer);
    void (*release_by_id_answer)(void *context, runtime_install_by_id_answer *answer);
    void (*release_ecosystem_answer)(void *context, runtime_install_ecosystem_answer *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
    /**
     * Installs the plugins for one host, as a row of its Plugins screen asks: the catalog read as the host's layers
     * read it, as each source stands, with no source checked; each plugin stored for this machine at the pin the host's
     * settings hold for it, else the catalog's latest, with the language-host item of its language, forebay-library and
     * the pinned Node where the set in use holds none. All of it is added to that set at once, whose other items stay
     * as they are; then the plugins are referenced for the host and enabled in the host's own application layer, so no
     * other host's settings and no shared portable setting change. Nothing else is installed, registered or written.
     *
     * Every refusal comes before anything is written, so a REFUSED answer has written nothing. From then on an item
     * that cannot be installed is reported under `unavailable` and the rest still install, and a plugin that does not
     * install is not enabled; where an item of the set in use is damaged nothing is added. Every step is one a repeat
     * finds done, so calling again completes an OUT_OF_MEMORY answer.
     *
     * @return OK; MALFORMED, also for a host that is no host id; REFUSED for a host that is not registered or whose
     * settings or catalog sources cannot be read, and for a plugin the catalog lists as no plugin or not at all, or
     * whose language it lists no language-host item for, naming it, when nothing is installed yet, and when the catalog
     * lists newer hosts than the set in use holds; OUT_OF_MEMORY.
     * @implNote install's ecosystem installs the whole ecosystem and enables plugins in spisor-host's portable layer,
     * which every host reads, so a row installing through it would enable the plugin everywhere and reinstall the rest.
     */
    spisor_status (*plugins)(void *context, const runtime_install_plugins_argument *argument,
                             runtime_install_plugins_answer *answer, spisor_refusal *refusal);
    void (*release_plugins_answer)(void *context, runtime_install_plugins_answer *answer);
} runtime_install_definition;

/** The static runtime_install_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_install_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
