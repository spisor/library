/**
 * @file
 * The session of a loader whose front door runs inside its application, kept by spisor-host session: servers opened,
 * closed, killed with and without their keeper, two at once, hosts started again and again in one process, and the
 * provider in the other layer killed. Each server is judged by what its front door answers.
 */

#include "session/session_world.h"
#include "session/pause_ruler.h"
#if defined(_WIN32)
#include <mstcpip.h>
#endif
#include "runtime/session.h"
#include "text_copy.h"
#include "recorded_hints.h"

#if !defined(_WIN32)
#include <signal.h>
#endif

#define KEEPER_WORD "session"
#define RESTARTS 40
#define THIRD_LANGUAGE "fixture-three"
/** A plugin of a third layer that consumes what only the front door inside the application provides. */
#define OUTER_CONSUMER "numbers-outer"
#define OUTER_IDENTITY LOADER_ID "." THIRD_LANGUAGE
/** A plugin beside the front door that starts after it, as it consumes what that provides. */
#define INNER_CONSUMER "numbers-inner"
/** Long enough to kill a provider while the host still starts its last plugin. */
#define STARTING_MILLISECONDS "2000"
#define HANGING_FOR "300000"
/** The 60 seconds after which a layer that is still starting is ended, and what starting it again takes. */
#define STUCK_MILLISECONDS (60000 + REPAIR_MILLISECONDS)
#define LATE_PROVIDER "numbers-late"
#define LATE_MILLISECONDS "14000"
/**
 * The longest a host may leave a request unanswered as another takes its place, on a machine that makes a pause in its
 * time; one that needs longer for its pauses meanwhile is given as many times as long.
 *
 * @implNote A sanitized build only reports the time: the sanitizers' own cost is not the swap's.
 */
#define SWAP_MILLISECONDS 1000
#ifdef SPISOR_SANITIZED
#define SWAP_BUDGET_HOLDS 0
#else
#define SWAP_BUDGET_HOLDS 1
#endif
/** Enough for a keeper to say what changed and to look after its session once more. */
#define SAID_MILLISECONDS 3000
/** The 10 seconds a layer may take, and what opening takes beside it. */
#define HANGING_OPEN_MILLISECONDS 16000
#define STILL_ENDING "waiting for " PROVIDER " of " LOADER_ID " to end"
/** Long enough for a keeper to be asked to stop, and within the 10 seconds a layer may take to leave. */
#define LEAVES_LAST "8000"
/** Longer than a keeper takes to notice that its server ended, and below how often it says that it runs. */
#define CLOSING_MILLISECONDS 3000
/** The longest a keeper that is asked to stop may go on. */
#define STOPPED_MILLISECONDS 4000
#define ENTRY_JSON                                                                                                   \
    "{\"runsInProcess\": true, \"directories\": [\"{{home}}/plugins\"], \"files\": [{\"path\": "                      \
    "\"{{home}}/plugins/{{loaderId}}.json\", \"json\": {\"hint\": \"{{hint}}\"}}], \"settings\": []}"

/** An application running, its front door inside it at a port of its own. */
typedef struct server {
    program process;
    unsigned short port;
    char control[1152];
} server;

static void install_keeper_world_requiring(host_world *world, const char *label, const char *plugins) {
    start_world_at(world, "keeper", label);
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(STAGED_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    list_numbers_library(base);
    cJSON *application = application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
    cJSON_AddItemToObject(application, "entry", parsed(ENTRY_JSON));
    list_loader_requiring(base, LOADER_ID, "1.0.0", application, "[]", 0, "[]", plugins);
    list_numbers_plugin(world, CONSUMER, "1.0.0", "c",
                        "{\"consumes\": [\"session.numbers\"], \"provides\": [\"session.inner\"]}");
    list_numbers_plugin(world, OUTER_CONSUMER, "1.0.0", THIRD_LANGUAGE, "{\"consumes\": [\"session.inner\"]}");
    list_numbers_plugin(world, INNER_CONSUMER, "1.0.0", "c", "{\"consumes\": [\"session.inner\"]}");
    list_numbers_plugin(world, PROVIDER, "1.0.0", SECOND_LANGUAGE, PROVIDES_NUMBERS);
    list_numbers_plugin(world, OWN_PROVIDER, "1.0.0", "c", PROVIDES_NUMBERS);
    list_numbers_plugin(world, LATE_PROVIDER, "1.0.0", THIRD_LANGUAGE, PROVIDES_NUMBERS);
    list_staged_c_host(base);
    list_c_host_program_as(world, SECOND_LANGUAGE);
    list_c_host_program_as(world, THIRD_LANGUAGE);
    write_catalog(base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static void install_keeper_world(host_world *world, const char *label) {
    install_keeper_world_requiring(world, label, "[\"" CONSUMER "\", \"" PROVIDER "\"]");
}

static void tell(const server *opened, const char *name) {
    char path[1280];
    snprintf(path, sizeof path, "%s.%s", opened->control, name);
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        fclose(file);
    }
}

/** @implNote Windows removes no file while the server has it open, which looks for it again and again. */
static void stop_telling(const server *opened, const char *name) {
    char path[1280];
    snprintf(path, sizeof path, "%s.%s", opened->control, name);
    double since = runtime_now_milliseconds();
    int is_removed = remove(path) == 0;
    while (!is_removed && runtime_now_milliseconds() - since < START_TIMEOUT) {
        runtime_pause_milliseconds(20);
        is_removed = remove(path) == 0;
    }
    CHECK(is_removed);
}

static char *starts_of(const server *opened) {
    char path[1280];
    snprintf(path, sizeof path, "%s.starts", opened->control);
    return read_text_file(path);
}

/** How often the server's starts file holds word. */
static int count_starts(const server *opened, const char *word) {
    int count = 0;
    char *starts = starts_of(opened);
    for (const char *at = starts == NULL ? NULL : strstr(starts, word); at != NULL; at = strstr(at + 1, word)) {
        count++;
    }
    spisor_memory_release(starts);
    return count;
}

static int is_noted_within(const server *opened, const char *word, int times, double milliseconds) {
    double since = runtime_now_milliseconds();
    while (count_starts(opened, word) < times && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(20);
    }
    return count_starts(opened, word) >= times;
}

static void expect_runs(const server *opened, int expected, const char *label) {
    if (count_starts(opened, "runs") != expected) {
        char *starts = starts_of(opened);
        char *said = read_text_file(opened->process.err_path);
        fprintf(stderr, "%s: not %d runs: %s\n%.4000s\n", label, expected, starts == NULL ? "none" : starts,
                said == NULL ? "" : said);
        spisor_memory_release(said);
        spisor_memory_release(starts);
        check_failures++;
    }
}

/** The runtime binary a layer of c is hinted to load. */
static char *hinted_runtime(const host_world *world) {
    cJSON *hint = recorded_hint(world->base.cache, "c-host");
    const cJSON *libraries = cJSON_GetObjectItemCaseSensitive(hint, "libraries");
    char *binary = spisor_copy_text(text_at(cJSON_GetObjectItemCaseSensitive(libraries, "runtime"), "binary"));
    cJSON_Delete(hint);
    return binary;
}

/** The program an entry starts, from the cache, so that its keeper records what it runs. */
static char *installed_spisor_host(const host_world *world) {
    char rest[256];
    snprintf(rest, sizeof rest, "bundles/spisor-host/1.0.0/%s/spisor-host" EXECUTABLE_ENDING, runtime_platform_key());
    return runtime_joined(world->base.cache, rest);
}

/** Starts a server, which on Windows finds the shared libraries it was linked with in the c-host bundle on its PATH. */
static void start_server(host_world *world, server *opened, const char *tag) {
    char port[32];
    char host_folder[1024];
    char core[1152];
    char path[2304];
    char *activations = world->activations;
    memset(opened, 0, sizeof *opened);
    opened->port = free_port();
    snprintf(port, sizeof port, "%u", (unsigned)opened->port);
    snprintf(opened->control, sizeof opened->control, "%s/%s", world->base.root, tag);
    snprintf(host_folder, sizeof host_folder, "%s/c-host/%s", STAGED_BUNDLES_PATH, runtime_platform_key());
    snprintf(core, sizeof core, "%s/%s", host_folder, WEIVEL_CORE_FILE);
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, host_folder);
    char port_file[64];
    snprintf(port_file, sizeof port_file, "%s.port", tag);
    write_in(world->base.root, port_file, port);
    char *runtime = hinted_runtime(world);
    char *spisor_host = installed_spisor_host(world);
    const char *arguments[] = {spisor_host, runtime, core, "c", LOADER_ID, opened->control, NULL};
    world->activations = opened->control;
    world_start(world, &opened->process, KEEPING_APPLICATION_PATH, arguments, path, 1);
    world->activations = activations;
    spisor_memory_release(spisor_host);
    spisor_memory_release(runtime);
}

/** Whether the server's front door answers from a provider within milliseconds, whose process is then in *process. */
static int serves_within(const server *opened, double milliseconds, long *process) {
    double since = runtime_now_milliseconds();
    front_door_port = opened->port;
    while (runtime_now_milliseconds() - since < milliseconds) {
        if (reaches_the_provider(process)) {
            meet_process(*process);
            return 1;
        }
        runtime_pause_milliseconds(20);
    }
    return 0;
}

/** Whether a plugin inside the server is told within milliseconds, asking so, that plugin stands so. */
static int is_told_within(const char *asked, const char *plugin, runtime_session_state state, double milliseconds) {
    char expected[64];
    char text[256] = "";
    double since = runtime_now_milliseconds();
    snprintf(expected, sizeof expected, "%s %u ", plugin, (unsigned)state);
    while (strstr(text, expected) == NULL && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(20);
        if (!hears(asks(asked), text, sizeof text)) {
            text[0] = 0;
        }
    }
    if (strstr(text, expected) == NULL) {
        fprintf(stderr, "told \"%s\", not \"%s\"\n", text, expected);
    }
    return strstr(text, expected) != NULL;
}

/**
 * Starts a server and waits until its host has started: the front door answers before the host looked at what its
 * session offers, and a provider that ends in between has that start refused.
 */
static long open_server(host_world *world, server *opened, const char *tag) {
    double since = runtime_now_milliseconds();
    long process = 0;
    start_server(world, opened, tag);
    int serves = serves_within(opened, START_TIMEOUT, &process);
    printf("%s: answered %.0f ms after it was started\n", tag, runtime_now_milliseconds() - since);
    fflush(stdout);
    if (!serves) {
        char *said = read_text_file(opened->process.err_path);
        fprintf(stderr, "%s: no answer: %s\n", tag, said == NULL ? "" : said);
        spisor_memory_release(said);
        check_failures++;
    }
    CHECK(!serves || is_told_within("0 begun\n", CONSUMER, RUNTIME_SESSION_SERVES, START_TIMEOUT));
    return process;
}

static void close_server(server *opened) {
    tell(opened, "end");
    CHECK(program_finish(&opened->process, START_TIMEOUT) == 0);
    program_free(&opened->process);
}

static void kill_server(server *opened) {
    kill_child(&opened->process.child);
    release_child(&opened->process.child);
}

/** The process keeping the session for a server: a holder of the provider's layer other than the servers. */
static long keeper_of(const host_world *world, long application) {
    cJSON *holders = holders_of(world, PROVIDER_IDENTITY);
    const cJSON *holder;
    long keeper = 0;
    cJSON_ArrayForEach(holder, cJSON_GetObjectItemCaseSensitive(holders, "holders")) {
        long pid = cJSON_IsNumber(holder) ? (long)holder->valuedouble : 0;
        keeper = pid != application && pid != 0 ? pid : keeper;
    }
    cJSON_Delete(holders);
    meet_process(keeper);
    return keeper;
}

static void a_server_is_served_and_leaves_nothing_once_closed(void) {
    host_world world;
    server only;
    install_keeper_world(&world, "closed");
    long provider = open_server(&world, &only, "one");
    long anchor = layer_pid(&world, LOADER_ID);
    CHECK(provider == layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(anchor != 0 && anchor != only.process.child.pid);
    close_server(&only);
    expect_session_ended(&world, anchor, provider);
    finish_world(&world);
}

static void a_killed_server_leaves_no_process(int kills_keeper, const char *label) {
    host_world world;
    server only;
    install_keeper_world(&world, label);
    long provider = open_server(&world, &only, "one");
    long anchor = layer_pid(&world, LOADER_ID);
    long keeper = keeper_of(&world, only.process.child.pid);
    CHECK(keeper != 0);
    if (kills_keeper) {
        kill_pid(keeper);
    }
    kill_server(&only);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    expect_session_ended(&world, anchor, provider);
    finish_world(&world);
}

/** The server holds the session too, so what its keeper leaves goes on serving it until it ends itself. */
static void a_server_is_served_on_without_its_keeper(void) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world(&world, "keeper-killed");
    long provider = open_server(&world, &only, "one");
    long anchor = layer_pid(&world, LOADER_ID);
    long keeper = keeper_of(&world, only.process.child.pid);
    kill_pid(keeper);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    runtime_pause_milliseconds(END_MILLISECONDS);
    CHECK(serves_within(&only, STOP_ALLOWANCE, &process) && process == provider);
    close_server(&only);
    expect_runs(&only, 1, "the keeper killed");
    expect_session_ended(&world, anchor, provider);
    finish_world(&world);
}

static void two_servers_share_one_session(void) {
    host_world world;
    server first;
    server second;
    long process = 0;
    install_keeper_world(&world, "two");
    long provider = open_server(&world, &first, "one");
    CHECK(open_server(&world, &second, "two") == provider);
    long anchor = layer_pid(&world, LOADER_ID);
    kill_server(&first);
    CHECK(serves_within(&second, STOP_ALLOWANCE, &process) && process == provider);
    runtime_pause_milliseconds(END_MILLISECONDS);
    CHECK(serves_within(&second, STOP_ALLOWANCE, &process) && process == provider);
    expect_runs(&second, 1, "two servers");
    close_server(&second);
    expect_session_ended(&world, anchor, provider);
    finish_world(&world);
}

static void a_host_starts_again_in_one_process_as_often_as_it_ends(void) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world(&world, "again");
    long provider = open_server(&world, &only, "one");
    for (int time = 1; time <= RESTARTS; time++) {
        tell(&only, "stop");
        double since = runtime_now_milliseconds();
        while (count_starts(&only, "runs") <= time && runtime_now_milliseconds() - since < START_TIMEOUT) {
            runtime_pause_milliseconds(20);
        }
        CHECK(serves_within(&only, STOP_ALLOWANCE, &process) && process == provider);
    }
    expect_runs(&only, RESTARTS + 1, "started again");
    CHECK(count_starts(&only, "ended at once") == 0);
    close_server(&only);
    end_world(&world);
}

/** The provider killed: the host ends once another took its place, and the next one is connected to that. */
static void a_killed_provider_is_served_again_by_another(void) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world(&world, "provider");
    long provider = open_server(&world, &only, "one");
    kill_pid(provider);
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    double since = runtime_now_milliseconds();
    CHECK(serves_within(&only, REPAIR_MILLISECONDS, &process) && process != provider);
    printf("the provider killed: answered by another after %.0f ms\n", runtime_now_milliseconds() - since);
    close_server(&only);
    expect_runs(&only, 2, "the provider killed");
    end_world(&world);
}

/** The provider killed when the front door answers and its host still starts: that start is refused, no later one. */
static void a_provider_killed_while_the_host_starts_is_served_again_by_another(void) {
    host_world world;
    server only;
    long provider = 0;
    long process = 0;
    install_keeper_world_requiring(&world, "starting",
                                   "[\"" CONSUMER "\", \"" INNER_CONSUMER "\", \"" PROVIDER "\"]");
    write_in(world.base.root, "one." INNER_CONSUMER ".slow", STARTING_MILLISECONDS);
    start_server(&world, &only, "one");
    CHECK(serves_within(&only, START_TIMEOUT, &provider));
    kill_pid(provider);
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    CHECK(is_noted_within(&only, "1 ended 1", 1, STOP_ALLOWANCE));
    CHECK(serves_within(&only, REPAIR_MILLISECONDS, &process) && process != provider);
    CHECK(is_told_within("0 begun\n", CONSUMER, RUNTIME_SESSION_SERVES, REPAIR_MILLISECONDS));
    close_server(&only);
    CHECK(count_starts(&only, "ended 1") == 1);
    end_world(&world);
}

/** A provider that ended comes back too when the application has another inside it, as an anchor's place cuts nothing. */
static void a_killed_provider_comes_back_beside_one_inside(void) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world_requiring(&world, "beside",
                                   "[\"" CONSUMER "\", \"" OWN_PROVIDER "\", \"" PROVIDER "\"]");
    (void)open_server(&world, &only, "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    CHECK(is_doubled("21 other\n", &process) && process == provider);
    kill_pid(provider);
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    double since = runtime_now_milliseconds();
    int is_back = 0;
    while (!is_back && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        runtime_pause_milliseconds(20);
        is_back = is_doubled("21 other\n", &process) && process != provider;
    }
    CHECK(is_back);
    meet_process(process);
    close_server(&only);
    end_world(&world);
}

/**
 * The provider and the keeper that would note its end killed, then the host started again: it starts without that one
 * provider, and answers asked by another.
 */
static void a_dead_provider_nobody_noted_takes_no_other_with_it(const char *label, const char *plugins,
                                                               const char *asked) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world_requiring(&world, label, plugins);
    (void)open_server(&world, &only, "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    long keeper = keeper_of(&world, only.process.child.pid);
    kill_pid(keeper);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    kill_pid(provider);
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    tell(&only, "stop");
    CHECK(is_noted_within(&only, "runs", 2, START_TIMEOUT));
    double since = runtime_now_milliseconds();
    while (!is_doubled(asked, &process) && runtime_now_milliseconds() - since < STOP_ALLOWANCE) {
        runtime_pause_milliseconds(20);
    }
    CHECK(process != 0 && process != provider);
    CHECK(count_starts(&only, "ended at once") == 0 && count_starts(&only, "ended 1") == 0);
    close_server(&only);
    end_world(&world);
}

/** A front door inside its application learns of its session what one beside it does, with its keeper and without. */
static void a_plugin_inside_is_told_how_its_session_stands(void) {
    host_world world;
    server only;
    install_keeper_world_requiring(&world, "told",
                                   "[\"" CONSUMER "\", \"" OWN_PROVIDER "\", \"" PROVIDER "\"]");
    (void)open_server(&world, &only, "one");
    CHECK(is_told_within("0 told\n", PROVIDER, RUNTIME_SESSION_SERVES, STOP_ALLOWANCE));
    CHECK(is_told_within("0 told\n", OWN_PROVIDER, RUNTIME_SESSION_SERVES, STOP_ALLOWANCE));
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(is_told_within("0 told\n", PROVIDER, RUNTIME_SESSION_PAUSED, STOP_ALLOWANCE));
    CHECK(is_told_within("0 told\n", PROVIDER, RUNTIME_SESSION_SERVES, REPAIR_MILLISECONDS));
    long keeper = keeper_of(&world, only.process.child.pid);
    kill_pid(keeper);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    CHECK(is_told_within("0 told\n", PROVIDER, RUNTIME_SESSION_SERVES, STOP_ALLOWANCE));
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(is_told_within("0 told\n", PROVIDER, RUNTIME_SESSION_GIVEN_UP, REPAIR_MILLISECONDS));
    CHECK(is_told_within("0 told\n", OWN_PROVIDER, RUNTIME_SESSION_SERVES, STOP_ALLOWANCE));
    close_server(&only);
    end_world(&world);
}

/** Whether another process than before runs the layer of identity within milliseconds. */
static int is_layer_replaced(const host_world *world, const char *identity, long before, double milliseconds) {
    double since = runtime_now_milliseconds();
    long now = before;
    while ((now == before || now == 0) && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(20);
        now = layer_pid(world, identity);
    }
    return now != before && now != 0;
}

/** A keeper nobody reads repairs once, says so to nobody, and repairs again. */
static void a_keeper_nobody_reads_goes_on(void) {
    host_world world;
    server only;
    install_keeper_world(&world, "unread");
    write_in(world.base.root, "one.unread", "");
    long first = open_server(&world, &only, "one");
    for (int time = 0; time < 2; time++) {
        long provider = time == 0 ? first : layer_pid(&world, PROVIDER_IDENTITY);
        kill_pid(provider);
        CHECK(is_layer_replaced(&world, PROVIDER_IDENTITY, provider, REPAIR_MILLISECONDS));
        runtime_pause_milliseconds(SAID_MILLISECONDS);
    }
    close_server(&only);
    end_world(&world);
}

/** The application is served on without any keeper, though a second one that held for it too closed before. */
static void a_second_keeper_that_closes_leaves_the_application_its_hold(void) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world(&world, "second");
    long provider = open_server(&world, &only, "one");
    long keeper = keeper_of(&world, only.process.child.pid);
    tell(&only, "second");
    CHECK(is_noted_within(&only, "was kept twice", 1, START_TIMEOUT));
    runtime_pause_milliseconds(SAID_MILLISECONDS);
    kill_pid(keeper);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    runtime_pause_milliseconds(END_MILLISECONDS);
    CHECK(serves_within(&only, STOP_ALLOWANCE, &process) && process == provider);
    close_server(&only);
    end_world(&world);
}

/** What the server's keeper said, which writes to the server's own error stream. */
static void expect_said(const server *opened, const char *part, const char *label) {
    char *said = read_text_file(opened->process.err_path);
    expect_contains(said, part, label);
    spisor_memory_release(said);
}

static void expect_not_said(const server *opened, const char *part, const char *label) {
    char *said = read_text_file(opened->process.err_path);
    if (said != NULL && strstr(said, part) != NULL) {
        fprintf(stderr, "%s: said \"%s\": %.2000s\n", label, part, said);
        check_failures++;
    }
    spisor_memory_release(said);
}

static void a_layer_that_needs_a_plugin_inside_is_left_out_and_the_rest_serves(void) {
    host_world world;
    server first;
    server second;
    install_keeper_world_requiring(&world, "inside",
                                   "[\"" CONSUMER "\", \"" PROVIDER "\", \"" OUTER_CONSUMER "\"]");
    long provider = open_server(&world, &first, "one");
    CHECK(gone_within(layer_pid(&world, OUTER_IDENTITY), STOP_ALLOWANCE));
    expect_said(&first,
                OUTER_CONSUMER " (" THIRD_LANGUAGE ") consumes session.inner, which only " CONSUMER " (c) provides",
                "both plugins named");
    expect_said(&first, "or disable " OUTER_CONSUMER, "what to do");
    CHECK(open_server(&world, &second, "two") == provider);
    expect_said(&second, "or disable " OUTER_CONSUMER, "what to do, said to the second server");
    close_server(&first);
    close_server(&second);
    end_world(&world);
}

/** Has the provider of the server tagged tag hang, in its load or as it starts, or no more once hangs is 0. */
static void hang_provider(const host_world *world, const char *tag, const char *kind, int hangs) {
    char name[128];
    snprintf(name, sizeof name, "%s." PROVIDER ".%s", tag, kind);
    if (hangs) {
        write_in(world->base.root, name, HANGING_FOR);
        return;
    }
    char *path = runtime_joined(world->base.root, name);
    CHECK(remove(path) == 0);
    spisor_memory_release(path);
}

/** When the one keeper last said in its run record that it runs, 0 without one. */
static double keeper_stamp(const host_world *world) {
    spisor_directory_listing listing;
    char *folder = runtime_joined(world->base.state, "bundles/runs/spisor-host");
    double stamp = 0;
    memset(&listing, 0, sizeof listing);
    if (spisor_list_directory(folder, &listing) == SPISOR_OK && listing.count == 1) {
        cJSON *record = json_in(folder, listing.entries[0].name);
        stamp = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "aliveAt"));
        cJSON_Delete(record);
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(folder);
    return stamp;
}

/**
 * The keeper goes on saying that it runs while it waits, or an install could take the version it runs.
 *
 * @implNote It says so once more as it begins to close, so only what it says well after that is said while it waits.
 */
static void expect_stamped_while_waiting(const host_world *world) {
    double since = runtime_now_milliseconds();
    double waited = since + CLOSING_MILLISECONDS;
    while (!(keeper_stamp(world) > waited) && runtime_now_milliseconds() - since < HANGING_OPEN_MILLISECONDS / 2) {
        runtime_pause_milliseconds(20);
    }
    CHECK(keeper_stamp(world) > waited);
}

/** A provider that hangs holds a server up for 10 seconds, is ended after 60, and serves once it then starts well. */
static void a_server_opens_without_a_provider_that_hangs(const char *kind) {
    host_world world;
    server only;
    long process = 0;
    install_keeper_world(&world, kind);
    hang_provider(&world, "one", kind, 1);
    double since = runtime_now_milliseconds();
    start_server(&world, &only, "one");
    expect_stamped_while_waiting(&world);
    CHECK(count_starts(&only, "runs") == 0);
    while (count_starts(&only, "runs") == 0 && runtime_now_milliseconds() - since < 2 * HANGING_OPEN_MILLISECONDS) {
        runtime_pause_milliseconds(20);
    }
    double opened = runtime_now_milliseconds() - since;
    CHECK(opened < HANGING_OPEN_MILLISECONDS);
    expect_said(&only, "was not ready within 10 seconds", "the provider that hangs");
    hang_provider(&world, "one", kind, 0);
    since = runtime_now_milliseconds();
    CHECK(serves_within(&only, STUCK_MILLISECONDS, &process));
    printf("%s: a provider hangs: the server opens after %.0f ms, answered %.0f ms after the hang ended\n", kind,
           opened, runtime_now_milliseconds() - since);
    close_server(&only);
    end_world(&world);
}

/** Killed while its keeper still waits for a layer, a server leaves nothing, well before the wait would be over. */
static void a_server_killed_while_it_opens_leaves_no_process(void) {
    host_world world;
    server only;
    install_keeper_world(&world, "opening");
    hang_provider(&world, "one", "slow", 1);
    start_server(&world, &only, "one");
    long provider = await_holders(&world, PROVIDER_IDENTITY, 1);
    long keeper = keeper_of(&world, only.process.child.pid);
    long anchor = layer_pid(&world, LOADER_ID);
    CHECK(provider != 0 && keeper != 0 && anchor != 0);
    kill_server(&only);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    CHECK(gone_within(anchor, END_MILLISECONDS));
    finish_world(&world);
}

static void tell_to_leave_after(const host_world *world, const char *tag, const char *milliseconds) {
    char name[128];
    snprintf(name, sizeof name, "%s." PROVIDER ".leave", tag);
    write_in(world->base.root, name, milliseconds);
}

static int is_said_within(const server *opened, const char *part, double milliseconds) {
    double since = runtime_now_milliseconds();
    int is_said = 0;
    while (!is_said && runtime_now_milliseconds() - since < milliseconds) {
        char *said = read_text_file(opened->process.err_path);
        is_said = said != NULL && strstr(said, part) != NULL;
        spisor_memory_release(said);
        runtime_pause_milliseconds(20);
    }
    return is_said;
}

/** Has the holders of identity's layer name none, as once the last let go of it. */
static void leave_unheld(const host_world *world, const char *identity) {
    char name[256];
    snprintf(name, sizeof name, "processes/%s.json", identity);
    cJSON *holders = holders_of(world, identity);
    CHECK(cJSON_ReplaceItemInObjectCaseSensitive(holders, "holders", cJSON_CreateArray()));
    CHECK(cJSON_ReplaceItemInObjectCaseSensitive(holders, "holderStarts", cJSON_CreateArray()));
    char *text = cJSON_PrintUnformatted(holders);
    write_in(world->base.state, name, text);
    cJSON_free(text);
    cJSON_Delete(holders);
}

/** Whether identity's layer has no ready record any more, or loses it within milliseconds. */
static int is_withdrawn_within(const host_world *world, const char *identity, double milliseconds) {
    double since = runtime_now_milliseconds();
    while (is_there(world, identity, ".ready.json") && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(20);
    }
    return !is_there(world, identity, ".ready.json");
}

/**
 * The provider is gone, by itself with its state saved, or ended because it stood still and could not end itself.
 *
 * @implNote Who ends a layer takes its record away once its process is gone, so that may follow a moment later.
 */
static void expect_provider_left(const host_world *world, const char *tag, long provider, int saves) {
    CHECK(gone_within(provider, END_MILLISECONDS));
    CHECK(has_saved_beside(world, tag, PROVIDER) == saves);
    CHECK(is_withdrawn_within(world, PROVIDER_IDENTITY, STOP_ALLOWANCE));
    stop_if_alive(provider);
}

/**
 * The keeper of a killed server still waited for the provider of the one before, which goes on having its time.
 *
 * @implNote The second server runs before the provider begins to leave, whose time a slow start would use up.
 */
static void a_server_killed_while_a_provider_leaves_gives_it_its_time(const char *label, const char *milliseconds,
                                                                     int saves) {
    host_world world;
    server first;
    server second;
    install_keeper_world(&world, label);
    long provider = open_server(&world, &first, "one");
    write_in(world.base.root, "two.wait", "");
    start_server(&world, &second, "two");
    CHECK(is_noted_within(&second, "waits", 1, START_TIMEOUT));
    tell_to_leave_after(&world, "one", milliseconds);
    close_server(&first);
    CHECK(is_leaving_as(&world, PROVIDER_IDENTITY, provider));
    stop_telling(&second, "wait");
    CHECK(is_said_within(&second, STILL_ENDING, START_TIMEOUT));
    expect_not_said(&second, "Ctrl+C", "a keeper that waits while it opens");
    if (!saves) {
        hold_still(provider, 1);
    }
    kill_server(&second);
    expect_provider_left(&world, "one", provider, saves);
    end_world(&world);
}

/**
 * Opens a server and ends it while its provider leaves already, answering that provider; *keeper stands still, so that
 * it learns of both at once when it goes on.
 *
 * @implNote The provider stays for as long as the layer that needs it runs, so nobody holds that either.
 */
static long end_server_while_its_provider_leaves(host_world *world, const char *milliseconds, long *keeper) {
    server only;
    long provider = open_server(world, &only, "one");
    *keeper = keeper_of(world, only.process.child.pid);
    tell_to_leave_after(world, "one", milliseconds);
    hold_still(*keeper, 1);
    kill_server(&only);
    leave_unheld(world, LOADER_ID);
    leave_unheld(world, PROVIDER_IDENTITY);
    CHECK(begins_to_leave(world, "one", PROVIDER));
    return provider;
}

static void a_server_that_ends_while_its_provider_leaves_gives_it_its_time(const char *label, const char *milliseconds,
                                                                          int saves) {
    host_world world;
    long keeper = 0;
    install_keeper_world(&world, label);
    long provider = end_server_while_its_provider_leaves(&world, milliseconds, &keeper);
    if (!saves) {
        hold_still(provider, 1);
    }
    hold_still(keeper, 0);
    if (!saves) {
        expect_stamped_while_waiting(&world);
    }
    expect_provider_left(&world, "one", provider, saves);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    end_world(&world);
}

/** The provider begins to leave only after its keeper is gone, so nobody sees whether it does. */
static void a_provider_nobody_waits_for_ends_itself_when_it_hangs(const char *label, const char *milliseconds,
                                                              int saves) {
    host_world world;
    server only;
    install_keeper_world(&world, label);
    long provider = open_server(&world, &only, "one");
    long keeper = keeper_of(&world, only.process.child.pid);
    tell_to_leave_after(&world, "one", milliseconds);
    close_server(&only);
    CHECK(gone_within(keeper, STOP_ALLOWANCE));
    expect_left_unwatched(&world, "one", provider, saves);
    end_world(&world);
}

#if !defined(_WIN32)
/** A keeper told to end waits for nobody, though its server ended as well, and cuts nobody off. */
static void a_keeper_asked_to_stop_leaves_its_provider_to_itself(void) {
    host_world world;
    long keeper = 0;
    install_keeper_world(&world, "stopped");
    long provider = end_server_while_its_provider_leaves(&world, LEAVES_LAST, &keeper);
    CHECK(kill((pid_t)keeper, SIGTERM) == 0);
    hold_still(keeper, 0);
    CHECK(gone_within(keeper, STOPPED_MILLISECONDS));
    CHECK(is_met_running(provider) && !has_saved_beside(&world, "one", PROVIDER));
    expect_provider_left(&world, "one", provider, 1);
    end_world(&world);
}
#endif

/**
 * A client told at once that nobody listens.
 *
 * @implNote Windows tries a refused connection again after 500 ms, which makes every shorter silence 500 ms long and
 * every longer one 1000 ms.
 */
static socket_handle impatient_client(void) {
    socket_handle client = socket(AF_INET, SOCK_STREAM, 0);
#if defined(_WIN32)
    TCP_INITIAL_RTO_PARAMETERS once = {TCP_INITIAL_RTO_UNSPECIFIED_RTT, TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS};
    DWORD answered = 0;
    CHECK(WSAIoctl(client, SIO_TCP_INITIAL_RTO, &once, sizeof once, NULL, 0, &answered, NULL, NULL) == 0);
#endif
    return client;
}

/** A time in which nobody answered. */
typedef struct silence {
    double since;
    double milliseconds;
} silence;

static silence longer_silence(silence longest, double answered) {
    silence now = {answered, runtime_now_milliseconds() - answered};
    return now.milliseconds > longest.milliseconds ? now : longest;
}

/**
 * The longest a server left a request unanswered until its second run answered one, or milliseconds were over, a silence
 * that had not ended by then included.
 */
static silence longest_silence(const server *opened, double milliseconds) {
    double since = runtime_now_milliseconds();
    double answered = since;
    silence longest = {since, 0};
    int is_second = 0;
    while (!is_second && runtime_now_milliseconds() - since < milliseconds) {
        long process = 0;
        int runs = count_starts(opened, "runs");
        if (hears_doubled(asks_over(impatient_client(), "21 other\n"), &process)) {
            longest = longer_silence(longest, answered);
            answered = runtime_now_milliseconds();
            is_second = runs > 1;
        }
        runtime_pause_milliseconds(20);
    }
    return is_second ? longest : longer_silence(longest, answered);
}

/**
 * A provider that needs longer than a server waits for it comes in later, once what another one answers is done. The
 * anchor is replaced before that, as it answers nobody.
 */
static void a_provider_that_comes_in_late_cuts_no_answer(void) {
    static pause_ruler ruler;
    host_world world;
    server only;
    char text[64];
    char expected[64];
    long process = 0;
    install_keeper_world_requiring(&world, "late",
                                   "[\"" CONSUMER "\", \"" OWN_PROVIDER "\", \"" PROVIDER "\", \"" LATE_PROVIDER "\"]");
    write_in(world.base.root, "one." LATE_PROVIDER ".slow", LATE_MILLISECONDS);
    (void)open_server(&world, &only, "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    long anchor = layer_pid(&world, LOADER_ID);
    socket_handle running = asks("9000 own\n");
    CHECK(is_layer_replaced(&world, LOADER_ID, anchor, 8000));
    expect_runs(&only, 1, "a late provider, while the server still answers");
    start_ruler(&ruler);
    silence longest = longest_silence(&only, 2 * REPAIR_MILLISECONDS);
    stop_ruler(&ruler);
    double slowness = slowness_between(&ruler, longest.since, longest.since + longest.milliseconds);
    printf("a provider comes in late: at most %.0f ms without an answer, pauses %.2f times as long as asked\n",
           longest.milliseconds, slowness);
    CHECK(!SWAP_BUDGET_HOLDS || longest.milliseconds < SWAP_MILLISECONDS * slowness);
    expect_runs(&only, 2, "a late provider");
    snprintf(expected, sizeof expected, "18000 %ld\n", only.process.child.pid);
    CHECK(hears(running, text, sizeof text) && strcmp(text, expected) == 0);
    kill_pid(provider);
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    CHECK(is_doubled("21 other\n", &process) && process == layer_pid(&world, OUTER_IDENTITY));
    close_server(&only);
    end_world(&world);
}

static void a_session_for_a_process_that_does_not_run_ends(void) {
    host_world world;
    program run;
    const char *gone[] = {KEEPER_WORD, LOADER_ID, "--for", "1999999999", NULL};
    const char *nobody[] = {KEEPER_WORD, LOADER_ID, NULL};
    const char *no_number[] = {KEEPER_WORD, LOADER_ID, "--for", "12x", NULL};
    install_keeper_world(&world, "nobody");
    CHECK(world_run(&world, &run, gone, NULL) == 0);
    program_free(&run);
    CHECK(world_run(&world, &run, nobody, NULL) == 2);
    expect_contains(run.err, "--for", "a session held for nobody");
    program_free(&run);
    CHECK(world_run(&world, &run, no_number, NULL) == 2);
    program_free(&run);
    end_world(&world);
}

/** An input that is over from the start is a mistake of whoever started the keeper, not its application's end. */
static void a_keeper_without_an_input_says_so(void) {
    host_world world;
    program run;
    char application[32];
    char input[1200];
    install_keeper_world(&world, "input");
    write_in(world.base.root, "input", "");
    snprintf(input, sizeof input, "%s/input", world.base.root);
    snprintf(application, sizeof application, "%ld", (long)fixture_process_id());
    const char *arguments[] = {KEEPER_WORD, LOADER_ID, "--for", application, NULL};
    CHECK(world_run_reading(&world, &run, arguments, input) == 1);
    expect_contains(run.err, "its input is closed", "a keeper without an input");
    program_free(&run);
    end_world(&world);
}

static int is_asked(const char *only, const char *name) {
    return only == NULL || strcmp(only, name) == 0;
}

/** Each case, or with a word that one alone. */
int main(int count, char **arguments) {
    const char *only = count > 1 ? arguments[1] : NULL;
    user_path_guard guard;
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    guard_user_path(&guard);
    if (is_asked(only, "closed")) {
        a_server_is_served_and_leaves_nothing_once_closed();
    }
    if (is_asked(only, "killed")) {
        a_killed_server_leaves_no_process(0, "killed");
        a_killed_server_leaves_no_process(1, "both-killed");
        a_server_is_served_on_without_its_keeper();
    }
    if (is_asked(only, "two")) {
        two_servers_share_one_session();
    }
    if (is_asked(only, "again")) {
        a_host_starts_again_in_one_process_as_often_as_it_ends();
    }
    if (is_asked(only, "provider")) {
        a_killed_provider_is_served_again_by_another();
        a_provider_killed_while_the_host_starts_is_served_again_by_another();
        a_killed_provider_comes_back_beside_one_inside();
    }
    if (is_asked(only, "inside")) {
        a_layer_that_needs_a_plugin_inside_is_left_out_and_the_rest_serves();
    }
    if (is_asked(only, "hanging")) {
        a_server_opens_without_a_provider_that_hangs("slow");
        a_server_opens_without_a_provider_that_hangs("load");
        a_server_killed_while_it_opens_leaves_no_process();
    }
    if (is_asked(only, "leaving")) {
        a_server_killed_while_a_provider_leaves_gives_it_its_time("opening-leaves", LEAVES_LAST, 1);
        a_server_killed_while_a_provider_leaves_gives_it_its_time("opening-hangs", HANGING_FOR, 0);
        a_server_that_ends_while_its_provider_leaves_gives_it_its_time("ending-leaves", LEAVES_LAST, 1);
        a_server_that_ends_while_its_provider_leaves_gives_it_its_time("ending-hangs", HANGING_FOR, 0);
#if !defined(_WIN32)
        a_keeper_asked_to_stop_leaves_its_provider_to_itself();
#endif
    }
    if (is_asked(only, "unwatched")) {
        a_provider_nobody_waits_for_ends_itself_when_it_hangs("unwatched-leaves", LEAVES_LAST, 1);
        a_provider_nobody_waits_for_ends_itself_when_it_hangs("unwatched-hangs", HANGING_FOR, 0);
    }
    if (is_asked(only, "late")) {
        a_provider_that_comes_in_late_cuts_no_answer();
    }
    if (is_asked(only, "nobody")) {
        a_session_for_a_process_that_does_not_run_ends();
        a_keeper_without_an_input_says_so();
    }
    if (is_asked(only, "unnoted")) {
        a_dead_provider_nobody_noted_takes_no_other_with_it(
            "unnoted", "[\"" CONSUMER "\", \"" OWN_PROVIDER "\", \"" PROVIDER "\"]", "21 own\n");
        a_dead_provider_nobody_noted_takes_no_other_with_it(
            "unnoted-other", "[\"" CONSUMER "\", \"" PROVIDER "\", \"" LATE_PROVIDER "\"]", "21 other\n");
    }
    if (is_asked(only, "told")) {
        a_plugin_inside_is_told_how_its_session_stands();
    }
    if (is_asked(only, "unread")) {
        a_keeper_nobody_reads_goes_on();
    }
    if (is_asked(only, "second")) {
        a_second_keeper_that_closes_leaves_the_application_its_hold();
    }
    expect_user_path_unchanged(&guard);
    return check_summary("session_keeper_test");
}
