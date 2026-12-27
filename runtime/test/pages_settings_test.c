#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "fake_secret_backend.h"
#include "pages/settings_form.h"
#include "pages_home.h"
#include "runtime/ui.h"
#include "secrets.h"

#define PLUGIN "fixture-plugin"
#define SECRET "sesame-open-now"
#define MANIFEST                                                                                                     \
    "{\"id\": \"" PLUGIN "\", \"version\": \"1.0.0\", \"entry\": \"index.js\","                                      \
    " \"config\": {\"defaults\": {\"depth\": 2}}, \"settings\": {"                                                   \
    "\"trace\": {\"type\": \"toggle\", \"advanced\": true},"                                                         \
    "\"depth\": {\"type\": \"number\", \"label\": \"How deep\"},"                                                    \
    "\"mode\": {\"type\": \"choice\", \"choices\": [\"near\", \"far\"]},"                                            \
    "\"names\": {\"type\": \"list\"},"                                                                               \
    "\"token\": {\"type\": \"secret\"},"                                                                             \
    "\"title\": {\"type\": \"text\"}}}"

static const char *const MANIFESTS[] = {MANIFEST};

static runtime_pages_settings *read_form(const pages_home *home) {
    runtime_pages_settings *form = runtime_pages_settings_read(home->session, pages_home_description(home, PLUGIN));
    CHECK(form != NULL);
    return form;
}

static void type_in(runtime_pages_settings *form, const char *key, const char *text) {
    runtime_pages_field *field = runtime_pages_settings_field(form, key);
    CHECK(field != NULL && runtime_pages_settings_type(field, text));
}

static const char *held(const runtime_pages_settings *form, const char *key) {
    const runtime_pages_field *field = runtime_pages_settings_field(form, key);
    return field == NULL ? NULL : field->text;
}

static runtime_pages_saved save(runtime_pages_settings *form) {
    runtime_pages_saved saved = {0, 0};
    int was_held = 0;
    CHECK(runtime_pages_settings_save(form, &was_held, &saved) == SPISOR_OK && !was_held);
    return saved;
}

/** The secret the store of the form's home holds, "" for none, in fixed storage. */
static const char *stored_secret(const runtime_pages_settings *form) {
    static char kept[64];
    char *value = NULL;
    spisor_status status = runtime_get_secret(&form->secrets, PLUGIN, "token", &value, NULL);
    CHECK(status == SPISOR_OK || status == SPISOR_NONE);
    CHECK((size_t)snprintf(kept, sizeof kept, "%s", value == NULL ? "" : value) < sizeof kept);
    spisor_memory_release(value);
    return kept;
}

static void shows_what_is_set_with_the_few_needed_last(void) {
    pages_home home;
    pages_home_open(&home, "pages-shows", MANIFESTS, 1);
    runtime_pages_settings *form = read_form(&home);
    CHECK(form->field_count == 6 && form->unread == NULL);
    check_text(form->fields[0].key, "depth", "the first field");
    check_text(form->fields[0].label, "How deep", "its label");
    check_text(form->fields[0].text, "2", "its default");
    check_text(form->fields[5].key, "trace", "the last field");
    CHECK(runtime_pages_settings_field(form, "token")->secret == RUNTIME_PAGES_SECRET_ABSENT);
    CHECK(!runtime_pages_settings_are_edited(form));
    runtime_pages_settings_free(form);
    pages_home_close(&home);
}

static void saves_every_field_but_the_refused_ones(void) {
    pages_home home;
    pages_home_open(&home, "pages-refused", MANIFESTS, 1);
    runtime_pages_settings *form = read_form(&home);
    type_in(form, "depth", "7");
    type_in(form, "mode", "elsewhere");
    type_in(form, "names", "ulm, bonn");
    type_in(form, "title", "a title");
    runtime_pages_saved saved = save(form);
    CHECK(saved.saved == 3 && saved.refused == 1);
    const runtime_pages_field *refused = runtime_pages_settings_field(form, "mode");
    CHECK(refused->is_edited && refused->problem != NULL && strstr(refused->problem, "mode") != NULL);
    check_text(refused->text, "elsewhere", "what was typed in the refused field");
    runtime_pages_settings_free(form);
    form = read_form(&home);
    check_text(held(form, "depth"), "7", "the field before the refused one");
    check_text(held(form, "mode"), "", "the refused field, stored");
    check_text(held(form, "names"), "ulm, bonn", "the field after the refused one");
    check_text(held(form, "title"), "a title", "the last field");
    runtime_pages_settings_free(form);
    pages_home_close(&home);
}

static void keeps_a_secret_left_empty_and_takes_one_out_only_when_told(void) {
    pages_home home;
    pages_home_open(&home, "pages-secret", MANIFESTS, 1);
    runtime_pages_settings *form = read_form(&home);
    runtime_pages_field *token = runtime_pages_settings_field(form, "token");
    type_in(form, "token", SECRET);
    CHECK(save(form).saved == 1 && token->secret == RUNTIME_PAGES_SECRET_STORED);
    check_text(token->text, "", "the typed secret once it is stored");
    check_text(stored_secret(form), SECRET, "the stored secret");
    type_in(form, "token", "");
    CHECK(!token->is_edited);
    type_in(form, "title", "another");
    CHECK(save(form).saved == 1);
    check_text(stored_secret(form), SECRET, "the secret after its field was left empty");
    CHECK(runtime_pages_settings_take_out(token) && runtime_pages_settings_take_out(token));
    CHECK(save(form).saved == 0);
    check_text(stored_secret(form), SECRET, "the secret after the choice was taken back");
    CHECK(runtime_pages_settings_take_out(token));
    CHECK(save(form).saved == 1 && token->secret == RUNTIME_PAGES_SECRET_ABSENT);
    check_text(stored_secret(form), "", "the secret taken out");
    runtime_pages_settings_free(form);
    pages_home_close(&home);
}

/** The form of a home whose secrets lie in the store the fake stands in for. */
static runtime_pages_settings *read_form_of_the_store(pages_home *home) {
    cJSON *places = cJSON_GetObjectItemCaseSensitive(home->session, "places");
    cJSON_ReplaceItemInObjectCaseSensitive(places, "forceFileStore", cJSON_CreateFalse());
    return read_form(home);
}

static runtime_pages_secret state_of_token(const runtime_pages_settings *form) {
    return runtime_pages_settings_field(form, "token")->secret;
}

static void tells_that_a_secret_is_stored_without_reading_it(void) {
    pages_home home;
    pages_home_open(&home, "pages-stored", MANIFESTS, 1);
    fake_store_reset();
    fake_store_seed("spisor/" PLUGIN "-two/token", SECRET);
    runtime_pages_settings *form = read_form_of_the_store(&home);
    CHECK(state_of_token(form) == RUNTIME_PAGES_SECRET_ABSENT);
    runtime_pages_settings_free(form);
    fake_store_seed("spisor/" PLUGIN "/token", SECRET);
    int calls = fake_store_calls();
    form = read_form_of_the_store(&home);
    CHECK(state_of_token(form) == RUNTIME_PAGES_SECRET_STORED && form->secrets_unread == NULL);
    CHECK(fake_store_calls() == calls + 1 && fake_store_get_calls() == 0);
    check_text(held(form, "token"), "", "what the field holds of the stored secret");
    runtime_pages_settings_free(form);
    fake_store_reset();
    pages_home_close(&home);
}

static void says_that_a_store_does_not_tell_what_it_holds(void) {
    pages_home home;
    pages_home_open(&home, "pages-store-fails", MANIFESTS, 1);
    fake_store_reset();
    fake_store_behave(FAKE_STORE_FAILS);
    runtime_pages_settings *form = read_form_of_the_store(&home);
    CHECK(state_of_token(form) == RUNTIME_PAGES_SECRET_UNKNOWN && form->unread == NULL);
    CHECK(form->secrets_unread != NULL && strstr(form->secrets_unread, "credential store") != NULL);
    runtime_pages_settings_free(form);
    fake_store_behave(FAKE_STORE_UNAVAILABLE);
    form = read_form_of_the_store(&home);
    CHECK(state_of_token(form) == RUNTIME_PAGES_SECRET_ABSENT && form->secrets_unread == NULL);
    runtime_pages_settings_free(form);
    fake_store_reset();
    pages_home_close(&home);
}

static void tells_that_the_file_holds_a_secret(void) {
    pages_home home;
    pages_home_open(&home, "pages-file-holds", MANIFESTS, 1);
    runtime_pages_settings *form = read_form(&home);
    type_in(form, "token", SECRET);
    type_in(form, "token", "");
    CHECK(save(form).saved == 0 && state_of_token(form) == RUNTIME_PAGES_SECRET_ABSENT);
    type_in(form, "token", SECRET);
    CHECK(save(form).saved == 1);
    runtime_pages_settings_free(form);
    form = read_form(&home);
    CHECK(state_of_token(form) == RUNTIME_PAGES_SECRET_STORED);
    type_in(form, "token", "another");
    type_in(form, "token", "");
    CHECK(save(form).saved == 0);
    check_text(stored_secret(form), SECRET, "the secret after its field was typed in and emptied");
    runtime_pages_settings_free(form);
    pages_home_close(&home);
}

static void says_that_a_settings_file_cannot_be_read(void) {
    pages_home home;
    pages_home_open(&home, "pages-unread", MANIFESTS, 1);
    runtime_pages_settings *form = read_form(&home);
    type_in(form, "title", "kept");
    CHECK(save(form).saved == 1);
    runtime_pages_settings_free(form);
    write_text(home.laid.answer.installs[0].settings_file, "{\"title\": \"ke");
    form = read_form(&home);
    CHECK(form->unread != NULL && strstr(form->unread, "repair") != NULL);
    type_in(form, "title", "over it");
    runtime_pages_saved saved = save(form);
    CHECK(saved.saved == 0 && saved.refused == 0);
    runtime_pages_settings_free(form);
    pages_home_close(&home);
}

static void check_round_trip(uint32_t kind, const char *json, const char *text) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *value = parsed(json);
    cJSON *read = NULL;
    char *shown = runtime_pages_text_of(kind, value);
    check_text(shown, text, json);
    CHECK(runtime_pages_value_of(kind, shown, &read, &refusal) == SPISOR_OK && cJSON_Compare(value, read, 1));
    spisor_refusal_release(&refusal);
    spisor_memory_release(shown);
    cJSON_Delete(read);
    cJSON_Delete(value);
}

static void refuses(uint32_t kind, const char *text, const char *says) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *read = NULL;
    CHECK(runtime_pages_value_of(kind, text, &read, &refusal) == SPISOR_REFUSED && read == NULL);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, says) != NULL);
    spisor_refusal_release(&refusal);
}

static void reads_back_what_it_shows(void) {
    check_round_trip(RUNTIME_UI_FIELD_LIST, "[\"ulm\", \"bonn\"]", "ulm, bonn");
    check_round_trip(RUNTIME_UI_FIELD_LIST, "[\"ulm, or bonn\", \"\"]", "[\"ulm, or bonn\",\"\"]");
    check_round_trip(RUNTIME_UI_FIELD_LIST, "[\"[x]\"]", "[\"[x]\"]");
    check_round_trip(RUNTIME_UI_FIELD_LIST, "[]", "");
    check_round_trip(RUNTIME_UI_FIELD_KEY_VALUE, "{\"a\": \"1\", \"b\": \"\"}", "a=1, b=");
    check_round_trip(RUNTIME_UI_FIELD_KEY_VALUE, "{\"a=b\": \"1\"}", "{\"a=b\":\"1\"}");
    check_round_trip(RUNTIME_UI_FIELD_STRUCTURED, "\"text\"", "\"text\"");
    check_round_trip(RUNTIME_UI_FIELD_STRUCTURED, "null", "");
    check_round_trip(RUNTIME_UI_FIELD_NUMBER, "1.5", "1.5");
    check_round_trip(RUNTIME_UI_FIELD_TOGGLE, "true", "on");
    refuses(RUNTIME_UI_FIELD_NUMBER, "deep", "not a number");
    refuses(RUNTIME_UI_FIELD_NUMBER, "\"7\"", "not a number");
    refuses(RUNTIME_UI_FIELD_STRUCTURED, "{", "no JSON");
    refuses(RUNTIME_UI_FIELD_KEY_VALUE, "a=1, b", "name=value");
}

int main(void) {
    shows_what_is_set_with_the_few_needed_last();
    saves_every_field_but_the_refused_ones();
    keeps_a_secret_left_empty_and_takes_one_out_only_when_told();
    tells_that_a_secret_is_stored_without_reading_it();
    says_that_a_store_does_not_tell_what_it_holds();
    tells_that_the_file_holds_a_secret();
    says_that_a_settings_file_cannot_be_read();
    reads_back_what_it_shows();
    return check_summary("pages_settings_test");
}
