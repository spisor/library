#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "definition_fixture.h"
#include "fake_forge.h"
#include "identity_naula.h"
#include "runtime/identity.h"
#include "service_scratch.h"

#define HEX64 "5e3d9c4b2a1f0e9d8c7b6a5f4e3d2c1b0a9f8e7d6c5b4a3f2e1d0c9b8a7f6e5d"

static const runtime_identity_definition *identity(void) {
    return runtime_identity_definition_of();
}

/** Parses `id` into `parts`, which the caller releases. */
static spisor_status parse_into(const char *id, runtime_identity_parts *parts) {
    runtime_identity_id_argument argument = SPISOR_INIT(runtime_identity_id_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.id = id;
    status = identity()->parse(identity()->context, &argument, parts, &refusal);
    identity()->release_refusal(identity()->context, &refusal);
    return status;
}

static int is_valid(const char *id) {
    runtime_identity_parts parts = SPISOR_INIT(runtime_identity_parts);
    spisor_status status = parse_into(id, &parts);
    CHECK(status == SPISOR_OK || status == SPISOR_NONE);
    CHECK((status == SPISOR_OK) == (parts.kind != NULL));
    identity()->release_parts(identity()->context, &parts);
    return status == SPISOR_OK;
}

static void the_grammar_is_naulas(void) {
    static const char *const valid[] = {FAKE_ID, "git:" HEX64, FAKE_ID "/kernel", FAKE_ID "/a/b.c", "local:plugin-stub",
                                        "local:a:b"};
    static const char *const invalid[] = {"forge:1434954468", "gitea@git.example.com:123", "git:DD92836C",
                                          "git:dd92836", FAKE_ID "/..", FAKE_ID "/A", "local:", "calendar", ""};
    for (size_t index = 0; index < sizeof valid / sizeof valid[0]; index++) {
        if (!is_valid(valid[index])) {
            fprintf(stderr, "\"%s\" should be valid\n", valid[index]);
            check_failures++;
        }
    }
    for (size_t index = 0; index < sizeof invalid / sizeof invalid[0]; index++) {
        if (is_valid(invalid[index])) {
            fprintf(stderr, "\"%s\" should be invalid\n", invalid[index]);
            check_failures++;
        }
    }
}

static void a_git_id_parses_to_its_commit_and_path(void) {
    runtime_identity_parts parts = SPISOR_INIT(runtime_identity_parts);
    CHECK(parse_into(FAKE_ID "/a/b.c", &parts) == SPISOR_OK);
    check_text(parts.kind, "git", "kind");
    check_text(parts.commit, FAKE_ROOT, "commit");
    check_text(parts.path, "a/b.c", "path");
    CHECK(parts.name == NULL);
    identity()->release_parts(identity()->context, &parts);
    CHECK(parts.storage == NULL && parts.kind == NULL);
    CHECK(parse_into(FAKE_ID, &parts) == SPISOR_OK);
    CHECK(parts.path == NULL);
    identity()->release_parts(identity()->context, &parts);
}

static void a_local_id_has_a_name_and_no_commit(void) {
    runtime_identity_parts parts = SPISOR_INIT(runtime_identity_parts);
    CHECK(parse_into("local:x", &parts) == SPISOR_OK);
    check_text(parts.kind, "local", "kind");
    check_text(parts.name, "x", "local name");
    CHECK(parts.commit == NULL && parts.path == NULL);
    identity()->release_parts(identity()->context, &parts);
}

static void an_invalid_id_answers_none_and_no_parts(void) {
    runtime_identity_parts parts = SPISOR_INIT(runtime_identity_parts);
    CHECK(parse_into("forge:1", &parts) == SPISOR_NONE);
    CHECK(parts.kind == NULL && parts.commit == NULL && parts.name == NULL && parts.path == NULL);
    CHECK(parts.storage == NULL);
}

static void a_parse_without_an_id_is_malformed(void) {
    runtime_identity_parts parts = SPISOR_INIT(runtime_identity_parts);
    runtime_identity_id_argument argument = SPISOR_INIT(runtime_identity_id_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    check_refused(identity()->parse(identity()->context, &argument, &parts, &refusal), SPISOR_MALFORMED, &refusal,
                  "no id", "parse without an id");
    identity()->release_refusal(identity()->context, &refusal);
}

typedef struct folder_call {
    spisor_status status;
    runtime_identity_folder_answer answer;
    spisor_refusal refusal;
} folder_call;

static folder_call folder_of(const char *id) {
    runtime_identity_id_argument argument = SPISOR_INIT(runtime_identity_id_argument);
    folder_call call = {SPISOR_OK, SPISOR_INIT(runtime_identity_folder_answer), SPISOR_INIT(spisor_refusal)};
    argument.id = id;
    call.status = identity()->folder(identity()->context, &argument, &call.answer, &call.refusal);
    return call;
}

static void release_folder_call(folder_call *call) {
    identity()->release_folder_answer(identity()->context, &call->answer);
    identity()->release_refusal(identity()->context, &call->refusal);
}

static void expect_folder(const char *id, const char *expected) {
    folder_call call = folder_of(id);
    CHECK(call.status == SPISOR_OK);
    check_text(call.answer.folder, expected, id);
    release_folder_call(&call);
}

static void expect_no_folder(const char *id, spisor_status expected) {
    folder_call call = folder_of(id);
    if (!check_refused(call.status, expected, &call.refusal, NULL, id == NULL ? "(none)" : id) ||
        call.answer.folder != NULL) {
        fprintf(stderr, "%s should have no folder\n", id == NULL ? "(none)" : id);
        check_failures++;
    }
    release_folder_call(&call);
}

static void a_folder_swaps_the_colon_for_a_plus_and_the_slash_for_an_equals_sign(void) {
    expect_folder(FAKE_ID "/kernel", "git+" FAKE_ROOT "=kernel");
    expect_folder("local:plugin-stub", "local+plugin-stub");
    expect_folder("local:a/b", "local+a=b");
}

static void a_folder_no_portable_name_or_one_id_alone_can_carry_is_refused(void) {
    const char *const refused[] = {"local:a=b", "local:a+b", "local:a:b", "local:Foo", "local:a\\b", "local:a?"};
    for (size_t index = 0; index < sizeof refused / sizeof refused[0]; index++) {
        expect_no_folder(refused[index], SPISOR_REFUSED);
    }
    expect_no_folder(FAKE_ID "/a.", SPISOR_REFUSED);
    expect_no_folder("forge:12", SPISOR_MALFORMED);
    expect_no_folder("calendar", SPISOR_MALFORMED);
    expect_no_folder(NULL, SPISOR_MALFORMED);
}

typedef struct resolve_call {
    spisor_status status;
    runtime_identity_resolution answer;
    spisor_refusal refusal;
} resolve_call;

static char cache[1024];

/** Resolves `id` from the places of `at`, a NULL-terminated list, with what the user accepted, through `cache`. */
static resolve_call resolve_with(const char *id, const char *const *at, const char *accept_rewrite,
                                 const char *accept_number) {
    runtime_identity_resolve_argument argument = SPISOR_INIT(runtime_identity_resolve_argument);
    resolve_call call = {SPISOR_OK, SPISOR_INIT(runtime_identity_resolution), SPISOR_INIT(spisor_refusal)};
    size_t count = 0;
    while (at != NULL && at[count] != NULL) {
        count++;
    }
    argument.id = id;
    argument.at = at;
    argument.at_count = count;
    argument.cache = cache[0] == '\0' ? NULL : cache;
    argument.accept_rewrite = accept_rewrite;
    argument.accept_number = accept_number;
    call.status = identity()->resolve(identity()->context, &argument, &call.answer, &call.refusal);
    return call;
}

static void release_resolve_call(resolve_call *call) {
    identity()->release_resolution(identity()->context, &call->answer);
    identity()->release_refusal(identity()->context, &call->refusal);
}

static int resolved(const resolve_call *call, const char *label) {
    int matched = call->status == SPISOR_OK && !call->answer.needs_rewrite_acceptance &&
                  !call->answer.needs_number_acceptance;
    if (!matched) {
        fprintf(stderr, "%s: expected a resolution, got status %d and \"%s\"\n", label, (int)call->status,
                call->refusal.detail == NULL ? "(none)" : call->refusal.detail);
        check_failures++;
    }
    return matched;
}

/** naula's verdict on `home` in the answer, NULL when it gave none. */
static const runtime_identity_verdict *verdict_on(const runtime_identity_resolution *answer, const char *home) {
    for (size_t index = 0; index < answer->verdict_count; index++) {
        if (strcmp(answer->verdicts[index].home, home) == 0) {
            return &answer->verdicts[index];
        }
    }
    return NULL;
}

static void check_verdict(const runtime_identity_resolution *answer, const char *home, uint32_t admitted,
                          const char *code) {
    const runtime_identity_verdict *verdict = verdict_on(answer, home);
    if (verdict == NULL || verdict->admitted != admitted || strcmp(verdict->code, code) != 0) {
        fprintf(stderr, "%s: expected verdict %s (admitted %u), got %s\n", home, code, (unsigned)admitted,
                verdict == NULL ? "none" : verdict->code);
        check_failures++;
    }
}

static void start_forge(const char *label) {
    fake_forge_reset();
    scratch_in(cache, sizeof cache, "identity", label);
}

static void a_repo_resolves_to_the_homes_admitted_at_its_true_tip(void) {
    start_forge("admitted");
    const char *file = fake_forge_file("lib", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    fake_repo *alpha = fake_forge_add(10, "alpha", "lib", file);
    fake_forge_add(20, "bee", "lib", file);
    const char *at[] = {"forge:10", NULL};
    resolve_call call = resolve_with(FAKE_ID, at, NULL, NULL);
    if (resolved(&call, "admitted")) {
        check_text(call.answer.state, "current", "state");
        check_text(call.answer.true_tip, fake_forge_tip(alpha), "true tip");
        CHECK(call.answer.home_count == 2);
        check_text(call.answer.homes[0], "forge:10", "first home");
        check_text(call.answer.homes[1], "forge:20", "second home");
        check_text(call.answer.name, "lib", "name");
        CHECK(call.answer.verdict_count == 2);
        check_verdict(&call.answer, "forge:10", 1, "admitted");
        check_verdict(&call.answer, "forge:20", 1, "admitted");
    }
    release_resolve_call(&call);
}

/** A plugin whose repo.json names nested dependencies installs: an installer whose naula predates them refuses the file. */
static void a_repo_naming_nested_dependencies_resolves(void) {
    start_forge("nested");
    const char *file = "{\"format\":3,\"name\":\"lib\",\"homes\":[" FAKE_HOME("alpha") "],\"dependencies\":[{\"id\":"
                       "\"git:1111111111111111111111111111111111111111\",\"at\":[\"forge:30\"],\"commit\":"
                       "\"2222222222222222222222222222222222222222\",\"nested\":[\"core\"]}]}";
    fake_forge_add(10, "alpha", "lib", file);
    const char *at[] = {"forge:10", NULL};
    resolve_call call = resolve_with(FAKE_ID, at, NULL, NULL);
    if (resolved(&call, "nested dependencies")) {
        check_text(call.answer.name, "lib", "name");
        check_verdict(&call.answer, "forge:10", 1, "admitted");
    }
    release_resolve_call(&call);
}

/** bee extended the true tip while alpha, the place of at, still serves the version before it. */
static void a_stale_home_stays_admitted_and_is_surfaced_as_its_verdict(void) {
    start_forge("stale-home");
    const char *file = fake_forge_file("lib", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *first = fake_forge_grow("first", NULL, file);
    const char *second = fake_forge_grow("second", first, file);
    fake_forge_add(10, "alpha", "lib", NULL)->tip = first;
    fake_forge_add(20, "bee", "lib", NULL)->tip = second;
    const char *at[] = {"forge:10", NULL};
    resolve_call call = resolve_with(FAKE_ID, at, NULL, NULL);
    if (resolved(&call, "a stale home")) {
        check_text(call.answer.true_tip, second, "the true tip bee serves");
        CHECK(call.answer.home_count == 2);
        check_verdict(&call.answer, "forge:10", 1, "stale");
        check_verdict(&call.answer, "forge:20", 1, "admitted");
    }
    release_resolve_call(&call);
}

/** The repo.json names the repo lib while the host still calls it lib-old: the file wins, the host is warned. */
static void a_pending_rename_answers_the_name_its_true_tip_states(void) {
    start_forge("rename");
    fake_forge_add(10, "alpha", "lib-old", fake_forge_file("lib", FAKE_HOME("alpha")));
    const char *at[] = {"forge:10", NULL};
    resolve_call call = resolve_with(FAKE_ID, at, NULL, NULL);
    if (resolved(&call, "a pending rename")) {
        check_text(call.answer.name, "lib", "the name the true tip states");
        check_verdict(&call.answer, "forge:10", 1, "rename-pending");
    }
    release_resolve_call(&call);
}

static void a_fork_is_refused_as_a_copy(void) {
    start_forge("fork");
    fake_forge_add(10, "alpha", "lib", fake_forge_file("lib", FAKE_HOME("alpha")));
    fake_repo *fork = fake_forge_add(11, "mallory", "lib", fake_forge_file("lib", FAKE_HOME("mallory") "," FAKE_HOME("alpha")));
    fork->fork_parent = 10;
    const char *at[] = {"forge:11", NULL};
    resolve_call call = resolve_with(FAKE_ID, at, NULL, NULL);
    check_refused(call.status, SPISOR_REFUSED, &call.refusal, "copy-of", "a fork");
    CHECK(call.answer.home_count == 0);
    release_resolve_call(&call);
}

static void an_unknown_provider_is_refused_with_the_plugin_fix(void) {
    start_forge("unknown-provider");
    const char *at[] = {"nowhere:7", NULL};
    resolve_call call = resolve_with(FAKE_ID, at, NULL, NULL);
    CHECK(call.status == SPISOR_REFUSED && call.refusal.fix != NULL &&
          strstr(call.refusal.fix, "install a plugin that provides a resolver") != NULL);
    CHECK(call.refusal.detail != NULL && strstr(call.refusal.detail, "no provider is installed for nowhere") != NULL);
    release_resolve_call(&call);
}

/** alpha served `before` and the cache kept it; then alpha's history is force pushed to `after`, which lacks it. */
static void a_rewritten_history_needs_the_user_until_accepted(void) {
    start_forge("rewrite");
    const char *file = fake_forge_file("lib", FAKE_HOME("alpha"));
    const char *before = fake_forge_grow("before", NULL, file);
    const char *after = fake_forge_grow("after", NULL, file);
    fake_repo *alpha = fake_forge_add(10, "alpha", "lib", NULL);
    alpha->tip = before;
    const char *at[] = {"forge:10", NULL};
    resolve_call first = resolve_with(FAKE_ID, at, NULL, NULL);
    CHECK(resolved(&first, "before the rewrite"));
    release_resolve_call(&first);
    alpha->tip = after;
    resolve_call asked = resolve_with(FAKE_ID, at, NULL, NULL);
    CHECK(asked.status == SPISOR_OK && asked.answer.needs_rewrite_acceptance == 1);
    check_text(asked.answer.recorded_tip, before, "recorded tip");
    check_text(asked.answer.offered_tip, after, "offered tip");
    CHECK(asked.answer.home_count == 0 && asked.answer.state == NULL && asked.answer.verdict_count == 0);
    release_resolve_call(&asked);
    resolve_call wrong = resolve_with(FAKE_ID, at, before, NULL);
    CHECK(wrong.status == SPISOR_OK && wrong.answer.needs_rewrite_acceptance == 1);
    release_resolve_call(&wrong);
    resolve_call accepted = resolve_with(FAKE_ID, at, after, NULL);
    if (resolved(&accepted, "accepted rewrite")) {
        check_text(accepted.answer.true_tip, after, "the accepted tip");
    }
    release_resolve_call(&accepted);
    resolve_call again = resolve_with(FAKE_ID, at, NULL, NULL);
    CHECK(resolved(&again, "after acceptance"));
    release_resolve_call(&again);
}

/**
 * One consumer admitted bee at 20; bee is deleted and re-registered at 21, and another consumer admitted it there.
 * A third consumer whose at names both of their places reads both records, which disagree on bee's number.
 */
static void a_disagreeing_lineage(const char *label) {
    start_forge(label);
    const char *file = fake_forge_file("lib", FAKE_HOME("alpha") "," FAKE_HOME("bee") "," FAKE_HOME("gamma"));
    fake_forge_add(10, "alpha", "lib", file);
    fake_repo *bee = fake_forge_add(20, "bee", "lib", file);
    fake_forge_add(30, "gamma", "lib", file);
    const char *first_at[] = {"forge:10", NULL};
    resolve_call first = resolve_with(FAKE_ID, first_at, NULL, NULL);
    CHECK(resolved(&first, "the victim"));
    release_resolve_call(&first);
    bee->gone = 1;
    fake_forge_add(21, "bee", "lib", file);
    const char *second_at[] = {"forge:21", "forge:30", NULL};
    resolve_call second = resolve_with(FAKE_ID, second_at, NULL, NULL);
    release_resolve_call(&second);
}

static void a_disputed_number_needs_the_user_until_accepted(void) {
    const char *at[] = {"forge:10", "forge:30", NULL};
    a_disagreeing_lineage("number");
    resolve_call asked = resolve_with(FAKE_ID, at, NULL, NULL);
    CHECK(asked.status == SPISOR_OK && asked.answer.needs_number_acceptance == 1 && asked.answer.dispute_count == 1);
    if (asked.answer.dispute_count == 1) {
        check_text(asked.answer.disputes[0].account, "forge:bee", "disputed account");
        check_text(asked.answer.disputes[0].recorded_number, "forge:20", "recorded number");
        check_text(asked.answer.disputes[0].offered_number, "forge:21", "offered number");
        check_text(asked.answer.disputes[0].accept, "forge:bee=21", "how to accept it");
    }
    CHECK(asked.answer.home_count == 0 && asked.answer.needs_rewrite_acceptance == 0);
    release_resolve_call(&asked);
    resolve_call wrong = resolve_with(FAKE_ID, at, NULL, "forge:gamma=21,forge:bee=22");
    CHECK(wrong.status == SPISOR_OK && wrong.answer.needs_number_acceptance == 1);
    release_resolve_call(&wrong);
    resolve_call accepted = resolve_with(FAKE_ID, at, NULL, "forge:gamma=30,forge:bee=21");
    if (resolved(&accepted, "accepted number")) {
        int has_bee = 0;
        for (size_t index = 0; index < accepted.answer.home_count; index++) {
            has_bee |= strcmp(accepted.answer.homes[index], "forge:21") == 0;
        }
        CHECK(has_bee);
    }
    release_resolve_call(&accepted);
}

static naula_refusal refusal_of(const char *code, const char *fix) {
    naula_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = sizeof refusal;
    snprintf(refusal.code, sizeof refusal.code, "%s", code);
    refusal.fix = fix;
    return refusal;
}

static void a_refusal_that_asks_nothing_wins_over_a_declined_acceptance(void) {
    runtime_identity_acceptance acceptance;
    memset(&acceptance, 0, sizeof acceptance);
    acceptance.dispute_count = 1;
    naula_refusal for_the_number = refusal_of("number-disputed", NULL);
    naula_refusal fix_naming_the_callback = refusal_of("number-changed", "accept the new number through accept_number");
    naula_refusal copy = refusal_of("copy-of", "depend on the original");
    naula_refusal none = refusal_of("", NULL);
    CHECK(runtime_identity_needs_the_user(NAULA_OK, &none, &acceptance));
    CHECK(runtime_identity_needs_the_user(NAULA_REFUSED, &for_the_number, &acceptance));
    CHECK(!runtime_identity_needs_the_user(NAULA_REFUSED, &fix_naming_the_callback, &acceptance));
    CHECK(!runtime_identity_needs_the_user(NAULA_REFUSED, &copy, &acceptance));
    CHECK(!runtime_identity_needs_the_user(NAULA_UNREACHABLE, &copy, &acceptance));
    acceptance.dispute_count = 0;
    acceptance.rewrite_needed = 1;
    naula_refusal rewritten = refusal_of("history-rewritten", "accept the new history");
    CHECK(runtime_identity_needs_the_user(NAULA_REFUSED, &rewritten, &acceptance));
    CHECK(!runtime_identity_needs_the_user(NAULA_REFUSED, &copy, &acceptance));
}

static void a_resolve_without_what_it_needs_is_malformed(void) {
    start_forge("malformed");
    const char *at[] = {"forge:10", NULL};
    const char *bad_at[] = {"forge:zero", NULL};
    resolve_call call = resolve_with(FAKE_ID "/kernel", at, NULL, NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "not the id of a repo", "an id with a folder");
    release_resolve_call(&call);
    call = resolve_with("forge:10", at, NULL, NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "not the id of a repo", "a forge id");
    release_resolve_call(&call);
    call = resolve_with(FAKE_ID, NULL, NULL, NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "no at", "no at");
    release_resolve_call(&call);
    call = resolve_with(FAKE_ID, bad_at, NULL, NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "forge:zero", "a place that is none");
    release_resolve_call(&call);
    call = resolve_with(FAKE_ID, at, "forge:10", NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "accepted rewrite", "an accepted rewrite that is a place");
    release_resolve_call(&call);
    call = resolve_with(FAKE_ID, at, "DD92836CCA7C292258635112ECFE1ACB7B4F6ECD", NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "accepted rewrite", "an accepted rewrite in capitals");
    release_resolve_call(&call);
    snprintf(cache, sizeof cache, "relative/cache");
    call = resolve_with(FAKE_ID, at, NULL, NULL);
    check_refused(call.status, SPISOR_MALFORMED, &call.refusal, "cache", "a relative cache");
    release_resolve_call(&call);
}

static void a_token_goes_only_with_its_host(void) {
    runtime_identity_resolve_argument argument = SPISOR_INIT(runtime_identity_resolve_argument);
    runtime_identity_resolution answer = SPISOR_INIT(runtime_identity_resolution);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    const char *at[] = {"forge:10"};
    argument.id = FAKE_ID;
    argument.at = at;
    argument.at_count = 1;
    argument.token = "secret";
    check_refused(identity()->resolve(identity()->context, &argument, &answer, &refusal), SPISOR_MALFORMED, &refusal,
                  "token", "a token with no host");
    identity()->release_refusal(identity()->context, &refusal);
    argument.token_host = "github.com";
    argument.token = "two words";
    check_refused(identity()->resolve(identity()->context, &argument, &answer, &refusal), SPISOR_MALFORMED, &refusal,
                  "token", "a token with a space");
    identity()->release_refusal(identity()->context, &refusal);
}

static void a_short_argument_or_a_filled_answer_is_malformed(void) {
    runtime_identity_id_argument argument = SPISOR_INIT(runtime_identity_id_argument);
    runtime_identity_parts parts = SPISOR_INIT(runtime_identity_parts);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.id = FAKE_ID;
    argument.size = sizeof argument.size;
    check_refused(identity()->parse(identity()->context, &argument, &parts, &refusal), SPISOR_MALFORMED, &refusal,
                  "short of its first shape", "a short argument");
    identity()->release_refusal(identity()->context, &refusal);
    argument.size = sizeof argument;
    parts.storage = &parts;
    check_refused(identity()->parse(identity()->context, &argument, &parts, &refusal), SPISOR_MALFORMED, &refusal,
                  "short of its first shape", "an answer already holding storage");
    identity()->release_refusal(identity()->context, &refusal);
}

int main(void) {
    CHECK(identity()->size == sizeof(runtime_identity_definition));
    fake_forge_install();
    the_grammar_is_naulas();
    a_git_id_parses_to_its_commit_and_path();
    a_local_id_has_a_name_and_no_commit();
    an_invalid_id_answers_none_and_no_parts();
    a_parse_without_an_id_is_malformed();
    a_folder_swaps_the_colon_for_a_plus_and_the_slash_for_an_equals_sign();
    a_folder_no_portable_name_or_one_id_alone_can_carry_is_refused();
    a_repo_resolves_to_the_homes_admitted_at_its_true_tip();
    a_repo_naming_nested_dependencies_resolves();
    a_stale_home_stays_admitted_and_is_surfaced_as_its_verdict();
    a_pending_rename_answers_the_name_its_true_tip_states();
    a_fork_is_refused_as_a_copy();
    an_unknown_provider_is_refused_with_the_plugin_fix();
    a_rewritten_history_needs_the_user_until_accepted();
    a_disputed_number_needs_the_user_until_accepted();
    a_refusal_that_asks_nothing_wins_over_a_declined_acceptance();
    a_resolve_without_what_it_needs_is_malformed();
    a_token_goes_only_with_its_host();
    a_short_argument_or_a_filled_answer_is_malformed();
    return check_summary("identity_test");
}
