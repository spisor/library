#include "fake_forge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "identity_naula.h"
#include "naula/memory.h"
#include "naula/provider.h"
#include "download/sha256.h"

#define REPO_LIMIT 64
#define TEXT_LIMIT 32
#define TEXT_SIZE 2048
#define COMMIT_LIMIT 128
#define COMMIT_SIZE 65

typedef struct fake_commit {
    char id[COMMIT_SIZE];
    char parent[COMMIT_SIZE];
    char second_parent[COMMIT_SIZE];
    const char *file;
} fake_commit;

static fake_repo repos[REPO_LIMIT];
static size_t repo_count;
static char texts[TEXT_LIMIT][TEXT_SIZE];
static size_t text_count;
static fake_commit commits[COMMIT_LIMIT];
static size_t commit_count;
static const char *default_index;
static const char *default_index_url;
static unsigned calls;
static unsigned calls_with_token;
static char last_token[128];

static void require(int condition, const char *what) {
    if (!condition) {
        fprintf(stderr, "the fake forge is full: %s\n", what);
        abort();
    }
}

/** Counts a call and the token it carried, so a test sees where a token went. */
static void note(const char *token) {
    calls++;
    if (token != NULL) {
        calls_with_token++;
        snprintf(last_token, sizeof last_token, "%s", token);
    }
}

unsigned fake_forge_calls(void) {
    return calls;
}

unsigned fake_forge_calls_with_token(const char *token) {
    return calls_with_token > 0 && strcmp(last_token, token) == 0 ? calls_with_token : 0;
}

void fake_forge_reset(void) {
    memset(repos, 0, sizeof repos);
    repo_count = 0;
    text_count = 0;
    commit_count = 0;
    calls = 0;
    calls_with_token = 0;
    last_token[0] = '\0';
}

fake_repo *fake_forge_add(uint64_t number, const char *account, const char *name, const char *file) {
    require(repo_count < REPO_LIMIT, "repos");
    fake_repo *repo = &repos[repo_count++];
    memset(repo, 0, sizeof *repo);
    repo->number = number;
    repo->account = account;
    repo->name = name;
    repo->file = file;
    repo->index = default_index;
    repo->index_url = default_index_url;
    return repo;
}

void fake_forge_release_everything(const char *index, const char *url) {
    default_index = index;
    default_index_url = url;
}

const char *fake_forge_file(const char *name, const char *homes) {
    require(text_count < TEXT_LIMIT, "files");
    char *text = texts[text_count++];
    snprintf(text, TEXT_SIZE, "{\"format\":2,\"name\":\"%s\",\"importName\":\"plugin\",\"homes\":[%s]}", name, homes);
    return text;
}

static fake_commit *commit_by_id(const char *id) {
    for (size_t index = 0; id != NULL && index < commit_count; index++) {
        if (strcmp(commits[index].id, id) == 0) {
            return &commits[index];
        }
    }
    return NULL;
}

static const char *add_commit(const char *id, const char *parent, const char *file) {
    fake_commit *existing = commit_by_id(id);
    if (existing != NULL) {
        return existing->id;
    }
    require(commit_count < COMMIT_LIMIT, "commits");
    fake_commit *made = &commits[commit_count++];
    snprintf(made->id, sizeof made->id, "%s", id);
    snprintf(made->parent, sizeof made->parent, "%s", parent == NULL ? "" : parent);
    made->second_parent[0] = '\0';
    made->file = file;
    return made->id;
}

/** A 40 hex commit id derived from the label, so one label always names one commit. */
static void id_of(const char *label, char id[COMMIT_SIZE]) {
    download_sha256 hash;
    char hex[DOWNLOAD_SHA256_HEX_SIZE];
    download_sha256_start(&hash);
    download_sha256_add(&hash, (const uint8_t *)label, strlen(label));
    download_sha256_hex(&hash, hex);
    snprintf(id, COMMIT_SIZE, "%.40s", hex);
}

const char *fake_forge_grow(const char *label, const char *parent, const char *file) {
    char id[COMMIT_SIZE];
    const char *base = add_commit(parent == NULL ? FAKE_ROOT : parent, NULL, NULL);
    id_of(label, id);
    return add_commit(id, base, file);
}

static const char *root_of(const fake_repo *repo) {
    return repo->root == NULL ? FAKE_ROOT : repo->root;
}

const char *fake_forge_merge(const char *label, const char *first, const char *second, const char *file) {
    char id[COMMIT_SIZE];
    id_of(label, id);
    const char *made = add_commit(id, first, file);
    fake_commit *merge = commit_by_id(made);
    snprintf(merge->second_parent, sizeof merge->second_parent, "%s", second);
    return made;
}

const char *fake_forge_tip(fake_repo *repo) {
    if (repo->tip != NULL) {
        return repo->tip;
    }
    const char *root = add_commit(root_of(repo), NULL, NULL);
    if (repo->file == NULL) {
        return root;
    }
    char label[TEXT_SIZE + COMMIT_SIZE + 1];
    char id[COMMIT_SIZE];
    snprintf(label, sizeof label, "%s %s", root, repo->file);
    id_of(label, id);
    return add_commit(id, root, repo->file);
}

/** Whether `from` reaches `target` along its parents. */
static int reaches(const char *from, const char *target) {
    const fake_commit *at = commit_by_id(from);
    if (at == NULL) {
        return 0;
    }
    if (strcmp(at->id, target) == 0) {
        return 1;
    }
    return reaches(at->parent, target) || reaches(at->second_parent, target);
}

/** The live repo of a number; a gone one answers NOT_FOUND, as a provider answers a deleted repo. */
static fake_repo *by_number(uint64_t number) {
    for (size_t index = repo_count; index > 0; index--) {
        if (repos[index - 1].number == number) {
            return &repos[index - 1];
        }
    }
    return NULL;
}

/** The commit `ref` names on `repo`: its working branch, or a commit that branch reaches; NULL for neither. */
static const fake_commit *resolve_ref(fake_repo *repo, const char *ref) {
    const char *tip = fake_forge_tip(repo);
    if (strcmp(ref, "development") == 0 || strcmp(ref, "main") == 0) {
        return commit_by_id(tip);
    }
    return reaches(tip, ref) ? commit_by_id(ref) : NULL;
}

static naula_status refuse(naula_refusal *refusal, naula_status status, const char *code) {
    naula_refuse(refusal, code, "fix the fake forge", "the fake forge answered %s", code);
    return status;
}

static naula_status reach(const fake_repo *repo, naula_refusal *refusal) {
    if (repo == NULL || repo->gone) {
        return refuse(refusal, NAULA_NOT_FOUND, "not_found");
    }
    if (repo->times_out) {
        return refuse(refusal, NAULA_TIMED_OUT, "timed_out");
    }
    return repo->refused_with != NULL ? refuse(refusal, NAULA_REFUSED, repo->refused_with) : NAULA_OK;
}

static naula_status describe(void *context, uint32_t *supported, int *anonymous_lookup) {
    (void)context;
    *supported = NAULA_OP_LOOKUP | NAULA_OP_FIND | NAULA_OP_READ_FILE | NAULA_OP_CONTAINS | NAULA_OP_COMMIT |
                 NAULA_OP_RELEASE_INDEX;
    *anonymous_lookup = 1;
    return NAULA_OK;
}

static naula_status lookup(void *context, const char *host, uint64_t number, const char *token,
                           naula_repository *out, naula_refusal *refusal) {
    (void)context;
    (void)host;
    note(token);
    const fake_repo *repo = by_number(number);
    naula_status status = reach(repo, refusal);
    if (status != NAULA_OK) {
        return status;
    }
    uint32_t size = out->size;
    memset(out, 0, sizeof *out);
    out->size = size;
    out->number = number;
    out->fork_parent = repo->fork_parent;
    out->account = naula_memory_duplicate_text(repo->account);
    out->name = naula_memory_duplicate_text(repo->name);
    out->default_branch = naula_memory_duplicate_text("main");
    if (out->account == NULL || out->name == NULL || out->default_branch == NULL) {
        naula_repository_release(out);
        return NAULA_OUT_OF_MEMORY;
    }
    return NAULA_OK;
}

static naula_status find(void *context, const char *host, const char *account, const char *name, const char *token,
                         uint64_t *number, naula_refusal *refusal) {
    (void)context;
    (void)host;
    (void)refusal;
    note(token);
    *number = 0;
    for (size_t index = 0; index < repo_count; index++) {
        const fake_repo *repo = &repos[index];
        if (!repo->gone && strcmp(repo->account, account) == 0 && strcmp(repo->name, name) == 0) {
            *number = repo->number;
        }
    }
    return NAULA_OK;
}

static naula_status read_file(void *context, const char *host, uint64_t number, const char *ref, const char *path,
                              const char *token, uint8_t **bytes, size_t *length, naula_refusal *refusal) {
    (void)context;
    (void)host;
    note(token);
    *bytes = NULL;
    *length = 0;
    fake_repo *repo = by_number(number);
    naula_status status = reach(repo, refusal);
    if (status != NAULA_OK) {
        return status;
    }
    const fake_commit *found = resolve_ref(repo, ref);
    if (found == NULL || found->file == NULL || strcmp(path, "repo.json") != 0) {
        return refuse(refusal, NAULA_REFUSED, "missing_file_or_ref");
    }
    *length = strlen(found->file);
    *bytes = naula_memory_allocate(*length + 1);
    if (*bytes == NULL) {
        *length = 0;
        return NAULA_OUT_OF_MEMORY;
    }
    memcpy(*bytes, found->file, *length + 1);
    return NAULA_OK;
}

static naula_status contains(void *context, const char *host, uint64_t number, const char *ref, const char *commit,
                             const char *token, int *contained, naula_refusal *refusal) {
    (void)context;
    (void)host;
    note(token);
    *contained = 0;
    fake_repo *repo = by_number(number);
    naula_status status = reach(repo, refusal);
    if (status != NAULA_OK) {
        return status;
    }
    if (repo->contains_times_out_for != NULL && strcmp(commit, repo->contains_times_out_for) == 0) {
        return refuse(refusal, NAULA_TIMED_OUT, "timed_out");
    }
    const fake_commit *tip = resolve_ref(repo, ref);
    if (tip == NULL) {
        return refuse(refusal, NAULA_REFUSED, "missing_commit_or_ref");
    }
    *contained = repo->contains_lies || reaches(tip->id, commit);
    return NAULA_OK;
}

static naula_status read_commit(void *context, const char *host, uint64_t number, const char *ref, const char *token,
                                naula_commit *out, naula_refusal *refusal) {
    (void)context;
    (void)host;
    note(token);
    fake_repo *repo = by_number(number);
    naula_status status = reach(repo, refusal);
    if (status != NAULA_OK) {
        return status;
    }
    const fake_commit *found = resolve_ref(repo, ref);
    if (found == NULL) {
        return refuse(refusal, NAULA_REFUSED, "missing_commit_or_ref");
    }
    snprintf(out->id, sizeof out->id, "%s", found->id);
    snprintf(out->first_parent, sizeof out->first_parent, "%s", found->parent);
    out->parent_count = (found->parent[0] != '\0' ? 1u : 0u) + (found->second_parent[0] != '\0' ? 1u : 0u);
    return NAULA_OK;
}

static naula_status list_repos(void *context, const char *host, const char *account, const char *token,
                               naula_repository **out, size_t *count, naula_refusal *refusal) {
    (void)context;
    (void)host;
    (void)account;
    (void)token;
    *out = NULL;
    *count = 0;
    return refuse(refusal, NAULA_REFUSED, "unsupported_operation");
}

/** The index as the repo offers it, FAKE_TIP_MARK standing for the commit its working branch serves; NULL out of memory. */
static char *offered_index(fake_repo *repo) {
    const char *mark = strstr(repo->index, FAKE_TIP_MARK);
    const char *tip = mark == NULL ? "" : fake_forge_tip(repo);
    size_t mark_length = mark == NULL ? 0 : strlen(FAKE_TIP_MARK);
    size_t length = strlen(repo->index) - mark_length + strlen(tip);
    char *text = naula_memory_allocate(length + 1);
    if (text == NULL) {
        return NULL;
    }
    if (mark == NULL) {
        memcpy(text, repo->index, length + 1);
        return text;
    }
    size_t before = (size_t)(mark - repo->index);
    memcpy(text, repo->index, before);
    memcpy(text + before, tip, strlen(tip));
    memcpy(text + before + strlen(tip), mark + mark_length, strlen(mark + mark_length) + 1);
    return text;
}

static naula_status release_index(void *context, const char *host, uint64_t number, const char *tag,
                                  const char *asset, const char *token, naula_release_index *out,
                                  naula_refusal *refusal) {
    (void)context;
    (void)host;
    note(token);
    out->bytes = NULL;
    out->length = 0;
    out->url = NULL;
    fake_repo *repo = by_number(number);
    naula_status status = reach(repo, refusal);
    if (status != NAULA_OK) {
        return status;
    }
    repo->release_reads++;
    if (repo->release_refused_with != NULL) {
        return refuse(refusal, NAULA_REFUSED, repo->release_refused_with);
    }
    if (tag != NULL || strcmp(asset, "weivel-index.json") != 0 || repo->index == NULL) {
        return refuse(refusal, NAULA_REFUSED, "no_index_asset");
    }
    char *text = offered_index(repo);
    out->url = naula_memory_duplicate_text(repo->index_url);
    if (text == NULL || out->url == NULL) {
        naula_memory_release(text);
        naula_release_index_release(out);
        return NAULA_OUT_OF_MEMORY;
    }
    out->bytes = (uint8_t *)text;
    out->length = strlen(text);
    return NAULA_OK;
}

/** A reader only: its size ends at the first shape, so the registry asks it for no writes. */
static const naula_provider provider = {.size = (uint32_t)(offsetof(naula_provider, release_index) +
                                                         sizeof(((const naula_provider *)0)->release_index)),
                                        .word = "forge",
                                        .describe = describe,
                                        .lookup = lookup,
                                        .find = find,
                                        .read_file = read_file,
                                        .contains = contains,
                                        .commit = read_commit,
                                        .list_repos = list_repos,
                                        .release_index = release_index};

void fake_forge_install(void) {
    static int installed;
    if (installed) {
        return;
    }
    naula_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = sizeof refusal;
    if (runtime_identity_register_provider(&provider, &refusal) != NAULA_OK) {
        fprintf(stderr, "the fake forge could not be registered: %s\n", refusal.detail);
        abort();
    }
    installed = 1;
}
