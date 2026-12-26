#ifndef RUNTIME_CONFIG_H
#define RUNTIME_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "lock_wait.h"
#include "runtime/settings.h"
#include "secrets.h"
#include "spisor/status.h"

/**
 * The name a plugin's config file and log carry: config.name when it is a non-empty string, else the
 * plugin id, then trimmed and checked as a portable path segment, in *name and freed: SPISOR_MALFORMED when the
 * result is not a usable segment, SPISOR_OUT_OF_MEMORY when memory runs out. config may be NULL.
 *
 * @implNote The emptiness test is before trimming, as the TypeScript || it replaced is, so a name of spaces is
 * refused rather than falling back to the id.
 */
spisor_status runtime_config_name(const char *plugin, const cJSON *config, char **name);

/**
 * The merged settings tree of one plugin, as a new tree freed with cJSON_Delete: config.defaults, then
 * portable/plugins/<plugin id>/config.json, then the file under the home's config directory, each
 * applied over the last, then each setting `access` names as a `setting:<key>` target read from the defaults and the
 * access store alone, as runtime_config_request's `access` has it. portable may be NULL, for a host with no portable
 * layer, and access NULL for none. A file that is absent, malformed or not an object contributes nothing. Reads the
 * files on every call and creates nothing. NULL with *failed set to 1 when a name is unusable or memory runs out.
 */
cJSON *runtime_read_settings(const char *home, const cJSON *names, const char *portable, const char *plugin,
                             const cJSON *config, const cJSON *access, int *failed);

/**
 * The merged ecosystem settings, as runtime_read_settings merges a plugin's: portable/settings.json,
 * then settings.json under the home's config directory. portable may be NULL. NULL with *failed set
 * to 1 when memory runs out.
 */
cJSON *runtime_read_ecosystem_settings(const char *home, const cJSON *names, const char *portable, int *failed);

/**
 * The settings file of the layer that answers key in the merged ecosystem settings of home: the portable
 * place's settings.json when only that layer holds key, else settings.json under the home's config
 * directory, the layer a user's choice is written to. portable may be NULL. Freed; NULL when
 * memory runs out. The file need not exist.
 */
char *runtime_ecosystem_settings_file_holding(const char *home, const char *portable, const char *key);

/**
 * One read or write of settings, the operations' arguments as runtime's C code holds them. `plugin` NULL reads the
 * ecosystem's own settings. `names`, `config` and `settings` are NULL for none; `settings` is an object holding each
 * declaration under its key as {type?, layer?}, a layer being "application" or "portable". `places` NULL is a host
 * with no secret store. `key` is what get and set read, `value` and `layer` (a runtime_settings_layer) what set
 * writes. `previous_tree`, an empty tree or NULL, is where set also answers the previous value as a tree, built
 * before it writes. `merges` 1 makes set merge `value` into what the layer's file holds at `key`, as runtime_merge
 * applies a file over defaults, instead of replacing it. `access` is the plugin manifest's `access` list, NULL for
 * none: a setting one of its entries names as a `setting:<key>` target, an access setting, is read from the manifest's
 * defaults and the plugin's access store alone (`<portable>/access/<id>.json`, then `<config>/access/<id>.json`),
 * never from its settings files, and a set at or inside it writes the store of its layer (rev 349). `note`, NULL or a
 * place holding NULL, is where set answers what the user is told of the value written, freed, or NULL for nothing.
 * `terms`, NULL for none, is what set waits for and asks before it writes.
 */
typedef struct runtime_config_condition {
    void *context;
    /** 1 to write; 0 with *refusal set, or with it NULL when memory runs out, to leave everything as it is. */
    int (*holds)(void *context, cJSON **refusal);
} runtime_config_condition;

/**
 * On what terms a set writes a settings file: if `condition` holds right before the write, waiting for its locks, a secret's
 * too, as long as `wait` says, both NULL for none. `is_locked` 1 says that the caller holds the layer's lock,
 * runtime_lock_settings.
 *
 * @implNote `condition` is asked under the lock, so that waiting for it is over by the time its answer counts.
 */
typedef struct runtime_config_terms {
    const runtime_config_condition *condition;
    const runtime_lock_wait *wait;
    int is_locked;
} runtime_config_terms;

typedef struct runtime_config_request {
    const char *home;
    const char *portable;
    const char *plugin;
    const cJSON *names;
    const cJSON *config;
    const cJSON *settings;
    const runtime_secret_places *places;
    const char *key;
    const cJSON *value;
    uint32_t layer;
    spisor_value_tree *previous_tree;
    int merges;
    const cJSON *access;
    char **note;
    const runtime_config_terms *terms;
} runtime_config_request;

/** A request for the settings of home over portable, every other field NULL or the default layer. */
runtime_config_request runtime_config_request_of(const char *home, const char *portable);

/** Whether the plugin of `request` declares `key` of type `secret`. */
int runtime_config_is_secret_setting(const runtime_config_request *request, const char *key);

/**
 * The checks every operation of `request` makes before it reads or writes a file, made alone: the home and portable
 * place, the plugin's config name and its id.
 *
 * @return OK; MALFORMED with the refusal the operations answer; OUT_OF_MEMORY.
 */
spisor_status runtime_config_check_request(const runtime_config_request *request, spisor_refusal *refusal);

/**
 * The config and settings operations with the rules, statuses and refusals include/runtime/config.h and settings.h
 * document, answering their JSON: `values` a new object, `value` and `previous` a new tree or NULL for none, `secret`
 * 1 when a set stored a secret setting.
 */
spisor_status runtime_config_all_values(const runtime_config_request *request, cJSON **values, spisor_refusal *refusal);
spisor_status runtime_config_get_value(const runtime_config_request *request, cJSON **value, spisor_refusal *refusal);
/**
 * What config's `note` tells of `key`, freed, *is_lost 1 when it tells of a loss.
 *
 * @return OK; NONE for nothing to tell; as runtime_config_get_value.
 */
spisor_status runtime_config_note(const runtime_config_request *request, char **note, int *is_lost, spisor_refusal *refusal);
spisor_status runtime_config_set_value(const runtime_config_request *request, cJSON **previous, int *secret,
                                       spisor_refusal *refusal);
/** runtime_config_set_value without the note of a remembered setting, which remembered_settings.h alone keeps around it. */
spisor_status runtime_config_set_unremembered(const runtime_config_request *request, cJSON **previous, int *secret,
                                              spisor_refusal *refusal);

/** The runtime_settings_layer a set of `request` writes to, never the default one. */
uint32_t runtime_config_layer_of(const runtime_config_request *request);

/**
 * The settings file of the application layer a plugin's `request` reads, the one its set writes a key no declaration
 * places elsewhere, as a new path freed by the caller.
 *
 * @return OK; MALFORMED with the refusal the operations answer; OUT_OF_MEMORY.
 */
spisor_status runtime_config_settings_file(const runtime_config_request *request, char **file,
                                           spisor_refusal *refusal);

/**
 * The ecosystem settings of home over the portable place (NULL for none), as settings' all answers them, for runtime's
 * own C callers. NULL with *refusal set to the {message, fix} refusal, or left NULL when memory ran out.
 */
cJSON *runtime_ecosystem_settings_values(const char *home, const char *portable, cJSON **refusal);

/**
 * As runtime_ecosystem_settings_values, but refused, naming the file, when one of the files cannot be read, and when there
 * is none, where the values would read as if nothing had been set.
 */
cJSON *runtime_sure_ecosystem_settings(const char *home, const char *portable, cJSON **refusal);

/**
 * Why settings may not be what the user set: the `refusal` runtime_sure_ecosystem_settings answers them with, NULL when
 * they are sure, and whether a file `is_unreadable` that stands there, rather than none being there at all.
 */
typedef struct runtime_settings_doubt {
    cJSON *refusal;
    int is_unreadable;
} runtime_settings_doubt;

/**
 * What one reading of the files makes of the ecosystem settings, and *doubt of them, its refusal freed by the caller;
 * NULL with a refusal when home or portable is no full path, and without one when memory runs out.
 *
 * @implNote For whoever goes on with what it read: a second reading may find the file mended, or broken since.
 */
cJSON *runtime_ecosystem_settings_or_doubt(const char *home, const char *portable, runtime_settings_doubt *doubt);

/** The settings files a reader saw, for it to know one that went: a sum of these. */
enum {
    RUNTIME_SAW_APPLICATION_SETTINGS = 1,
    RUNTIME_SAW_PORTABLE_SETTINGS = 2,
    RUNTIME_SAW_APPLICATION_ACCESS = 4,
    RUNTIME_SAW_PORTABLE_ACCESS = 8
};

/**
 * The value of request's key as runtime_config_get_value answers it but for a secret, NULL for none, when the files say for sure:
 * each can be read, and each of those `*seen` names is there. *seen is then what is there. OK; REFUSED, naming the file;
 * MALFORMED for a request without a usable key, name or place; OUT_OF_MEMORY.
 */
spisor_status runtime_config_sure_value(const runtime_config_request *request, int *seen, cJSON **value,
                                        spisor_refusal *refusal);

/**
 * What the one `layer`, application or portable, holds at request's key, the plugin's defaults and the other layer left out,
 * NULL for nothing, when every settings file of the request can be read. OK; REFUSED, naming the file; MALFORMED and
 * OUT_OF_MEMORY as runtime_config_sure_value.
 */
spisor_status runtime_config_sure_value_in(const runtime_config_request *request, uint32_t layer, cJSON **value,
                                           spisor_refusal *refusal);

/** Writes one ecosystem setting as settings' set writes it; 1, or 0 with *refusal set as above. */
int runtime_set_ecosystem_setting(const char *home, const char *portable, const char *key, const cJSON *value,
                                  uint32_t layer, cJSON **refusal);

/**
 * As runtime_set_ecosystem_setting, merging value into what the layer holds at key in the one write, on terms, NULL for
 * none.
 */
int runtime_merge_ecosystem_setting(const char *home, const char *portable, const char *key, const cJSON *value,
                                    uint32_t layer, const runtime_config_terms *terms, cJSON **refusal);

/**
 * Takes the lock of the ecosystem's settings in layer, waiting as wait says, for writes that go together with other
 * changes, in *guard: 1, or 0 with *refusal set as above, naming who holds it once the wait is over. Released with
 * spisor_unlock. A caller that needs the registry lock too takes that one first.
 */
int runtime_lock_settings(const char *home, const char *portable, uint32_t layer, const runtime_lock_wait *wait,
                          spisor_lock **guard, cJSON **refusal);

#endif
