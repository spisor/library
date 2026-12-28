#ifndef RUNTIME_TEST_PAGES_WORLD_H
#define RUNTIME_TEST_PAGES_WORLD_H

#include "child_start_fixture.h"

#include "child_process.h"
#include "directory_listing.h"
#include "known_process.h"
#include "page_book.h"
#include "pages/pages.h"
#include "pause.h"
#include "runtime/pages.h"
#include "text_copy.h"

/**
 * @file
 * The pages over a registered host with an invented plugin whose actions start real children, everything they read and write
 * below the test's scratch folder, its secrets in a file there.
 */

#define PREFIX "shared/"
#define PLUGINS_PAGE PREFIX "plugins"
#define PLUGIN_PAGE PREFIX "plugin/" PLUGIN
#define ACTION_PAGE(action) PREFIX "action/" PLUGIN "/" action
#define AGREE_PAGE(action) PREFIX "agree/" PLUGIN "/" action
#define KEY "sesame-open-now"
#define PATIENCE_MILLISECONDS 20000.0
/** Far below the five seconds a lock is waited for, so that a page that took longer waited for one. */
#define ANSWERED_WITHIN_MILLISECONDS 2500.0

#define PAGES_SETTINGS                                                                             \
    "\"config\":{\"defaults\":{\"depth\":2}},\"settings\":{"                                       \
    "\"trace\":{\"type\":\"toggle\",\"advanced\":true},"                                           \
    "\"depth\":{\"type\":\"number\",\"label\":\"How deep\"},"                                      \
    "\"mode\":{\"type\":\"choice\",\"choices\":[\"near\",\"far\"]},"                               \
    "\"token\":{\"type\":\"secret\",\"label\":\"Token\"},"                                         \
    "\"places\":{\"type\":\"structured\",\"layer\":\"portable\",\"shape\":{\"list\":{"              \
    "\"fields\":{\"id\":\"non-empty-text\",\"url\":\"non-empty-text\"},"                            \
    "\"required\":[\"id\",\"url\"]}}}},"                                                           \
    "\"access\":[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"setting:places\","         \
    "\"member\":\"url\",\"why\":\"the places it reaches\"}],"
#define PAGES_ACTIONS                                                                              \
    "{\"greet\":{" CHILD_CALL ",\"label\":\"Greet\"},"                                             \
    "\"fail\":{" CHILD_CALL "},\"garbage\":{" CHILD_CALL "},\"hang\":{" CHILD_CALL "},"               \
    "\"crash\":{" CHILD_CALL "," SECRET_INPUTS "},"                                                \
    "\"take-secret\":{" CHILD_CALL "," SECRET_INPUTS "},"                                          \
    "\"tell-secret\":{" CHILD_CALL "," SECRET_INPUTS "},"                                          \
    "\"ask-place\":{" CHILD_CALL ",\"inputs\":{\"name\":{\"type\":\"text\"},"                      \
    "\"tags\":{\"type\":\"list\",\"asked\":true}}},"                                               \
    "\"add-place\":{" CHILD_CALL ",\"label\":\"Add a place\",\"inputs\":{\"name\":{\"type\":\"text\"},"  \
    "\"url\":{\"type\":\"text\"}},"                                                                \
    "\"setting\":{\"key\":\"places\",\"add\":{\"id\":\"name\",\"url\":\"url\"}}},"                 \
    "\"hang-place\":{" CHILD_CALL ",\"inputs\":{\"name\":{\"type\":\"text\"},\"url\":{\"type\":\"text\"}}," \
    "\"setting\":{\"key\":\"places\",\"add\":{\"id\":\"name\",\"url\":\"url\"}}},"                 \
    "\"late-garbage-place\":{" CHILD_CALL ",\"inputs\":{\"name\":{\"type\":\"text\"},\"url\":{\"type\":\"text\"}}," \
    "\"setting\":{\"key\":\"places\",\"add\":{\"id\":\"name\",\"url\":\"url\"}}},"                 \
    "\"ask-twice\":{" CHILD_CALL ",\"confirm\":\"Ask them?\",\"inputs\":{\"tags\":{\"type\":\"list\",\"asked\":true}}},"  \
    "\"forget\":{" CHILD_CALL ",\"label\":\"Forget all\",\"confirm\":\"Forget everything?\",\"tone\":\"danger\"}," \
    "\"fail-with-reason\":{" CHILD_CALL ",\"confirm\":\"Remove it?\",\"inputs\":{\"name\":{\"type\":\"text\"}}}," \
    "\"remove-place\":{" CHILD_CALL ",\"item\":\"name\",\"confirm\":\"Remove it?\",\"tone\":\"danger\","  \
    "\"inputs\":{\"name\":{\"type\":\"text\"}},"                                                  \
    "\"setting\":{\"key\":\"places\",\"remove\":{\"id\":\"name\"}}}}"

/** Chooses row, expecting that the page answers without waiting for anybody. */
static inline void choose_at_once(page_book *book, const char *row) {
    double started = runtime_now_milliseconds();
    book_choose(book, row);
    CHECK(runtime_now_milliseconds() - started < ANSWERED_WITHIN_MILLISECONDS);
}

typedef struct pages_world {
    page_book book;
    runtime_pages_handle *pages;
} pages_world;

static char pids[1400];
static char secrets_directory[1400];

static inline const runtime_pages_definition *pages_service(void) {
    return (const runtime_pages_definition *)runtime_pages_definition_of();
}

static inline const runtime_variable *pages_environment(size_t *count) {
    static runtime_variable environment[9];
    size_t world_count = 0;
    const runtime_variable *world = environment_of(&world_count);
    CHECK(world_count == 7);
    memcpy(environment, world, world_count * sizeof *world);
    environment[7] = (runtime_variable){"SPISOR_FIXTURE_PIDS", pids};
    environment[8] = (runtime_variable){"SPISOR_SECRETS", secrets_directory};
    *count = 9;
    return environment;
}

/** Lays out the host and its plugin, and opens nothing yet. */
static inline void start_pages_world(const char *label) {
    static const char manifest[] = "{\"id\":\"" PLUGIN "\",\"version\":\"1.0.0\",\"language\":\"" LANGUAGE
                                   "\",\"displayName\":\"Orchard\",\"capabilities\":{\"provides\":[],\"consumes\":[]},"
                                   PAGES_SETTINGS "\"actions\":" PAGES_ACTIONS "}";
    start_child_world(label);
    write_in(cache, "bundles/" PLUGIN "/1.0.0/plugin.json", manifest);
    activate(PLUGIN, "1.0.0");
    CHECK((size_t)snprintf(pids, sizeof pids, "%s/pids", scratch) < sizeof pids);
    CHECK((size_t)snprintf(secrets_directory, sizeof secrets_directory, "%s/secrets", scratch) < sizeof secrets_directory);
    CHECK(spisor_make_directories(pids) == SPISOR_OK && spisor_make_directories(secrets_directory) == SPISOR_OK);
}

static inline runtime_pages_open_argument pages_argument(const page_book *book) {
    runtime_pages_open_argument argument = SPISOR_INIT(runtime_pages_open_argument);
    argument.writer = &book->writer;
    argument.prefix = PREFIX;
    argument.environment = pages_environment(&argument.environment_count);
    argument.host_id = LOADER;
    return argument;
}

static inline void open_pages_of(pages_world *world, const char *host_id) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    book_start(&world->book);
    runtime_pages_open_argument argument = pages_argument(&world->book);
    argument.host_id = host_id;
    world->pages = NULL;
    CHECK(pages_service()->open(NULL, &argument, &world->pages, &world->book.program, &refusal) == SPISOR_OK);
    CHECK(world->pages != NULL && world->book.program != NULL && refusal.detail == NULL);
    pages_service()->release_refusal(NULL, &refusal);
}

static inline pages_world *open_world(const char *label) {
    static pages_world world;
    start_pages_world(label);
    open_pages_of(&world, LOADER);
    return &world;
}

static inline void close_pages_of(pages_world *world) {
    spisor_mutex_lock(&world->book.lock);
    world->book.is_closed = 1;
    spisor_mutex_unlock(&world->book.lock);
    pages_service()->close(NULL, world->pages);
}

/** Whether page, the first one seen after the pages of host_id are opened anew, says the text; NULL for no status at all. */
static inline void expect_told_anew(pages_world *world, const char *text) {
    open_pages_of(world, LOADER);
    book_open(&world->book, PLUGINS_PAGE);
    if (text == NULL) {
        book_expect_not(&world->book, "status ");
    } else {
        book_expect(&world->book, text);
    }
}

/** What stands in the files that keep what no page told yet, "" for none, in fixed storage. */
static inline const char *kept_untold(void) {
    static char kept[8192];
    char *folder = runtime_joined(state, "hosts/" LOADER "/untold");
    spisor_directory_listing listing;
    kept[0] = '\0';
    CHECK(spisor_list_directory(folder, &listing) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        const char *name = listing.entries[index].name;
        char *text = strstr(name, ".json") == NULL ? NULL : text_in(folder, name);
        book_add(kept, sizeof kept, text == NULL ? "" : text);
        spisor_memory_release(text);
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(folder);
    return kept;
}

static inline int is_scratch_removed(const void *tree) {
    return runtime_remove_tree(tree) == SPISOR_OK;
}

/** @implNote Windows may hold an ended child's executable, which stands in the scratch folder, for a moment. */
static inline void finish_pages_world(void) {
    CHECK(wait_until(is_scratch_removed, scratch, PATIENCE_MILLISECONDS));
    finish_base();
}

static inline void close_world(pages_world *world) {
    book_end(&world->book);
    close_pages_of(world);
    CHECK(results_left() == 0);
    finish_pages_world();
}

static inline void write_ecosystem_settings(const char *json) {
    write_tree(application_home, "config/settings.json", settings_with(json));
}

/** Whether the host's settings enable plugin. */
static inline int is_enabled(const char *plugin) {
    char *text = text_in(application_home, "config/settings.json");
    cJSON *settings = parsed(text);
    const cJSON *choice = value_at(settings, "plugins");
    int enabled = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(choice, plugin), "enabled"));
    cJSON_Delete(settings);
    spisor_memory_release(text);
    return enabled;
}

/** The process `hang` or what it started wrote down as name, 0 while it did not. */
static inline double hung_process(const char *name) {
    char *text = exists_in(pids, name) ? text_in(pids, name) : NULL;
    char *start = NULL;
    double pid = text == NULL ? 0 : strtod(text, &start);
    double started = pid > 0 ? strtod(start, NULL) : 0;
    spisor_memory_release(text);
    if (started > 0) {
        meet_noted_process((long)pid, started);
    }
    return started > 0 ? pid : 0;
}

static inline int is_hanging(const void *unused) {
    (void)unused;
    return hung_process("child") > 0 && hung_process("grandchild") > 0;
}

static inline void wait_until_it_hangs(void) {
    CHECK(wait_until(is_hanging, NULL, PATIENCE_MILLISECONDS));
}

/** Checks that neither runs any more, and ends what does, so that a red test leaves nothing running. */
static inline void expect_nothing_hangs(double milliseconds) {
    static const char *const names[] = {"child", "grandchild"};
    for (size_t index = 0; index < 2; index++) {
        double pid = hung_process(names[index]);
        if (pid > 0 && !wait_until(is_gone, &pid, milliseconds)) {
            fprintf(stderr, "the action's %s still runs\n", names[index]);
            check_failures++;
            kill_pid((long)pid);
        }
    }
}

#endif
