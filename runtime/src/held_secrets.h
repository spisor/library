#ifndef RUNTIME_HELD_SECRETS_H
#define RUNTIME_HELD_SECRETS_H

#include "cJSON.h"

/** The shortest secret that is taken out of a text: a shorter one stands in ordinary words, and would name itself there. */
#define RUNTIME_SHORTEST_HIDDEN_SECRET 8

/**
 * text with every value of secrets, an object of texts or NULL, replaced by `<name>`, as it stands and as JSON escapes
 * it, freed; NULL when memory runs out.
 */
char *runtime_text_without(const char *text, const cJSON *secrets);

/**
 * runtime_text_without for the end of a longer text, whose beginning was cut off anywhere: without the end of a secret
 * it begins with, too.
 */
char *runtime_cut_text_without(const char *text, const cJSON *secrets);

/** Overwrites the texts of secrets, an object of texts or NULL, and deletes it. */
void runtime_free_secrets(cJSON *secrets);

/**
 * Has runtime_text_without_held_secrets hide secrets, which it then owns, until runtime_forget_held_secrets.
 *
 * @implNote The process runs one action, whose secrets its plugins can hand to their log or their failure from any
 * thread, so they are set before the plugins start and forgotten once they and the log's writer ended.
 */
void runtime_hold_secrets(cJSON *secrets);

void runtime_forget_held_secrets(void);

/** runtime_text_without the secrets held. */
char *runtime_text_without_held_secrets(const char *text);

#endif
