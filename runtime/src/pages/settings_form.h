#ifndef RUNTIME_PAGES_SETTINGS_FORM_H
#define RUNTIME_PAGES_SETTINGS_FORM_H

#include <stddef.h>

#include "cJSON.h"
#include "config.h"
#include "pages/field.h"

/**
 * One plugin's settings as the user fills them in, the few-needed ones last. `unread` says why the plugin's settings cannot
 * be read and what to do, NULL when they can; its fields then hold nothing and none is saved. `secrets_unread` says why it is
 * not known which secrets are stored, NULL when it is. `told` is what the last save has to tell the user of the values it
 * wrote, NULL for nothing. Freed with runtime_pages_settings_free.
 */
typedef struct runtime_pages_settings {
    cJSON *description;
    char *home;
    char *portable;
    char *secrets_file;
    runtime_secret_places secrets;
    runtime_config_request request;
    runtime_pages_field *fields;
    size_t field_count;
    char *unread;
    char *secrets_unread;
    char *told;
} runtime_pages_settings;

/** What one save did, a field counted in one of the two; both 0 when nothing was changed. */
typedef struct runtime_pages_saved {
    size_t saved;
    size_t refused;
} runtime_pages_saved;

/**
 * The settings of the plugin description describes, as the home of session, what runtime_ui_session answers, holds them.
 * Of a secret only whether it is stored is read. NULL when memory runs out.
 */
runtime_pages_settings *runtime_pages_settings_read(const cJSON *session, const cJSON *description);

void runtime_pages_settings_free(runtime_pages_settings *settings);

/** The field of the setting key, NULL for none. */
runtime_pages_field *runtime_pages_settings_field(const runtime_pages_settings *settings, const char *key);

/**
 * Takes what the user typed in field. A secret left empty is no change, whatever was typed before, and what is
 * typed for one replaces the choice to take it out. 0 when memory runs out.
 */
int runtime_pages_settings_type(runtime_pages_field *field, const char *text);

/** Chooses to take field's stored secret out with the next save, or takes that choice back; 0 when memory runs out. */
int runtime_pages_settings_take_out(runtime_pages_field *field);

/** Whether a field was changed and not saved. */
int runtime_pages_settings_are_edited(const runtime_pages_settings *settings);

/**
 * Saves every changed field, each on its own: one that is refused keeps what was typed and says why, and the others are
 * saved all the same. Waits for nobody: a field whose file another program holds stays changed and is counted in neither, with
 * *was_held set, for runtime_pages_settings_save_waiting. OK, also when some were refused; OUT_OF_MEMORY.
 */
spisor_status runtime_pages_settings_save(runtime_pages_settings *settings, int *was_held, runtime_pages_saved *saved);

/**
 * Saves as above what is still changed, waiting for whoever else writes as long for each field as lock_wait.h says, or until
 * stop; a field whose file is not let go by then is refused.
 */
spisor_status runtime_pages_settings_save_waiting(runtime_pages_settings *settings, download_cancel *stop,
                                                  runtime_pages_saved *saved);

#endif
