#ifndef RUNTIME_PUBLIC_CONFIG_H
#define RUNTIME_PUBLIC_CONFIG_H

/**
 * @file
 * runtime's `config` service: one plugin's settings, its config defaults merged under the portable place's
 * plugins/<plugin id>/config.json and that under the file its config name names in the home's config folder, each
 * object merged key by key and a file's value winning. A size-prefixed struct is read only up to its `size`. Text the
 * caller hands in is NUL-terminated UTF-8 borrowed for the call; what an answer or a refusal points at is the
 * provider's until the release for its kind. Keys, layers and changes are as runtime/settings.h has them.
 *
 * A setting the plugin declares of type `secret` never reaches a file: it is kept by the secrets service, left out of
 * every answer of `all` and `get` below it (as null when it is an array element, so the indexes after it keep their
 * values), and a set may write it only by its own key.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/definition.h"
#include "runtime/secrets.h"
#include "runtime/settings.h"
#include "spisor/status.h"
#include "spisor/value.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * One setting the plugin declares: its key, its type or NULL for text (`secret` keeps it out of every settings file),
 * the layer a set without a layer writes it to, its `choices`, a list of texts or NULL for none, and its `shape`, as
 * spisor/setting_shape.h reads one, or NULL for none. A set checks its value against the type, the choices and the
 * shape. An element of an array, so it has no size.
 */
typedef struct runtime_setting_declaration {
    const char *key;
    const char *type;
    /**
     * The runtime_settings_layer a set without a layer writes it to, RUNTIME_SETTINGS_LAYER_DEFAULT naming none, so the
     * portable layer, as runtime/settings.h has it.
     */
    uint32_t layer;
    const spisor_value *choices;
    const spisor_value *shape;
    /**
     * 1 for a setting whose loss is to be told from never having been set, the manifest's `remembered`, 0 for any other. A set
     * at, in or around it keeps a note of whether it holds something, which is anything but null or a list or record of
     * nothing but such: `remembered.<plugin>.<key>` in the ecosystem settings of the layer the value is in, written before the
     * value and taken away once it holds nothing any more. The set is REFUSED, writing nothing, while a settings file of the
     * plugin or the ecosystem cannot be read. No remembered setting may lie in another.
     */
    uint32_t remembered;
} runtime_setting_declaration;

/**
 * The plugin whose settings an operation reads or writes. `home`, `names` and `portable` are as a
 * runtime_settings_scope has them; `plugin` is the manifest id; `config` the manifest's config, a record whose
 * `defaults` record and `name` text count, or NULL; `settings` holds `setting_count` declarations, each key once; and
 * `places` is where secret settings live, or NULL for a host with no secret store; `access` the manifest's access
 * list, or NULL for none. A setting an access entry names as its `setting:<key>` target is the user's: it is read from
 * the defaults and the plugin's access store alone, never from the settings files the plugin is handed, and a set at or
 * inside it writes that store, `<portable>/access/<id>.json` or `<config>/access/<id>.json` by its layer; a set above
 * one whose value reaches it is REFUSED. First shape ends at `access`.
 */
typedef struct runtime_config_plugin {
    uint32_t size;
    const char *home;
    const spisor_value *names;
    const char *portable;
    const char *plugin;
    const spisor_value *config;
    const runtime_setting_declaration *settings;
    size_t setting_count;
    const runtime_secret_places *places;
    const spisor_value *access;
} runtime_config_plugin;

/** The key a get reads. First shape ends at `key`. */
typedef struct runtime_config_get_argument {
    uint32_t size;
    const char *key;
} runtime_config_get_argument;

/**
 * What a set answers: for a secret setting `secret` 1 and no previous value, so a secret never leaves through it;
 * otherwise the merged value the key held before the write, of kind NONE when it held none; and when its size reaches
 * it the `note` the user is told of what was saved, NULL for none, as config's `note` words it, of the value the
 * layer written now holds, and that the note a remembered setting keeps could not be written. First shape ends at `storage`.
 */
typedef struct runtime_config_set_answer {
    uint32_t size;
    uint32_t secret;
    spisor_value previous;
    void *storage;
    const char *note;
} runtime_config_set_answer;

/** What the user is told of a saved setting, a text for every interface to show as it is. First shape ends at `storage`. */
typedef struct runtime_config_note_answer {
    uint32_t size;
    const char *note;
    void *storage;
    /**
     * 1 when the note tells that a remembered setting is lost: it holds nothing, though it did and nobody emptied it, or the
     * portable layer's value applies in place of the application's own, which `get` then answers.
     */
    uint32_t is_lost;
} runtime_config_note_answer;

/**
 * The config service. Every operation answers MALFORMED for a home or portable place that is not absolute, no plugin,
 * `names` or `config` that is not a record, a declaration without a key, with a layer or type it does not know, with
 * choices that are not a list of texts, as a choice or multi-choice without one or more choices, or with a shape that
 * is unreadable or on a type it cannot narrow, a config
 * name or plugin id that is not one portable path segment, or places that are set but short of their first shape or
 * without an absolute secrets file, whether or not the key is a secret setting; and OUT_OF_MEMORY. A settings file
 * is read as the settings service reads one. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct runtime_config_definition {
    uint32_t size;
    void *context;
    /**
     * Every setting, merged, without the declared secrets.
     *
     * @param values the consumer's empty tree, filled with a record. Required.
     */
    spisor_status (*all)(void *context, const runtime_config_plugin *plugin, spisor_value_tree *values,
                         spisor_refusal *refusal);
    /**
     * One setting: a declared secret from the secrets service, any other from the merged settings without the
     * declared secrets below it.
     *
     * @param value the consumer's empty tree. Required.
     * @return OK; NONE when nothing holds the key, the key has an empty segment, or it lies inside a declared secret;
     * MALFORMED for no key; REFUSED as the secrets service refuses. A secret's text is overwritten when its tree is
     * released.
     */
    spisor_status (*get)(void *context, const runtime_config_plugin *plugin, const runtime_config_get_argument *argument,
                         spisor_value_tree *value, spisor_refusal *refusal);
    /**
     * Writes one setting, as the settings service's set writes one, or a declared secret through the secrets service:
     * text stores it and null removes it.
     *
     * @param answer the consumer's empty answer. Required.
     * @return OK; MALFORMED as the settings service's set; REFUSED as that set, for a value that would write into a
     * declared secret below its key, a secret setting whose value is neither text nor null or whose host has no secret
     * store, a value that would leave a declared setting the write reaches holding other than null or a value of its
     * type, choices and shape, the refusal naming the place inside it, or as the secrets service refuses.
     */
    spisor_status (*set)(void *context, const runtime_config_plugin *plugin, const runtime_settings_change *change,
                         runtime_config_set_answer *answer, spisor_refusal *refusal);
    void (*release_tree)(void *context, spisor_value_tree *tree);
    void (*release_set_answer)(void *context, runtime_config_set_answer *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
    /**
     * What the user is told of the setting at `key` as it stands: that a url they saved in it, in a setting a `network`
     * access entry of mode `connect` names, goes over plain http to an address of their private network, so other
     * devices there read what is sent to it, and that the address is another machine in another network. It names each
     * such url by its place in the setting, never by its text, which may hold a key. A setting inside `key`, or one
     * `key` lies inside, counts. Of a remembered setting it tells first, as a clause with what to do, that it is lost,
     * or that a settings file cannot be read, so nobody knows. Whoever shows a setting asks it of the setting's key;
     * whoever saves one is answered the same text as the set's `note`.
     *
     * @param answer the consumer's empty answer. Required.
     * @return OK with the note; NONE when there is nothing to tell; MALFORMED for no key; REFUSED as `get`.
     */
    spisor_status (*note)(void *context, const runtime_config_plugin *plugin, const runtime_config_get_argument *argument,
                          runtime_config_note_answer *answer, spisor_refusal *refusal);
    void (*release_note_answer)(void *context, runtime_config_note_answer *answer);
} runtime_config_definition;

/** The static runtime_config_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_config_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
