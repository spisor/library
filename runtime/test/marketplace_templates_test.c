#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "spisor/allocation.h"
#include "cJSON.h"
#include "marketplace_check.h"
#include "spisor/file.h"

#define SKIP_STATUS 77
#define COMMIT_LENGTH 40
#define NAULA_COMMIT_PREFIX "naula_commit="
#define NAULA_BY_NUMBER "https://api.github.com/repositories/1472199689"
#define FIRST_SIBLINGS "naula/build/bin/naula siblings\n"
#define SECOND_SIBLINGS "naula/build/bin/naula siblings --repo siblings/library\n"
#define DOWNLOAD_PIN_SOURCE "naula/repo.json"
#define DOWNLOAD_BY_NUMBER "https://api.github.com/repositories/$download_number"
#define DOWNLOAD_PLACE "git init -q naula/siblings/download"
#define NAULA_BUILD "cmake -S naula -B naula/build"
#define LIBRARY_ID "git:47990e995ce01f1ae67bc22efb0559e9542ee1f0"
#define LIBRARY_PATH "siblings/library"
#define TOKEN_HOST_OPTION "--token-host"
#define TOKEN_ENV_OPTION "--token-env"
#define INSTANCE_TOKEN_OPTIONS "--token-env LOOKUP_TOKEN --token-host \"$instance\""
#define OPTIONAL_TOKEN_OPTIONS "--token-env MARKETPLACE_LOOKUP_TOKEN --token-host github.com"
#define BUILD_COMMAND "siblings/library/build/bin/spisor-host marketplace build --list marketplace.json --out marketplace.generated.json"

typedef struct template_host {
    const char *host;
    const char *ci_file;
    const char *publish_marker;
    const char *token_options;
    int minimum_entries;
} template_host;

static const template_host HOSTS[] = {
    {"github", ".github/workflows/marketplace.yml", "actions/deploy-pages", "--token-env GITHUB_TOKEN --token-host github.com", 1},
    {"gitlab", ".gitlab-ci.yml", "pages: true", OPTIONAL_TOKEN_OPTIONS, 1},
    {"bitbucket", "bitbucket-pipelines.yml", ".bitbucket.io", OPTIONAL_TOKEN_OPTIONS, 1},
    {"codeberg", ".forgejo/workflows/marketplace.yml", "git push --force origin pages", INSTANCE_TOKEN_OPTIONS, 0},
    {"forgejo", ".forgejo/workflows/marketplace.yml", "git push --force origin pages", INSTANCE_TOKEN_OPTIONS, 0},
    {"gitea", ".gitea/workflows/marketplace.yml", "git push --force origin pages", INSTANCE_TOKEN_OPTIONS, 0},
};
#define HOST_COUNT (sizeof HOSTS / sizeof HOSTS[0])

static char *read_text(const char *root, const char *host, const char *file) {
    char path[1024];
    snprintf(path, sizeof path, "%s/marketplace-template-%s/%s", root, host, file);
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    if (bytes == NULL) {
        fprintf(stderr, "missing file: %s\n", path);
        check_failures++;
        return NULL;
    }
    char *text = spisor_memory_allocate_zeroed(length + 1, 1);
    if (text == NULL) {
        spisor_memory_release(bytes);
        fprintf(stderr, "out of memory reading %s\n", path);
        check_failures++;
        return NULL;
    }
    memcpy(text, bytes, length);
    spisor_memory_release(bytes);
    return text;
}

static int is_hex(char character) {
    return isdigit((unsigned char)character) || (character >= 'a' && character <= 'f');
}

static int is_commit(const char *text) {
    size_t run = 0;
    while (is_hex(text[run])) {
        run++;
    }
    return run == COMMIT_LENGTH && text[run] == '\0';
}

static int commit_after(const char *text, const char *prefix, char *commit) {
    const char *found = strstr(text, prefix);
    if (found == NULL) {
        return 0;
    }
    const char *start = found + strlen(prefix);
    size_t run = 0;
    while (is_hex(start[run])) {
        run++;
    }
    if (run != COMMIT_LENGTH) {
        return 0;
    }
    memcpy(commit, start, COMMIT_LENGTH);
    commit[COMMIT_LENGTH] = '\0';
    return 1;
}

static void checks_the_list(const char *root, const template_host *host) {
    char *text = read_text(root, host->host, "marketplace.json");
    if (text == NULL) {
        return;
    }
    cJSON *list = cJSON_Parse(text);
    char problem[256] = "not json";
    CHECK(list != NULL && runtime_marketplace_check_list(list, problem, sizeof problem));
    if (list == NULL || !runtime_marketplace_check_list(list, problem, sizeof problem)) {
        fprintf(stderr, "%s marketplace.json: %s\n", host->host, problem);
    }
    CHECK(list != NULL && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(list, "entries")) >= host->minimum_entries);
    cJSON_Delete(list);
    spisor_memory_release(text);
}

static void check_shared(const char *commit, char *shared, const char *label) {
    if (shared[0] == '\0') {
        memcpy(shared, commit, COMMIT_LENGTH + 1);
    }
    check_text(commit, shared, label);
}

static const cJSON *library_dependency(const cJSON *file) {
    const cJSON *dependency = NULL;
    cJSON_ArrayForEach(dependency, cJSON_GetObjectItemCaseSensitive(file, "dependencies")) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(dependency, "id");
        if (cJSON_IsString(id) && strcmp(id->valuestring, LIBRARY_ID) == 0) {
            return dependency;
        }
    }
    return NULL;
}

static void checks_the_repo_file(const char *root, const template_host *host, char *shared_library_commit) {
    char *text = read_text(root, host->host, "repo.json");
    if (text == NULL) {
        return;
    }
    cJSON *file = cJSON_Parse(text);
    const cJSON *format = cJSON_GetObjectItemCaseSensitive(file, "format");
    const cJSON *dependency = library_dependency(file);
    const cJSON *path = cJSON_GetObjectItemCaseSensitive(dependency, "path");
    const cJSON *commit = cJSON_GetObjectItemCaseSensitive(dependency, "commit");
    if (!cJSON_IsNumber(format) || format->valuedouble != 2 || dependency == NULL || !cJSON_IsString(path) ||
        strcmp(path->valuestring, LIBRARY_PATH) != 0 || !cJSON_IsString(commit) || !is_commit(commit->valuestring)) {
        fprintf(stderr, "%s repo.json: must be format 2 and list the library as %s at a commit in %s\n", host->host,
                LIBRARY_ID, LIBRARY_PATH);
        check_failures++;
    } else {
        check_shared(commit->valuestring, shared_library_commit, host->host);
    }
    cJSON_Delete(file);
    spisor_memory_release(text);
}

static int count_of(const char *text, const char *fragment) {
    int count = 0;
    for (const char *at = strstr(text, fragment); at != NULL; at = strstr(at + 1, fragment)) {
        count++;
    }
    return count;
}

static void checks_the_token_goes_to_one_named_host(const template_host *host, const char *text) {
    if (strstr(text, host->token_options) == NULL || count_of(text, TOKEN_HOST_OPTION) != 1 ||
        count_of(text, TOKEN_ENV_OPTION) != 1) {
        fprintf(stderr, "%s: %s must pass exactly \"%s\" and no other token option\n", host->host, host->ci_file,
                host->token_options);
        check_failures++;
    }
    if (strstr(text, "grep") != NULL) {
        fprintf(stderr, "%s: %s decides the token with grep\n", host->host, host->ci_file);
        check_failures++;
    }
}

static void checks_the_library_comes_by_id(const template_host *host, const char *text) {
    if (strstr(text, NAULA_BY_NUMBER) == NULL || strstr(text, FIRST_SIBLINGS) == NULL ||
        strstr(text, SECOND_SIBLINGS) == NULL || strstr(text, "fetch --depth 1 https://github.com/") != NULL) {
        fprintf(stderr, "%s: %s must fetch naula by its number, place the library and its siblings with naula, and "
                        "fetch nothing by url\n", host->host, host->ci_file);
        check_failures++;
    }
}

/** naula builds on download before `naula siblings` can place it, so the pipeline fetches naula's own pin of it first. */
static void checks_download_comes_before_naula_builds(const template_host *host, const char *text) {
    const char *placed = strstr(text, DOWNLOAD_PLACE);
    const char *built = strstr(text, NAULA_BUILD);
    if (placed == NULL || built == NULL || placed > built || strstr(text, DOWNLOAD_PIN_SOURCE) == NULL ||
        strstr(text, DOWNLOAD_BY_NUMBER) == NULL) {
        fprintf(stderr, "%s: %s must fetch download by the number and commit naula's repo.json pins, into "
                        "naula/siblings/download, before building naula\n", host->host, host->ci_file);
        check_failures++;
    }
}

static void checks_the_pipeline(const char *root, const template_host *host, char *shared_naula_commit) {
    char *text = read_text(root, host->host, host->ci_file);
    if (text == NULL) {
        return;
    }
    char commit[COMMIT_LENGTH + 1];
    CHECK(commit_after(text, NAULA_COMMIT_PREFIX, commit));
    if (commit_after(text, NAULA_COMMIT_PREFIX, commit)) {
        check_shared(commit, shared_naula_commit, host->host);
    }
    checks_the_library_comes_by_id(host, text);
    checks_download_comes_before_naula_builds(host, text);
    CHECK(strstr(text, BUILD_COMMAND) != NULL);
    checks_the_token_goes_to_one_named_host(host, text);
    if (strstr(text, host->publish_marker) == NULL) {
        fprintf(stderr, "%s: %s does not publish (expected \"%s\")\n", host->host, host->ci_file, host->publish_marker);
        check_failures++;
    }
    spisor_memory_release(text);
}

static int count_numbered_steps(const char *text) {
    int count = 0;
    for (const char *line = text; line != NULL; line = strchr(line, '\n') == NULL ? NULL : strchr(line, '\n') + 1) {
        if (line[0] == '1' + count && line[1] == '.' && line[2] == ' ') {
            count++;
        }
    }
    return count;
}

static void checks_the_content(const char *root, const template_host *host) {
    char *text = read_text(root, host->host, "CONTENT.md");
    if (text == NULL) {
        return;
    }
    int steps = count_numbered_steps(text);
    if (steps != 5) {
        fprintf(stderr, "%s CONTENT.md: %d numbered steps, expected 5\n", host->host, steps);
        check_failures++;
    }
    if (strstr(text, "The token goes only to ") == NULL || strstr(text, "without a token") == NULL ||
        strstr(text, "last copy") != NULL) {
        fprintf(stderr, "%s CONTENT.md: must name the token's host, say another host builds without a token, and not promise a last copy\n",
                host->host);
        check_failures++;
    }
    if (strstr(text, "Documentation: https://") == NULL) {
        fprintf(stderr, "%s CONTENT.md: no \"Documentation: https://\" line\n", host->host);
        check_failures++;
    }
    spisor_memory_release(text);
}

int main(void) {
    const char *root = SPISOR_MARKETPLACE_TEMPLATES_PATH;
    if (root[0] == '\0') {
        printf("skipped: configure with -DSPISOR_MARKETPLACE_TEMPLATES_PATH=<folder holding marketplace-template-*>\n");
        return SKIP_STATUS;
    }
    char probe[1024];
    snprintf(probe, sizeof probe, "%s/marketplace-template-github/.git/HEAD", root);
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(probe, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    if (bytes == NULL) {
        printf("skipped: no template checkouts under %s\n", root);
        return SKIP_STATUS;
    }
    spisor_memory_release(bytes);
    char shared_naula_commit[COMMIT_LENGTH + 1] = "";
    char shared_library_commit[COMMIT_LENGTH + 1] = "";
    for (size_t index = 0; index < HOST_COUNT; index++) {
        checks_the_list(root, &HOSTS[index]);
        checks_the_repo_file(root, &HOSTS[index], shared_library_commit);
        checks_the_pipeline(root, &HOSTS[index], shared_naula_commit);
        checks_the_content(root, &HOSTS[index]);
    }
    return check_summary("marketplace_templates_test");
}
